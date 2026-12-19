/*
 * ir_receive.c
 * ESP32-S3 RMT RX ドライバを使った赤外線受信実装
 *
 * PL-IRM1838B (待機時 HIGH / 受光時 LOW) を GPIO1 でキャプチャする。
 */

#include "ir_receive.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "soc/soc_caps.h"

static const char *TAG = "ir_rx";

#ifndef CONFIG_IR_RX_ENABLE
#  define IR_RX_ENABLED 0
#else
#  define IR_RX_ENABLED 1
#endif

#if IR_RX_ENABLED

#define IR_RX_RESOLUTION_HZ   1000000UL   /* 1 MHz → 1 tick = 1 μs */
#define IR_RX_MAX_SYMBOLS     128

static rmt_channel_handle_t s_rx_chan  = NULL;
static QueueHandle_t        s_rx_queue = NULL;
static rmt_symbol_word_t    s_raw_symbols[IR_RX_MAX_SYMBOLS];

/* 自己エコー防止用ガード状態 */
static volatile bool    s_tx_active       = false;
static volatile int64_t s_tx_guard_end_us = 0;

/* 学習待機ハンドオフ用 */
static SemaphoreHandle_t s_learn_mutex    = NULL;
static SemaphoreHandle_t s_learn_done_sem = NULL;
static volatile bool     s_learn_active   = false;
static uint16_t         *s_learn_dst      = NULL;
static size_t            s_learn_max      = 0;
static size_t            s_learn_got      = 0;

static const rmt_receive_config_t s_rx_cfg = {
    .signal_range_min_ns = 1250,      /* 1.25 μs 未満のグリッチを除去 */
    .signal_range_max_ns = 12000000,  /* 12 ms 無信号でフレーム終了 */
};

static bool IRAM_ATTR rmt_rx_done_cb(rmt_channel_handle_t rx_chan,
                                     const rmt_rx_done_event_data_t *edata,
                                     void *user_ctx)
{
    (void)rx_chan;
    BaseType_t high_task_wakeup = pdFALSE;
    QueueHandle_t q = (QueueHandle_t)user_ctx;
    xQueueSendFromISR(q, edata, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

static esp_err_t rx_start_listen(void)
{
    return rmt_receive(s_rx_chan, s_raw_symbols, sizeof(s_raw_symbols), &s_rx_cfg);
}

void ir_rx_init(void)
{
    gpio_set_pull_mode(IR_RX_GPIO, GPIO_PULLUP_ONLY);

    s_rx_queue       = xQueueCreate(2, sizeof(rmt_rx_done_event_data_t));
    s_learn_mutex    = xSemaphoreCreateMutex();
    s_learn_done_sem = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK((s_rx_queue && s_learn_mutex && s_learn_done_sem) ? ESP_OK : ESP_ERR_NO_MEM);

    rmt_rx_channel_config_t rx_chan_cfg = {
        .gpio_num          = IR_RX_GPIO,
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .resolution_hz     = IR_RX_RESOLUTION_HZ,
        .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL * 2, /* ESP32-S3: 96 */
        .flags.with_dma    = false,
    };
    ESP_ERROR_CHECK(rmt_new_rx_channel(&rx_chan_cfg, &s_rx_chan));

    rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = rmt_rx_done_cb,
    };
    ESP_ERROR_CHECK(rmt_rx_register_event_callbacks(s_rx_chan, &cbs, s_rx_queue));
    ESP_ERROR_CHECK(rmt_enable(s_rx_chan));
    ESP_ERROR_CHECK(rx_start_listen());

    ESP_LOGI(TAG, "IR RX initialized on GPIO%d", IR_RX_GPIO);
}

void ir_rx_set_tx_guard(bool tx_active)
{
    if (tx_active) {
        s_tx_active = true;
    } else {
        s_tx_guard_end_us = esp_timer_get_time() + IR_RX_ECHO_GUARD_US;
        s_tx_active = false;
    }
}

bool ir_rx_receive(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms)
{
    if (!out_pattern || !out_len || max_len < 2 || !s_rx_queue) {
        return false;
    }

    rmt_rx_done_event_data_t edata;
    TickType_t ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    if (xQueueReceive(s_rx_queue, &edata, ticks) != pdTRUE) {
        return false;
    }

    bool valid = true;
    if (s_tx_active || esp_timer_get_time() < s_tx_guard_end_us) {
        valid = false;
    }

    size_t idx = 0;
    if (valid && edata.num_symbols >= 2) {
        for (size_t i = 0; i < edata.num_symbols && idx + 1 < max_len; i++) {
            const rmt_symbol_word_t *sym = &edata.received_symbols[i];
            uint16_t dur0 = sym->duration0;
            uint16_t dur1 = sym->duration1;
            if (sym->level0 == 0) {
                if (dur0 > 0) out_pattern[idx++] = dur0;
                if (dur1 > 0 && idx < max_len) out_pattern[idx++] = dur1;
            } else {
                if (idx > 0 && dur0 > 0) out_pattern[idx++] = dur0;
                if (dur1 > 0 && idx < max_len) out_pattern[idx++] = dur1;
            }
        }
    }

    ESP_ERROR_CHECK(rx_start_listen());

    if (!valid || idx < 4) {
        return false;
    }

    /* 学習待機中のリクエストがあればそちらへ引き渡す */
    if (s_learn_active && s_learn_dst) {
        size_t copy_n = (idx > s_learn_max) ? s_learn_max : idx;
        memcpy(s_learn_dst, out_pattern, copy_n * sizeof(uint16_t));
        s_learn_got = copy_n;
        s_learn_active = false;
        xSemaphoreGive(s_learn_done_sem);
        return false;
    }

    *out_len = idx;
    return true;
}

bool ir_rx_learn(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms)
{
    if (!out_pattern || !out_len || max_len < 4 || !s_learn_mutex) {
        return false;
    }
    xSemaphoreTake(s_learn_mutex, portMAX_DELAY);

    /* 古い通知をクリア */
    xSemaphoreTake(s_learn_done_sem, 0);
    s_learn_dst    = out_pattern;
    s_learn_max    = max_len;
    s_learn_got    = 0;
    s_learn_active = true;

    bool ok = (xSemaphoreTake(s_learn_done_sem, pdMS_TO_TICKS(timeout_ms)) == pdTRUE);
    s_learn_active = false;
    s_learn_dst    = NULL;
    if (ok) {
        *out_len = s_learn_got;
    }

    xSemaphoreGive(s_learn_mutex);
    return ok;
}

#else /* !IR_RX_ENABLED */

void ir_rx_init(void)
{
    ESP_LOGI(TAG, "IR RX disabled by menuconfig (TX-only mode)");
}

void ir_rx_set_tx_guard(bool tx_active)
{
    (void)tx_active;
}

bool ir_rx_receive(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms)
{
    (void)out_pattern;
    (void)max_len;
    (void)out_len;
    vTaskDelay(pdMS_TO_TICKS(timeout_ms == UINT32_MAX ? 1000 : timeout_ms));
    return false;
}

bool ir_rx_learn(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms)
{
    (void)out_pattern;
    (void)max_len;
    (void)out_len;
    (void)timeout_ms;
    return false;
}

#endif /* IR_RX_ENABLED */

static bool approx_eq(uint16_t val, uint16_t target, uint16_t tol_pct)
{
    uint32_t diff = (val > target) ? (val - target) : (target - val);
    return (diff * 100u) <= ((uint32_t)target * tol_pct);
}

bool ir_decode_nec(const uint16_t *pattern, size_t len, uint8_t *out_addr, uint8_t *out_cmd)
{
    /* NEC 標準フレーム: リーダー(2) + 32bit(64) + ストップ(1) = 67要素以上 */
    if (!pattern || len < 67 || !out_addr || !out_cmd) {
        return false;
    }
    if (!approx_eq(pattern[0], 9000, 25) || !approx_eq(pattern[1], 4500, 25)) {
        return false;
    }

    uint8_t bytes[4] = {0};
    for (int i = 0; i < 32; i++) {
        uint16_t mark  = pattern[2 + i * 2];
        uint16_t space = pattern[2 + i * 2 + 1];
        if (!approx_eq(mark, 562, 40)) {
            return false;
        }
        if (approx_eq(space, 1687, 30)) {
            bytes[i / 8] |= (1u << (i % 8));
        } else if (!approx_eq(space, 562, 40)) {
            return false;
        }
    }

    if ((uint8_t)(bytes[2] ^ bytes[3]) != 0xFF) {
        return false;
    }

    *out_addr = bytes[0];
    *out_cmd  = bytes[2];
    return true;
}

bool ir_decode_aeha(const uint16_t *pattern, size_t len, uint8_t *out_data, size_t max_bytes, size_t *out_bits)
{
    /* AEHA: リーダー(2) + N*bit(2) + ストップ(1) >= 27 要素 (最低12bit以上, 偶数要素+1=奇数) */
    if (!pattern || len < 27 || (len % 2) == 0 || !out_data || !out_bits) {
        return false;
    }
    if (!approx_eq(pattern[0], 3400, 30) || !approx_eq(pattern[1], 1700, 35)) {
        return false;
    }

    size_t n_bits = (len - 3) / 2;
    if (n_bits < 16 || n_bits > 128 || n_bits > max_bytes * 8) {
        return false;
    }
    if (!approx_eq(pattern[2 + n_bits * 2], 425, 55)) {
        return false;
    }

    memset(out_data, 0, max_bytes);
    for (size_t bit = 0; bit < n_bits; bit++) {
        uint16_t mark  = pattern[2 + bit * 2];
        uint16_t space = pattern[2 + bit * 2 + 1];
        if (!approx_eq(mark, 425, 55)) {
            return false;
        }
        if (space >= 850 && space <= 1900) {
            out_data[bit / 8] |= (uint8_t)(1u << (bit % 8));
        } else if (space < 180 || space >= 850) {
            return false;
        }
    }

    *out_bits = n_bits;
    return true;
}
