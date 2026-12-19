/*
 * ir_transmit.c
 * ESP32-S3 RMT ドライバを使った赤外線送信実装
 *
 * NEC / AEHA / RAW プロトコル対応
 * ESP-IDF v5.x の新しい RMT API (rmt_new_tx_channel 等) を使用する
 */

#include "ir_transmit.h"
#include "ir_receive.h"

#include <string.h>
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_log.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"

static const char *TAG = "ir_tx";

/* ── RMT チャンネル / エンコーダ ─────────────────────────────── */
static rmt_channel_handle_t s_tx_chan   = NULL;
static rmt_encoder_handle_t s_copy_enc  = NULL;   /* raw symbol 送信用 */

/* RMT の分解能: 1 tick = 1 μs */
#define RMT_RESOLUTION_HZ   1000000UL   /* 1 MHz → 1tick = 1μs */

/* ── 内部ユーティリティ ──────────────────────────────────────── */

#define IR_TX_REPEAT_COUNT  3
#define IR_TX_REPEAT_GAP_MS 25

/**
 * @brief RMT シンボルの配列を送信する (repeat_count 回連送)
 */
static void rmt_send_symbols(const rmt_symbol_word_t *syms, size_t count,
                             int repeat_count, uint32_t gap_ms)
{
    if (repeat_count < 1) repeat_count = 1;
    rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
    };
    ir_rx_set_tx_guard(true);
    for (int i = 0; i < repeat_count; i++) {
        ESP_ERROR_CHECK(
            rmt_transmit(s_tx_chan, s_copy_enc, syms,
                         count * sizeof(rmt_symbol_word_t), &tx_cfg)
        );
        /* 送信完了を待つ */
        ESP_ERROR_CHECK(rmt_tx_wait_all_done(s_tx_chan, portMAX_DELAY));
        if (i + 1 < repeat_count && gap_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(gap_ms));
        }
    }
    ir_rx_set_tx_guard(false);
}

/**
 * @brief mark/space ペアを rmt_symbol_word_t に変換して配列へ追加する
 *
 * @param syms      出力配列
 * @param idx       現在の書き込みインデックス (更新される)
 * @param mark_us   マーク期間 [μs]
 * @param space_us  スペース期間 [μs]
 */
static inline void push_symbol(rmt_symbol_word_t *syms, size_t *idx,
                                uint32_t mark_us, uint32_t space_us)
{
    syms[*idx].level0    = 1;
    syms[*idx].duration0 = mark_us;
    syms[*idx].level1    = 0;
    syms[*idx].duration1 = space_us;
    (*idx)++;
}

/* ────────────────────────────────────────────────────────────── */
/*  公開 API                                                       */
/* ────────────────────────────────────────────────────────────── */

void ir_tx_init(void)
{
    /* TX チャンネル生成 */
    rmt_tx_channel_config_t chan_cfg = {
        .gpio_num            = IR_TX_GPIO,
        .clk_src             = RMT_CLK_SRC_DEFAULT,
        .resolution_hz       = RMT_RESOLUTION_HZ,
        .mem_block_symbols   = SOC_RMT_MEM_WORDS_PER_CHANNEL * 2, /* ESP32-S3: 96 */
        .trans_queue_depth   = 4,
        /* 38 kHz キャリアを有効にする */
        .flags.with_dma      = false,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&chan_cfg, &s_tx_chan));

    /* 38 kHz キャリア設定 */
    rmt_carrier_config_t carrier_cfg = {
        .duty_cycle          = 0.33f,   /* 33% デューティ */
        .frequency_hz        = IR_CARRIER_HZ,
        .flags.polarity_active_low = false,
    };
    ESP_ERROR_CHECK(rmt_apply_carrier(s_tx_chan, &carrier_cfg));

    /* copy エンコーダ: rmt_symbol_word_t をそのまま出力する */
    rmt_copy_encoder_config_t copy_cfg = {};
    ESP_ERROR_CHECK(rmt_new_copy_encoder(&copy_cfg, &s_copy_enc));

    /* チャンネル有効化 */
    ESP_ERROR_CHECK(rmt_enable(s_tx_chan));

    ESP_LOGI(TAG, "IR TX initialized on GPIO%d (38 kHz)", IR_TX_GPIO);
}

/* ── NEC プロトコル ─────────────────────────────────────────── */
/*
 * NEC タイミング (μs)
 *   リーダー     : mark 9000 / space 4500
 *   bit '1'      : mark  562 / space 1687
 *   bit '0'      : mark  562 / space  562
 *   ストップビット: mark  562
 */
#define NEC_LEADER_MARK    9000
#define NEC_LEADER_SPACE   4500
#define NEC_BIT_MARK        562
#define NEC_ONE_SPACE      1687
#define NEC_ZERO_SPACE      562
#define NEC_TRAIL_MARK      562

void ir_send_nec(uint8_t address, uint8_t command)
{
    /*
     * NEC フレーム構成:
     *   リーダー + アドレス(8bit) + アドレス反転(8bit) +
     *   コマンド(8bit) + コマンド反転(8bit) + ストップ
     *   合計: 1(リーダー) + 32(データ) + 1(ストップ) = 34 シンボル
     */
    const size_t MAX_SYMS = 34;
    rmt_symbol_word_t syms[MAX_SYMS];
    size_t idx = 0;

    /* リーダー */
    push_symbol(syms, &idx, NEC_LEADER_MARK, NEC_LEADER_SPACE);

    /* 32bit データを LSB ファーストで送信 */
    uint32_t data = ((uint32_t)address)
                  | ((uint32_t)(~address) << 8)
                  | ((uint32_t)command   << 16)
                  | ((uint32_t)(~command) << 24);

    for (int i = 0; i < 32; i++) {
        uint32_t space = (data & (1u << i)) ? NEC_ONE_SPACE : NEC_ZERO_SPACE;
        push_symbol(syms, &idx, NEC_BIT_MARK, space);
    }

    /* ストップビット (space は実質"信号なし") */
    syms[idx].level0    = 1;
    syms[idx].duration0 = NEC_TRAIL_MARK;
    syms[idx].level1    = 0;
    syms[idx].duration1 = 0;   /* 終端 */
    idx++;

    ESP_LOGI(TAG, "NEC send: addr=0x%02X cmd=0x%02X", address, command);
    rmt_send_symbols(syms, idx, 1, 0);
}

/* ── AEHA プロトコル ─────────────────────────────────────────── */
/*
 * AEHA タイミング (μs)
 *   リーダー     : mark 3400 / space 1700
 *   bit '1'      : mark  425 / space 1275
 *   bit '0'      : mark  425 / space  425
 *   ストップビット: mark  425
 */
#define AEHA_LEADER_MARK   3400
#define AEHA_LEADER_SPACE  1700
#define AEHA_BIT_MARK       425
#define AEHA_ONE_SPACE     1275
#define AEHA_ZERO_SPACE     425
#define AEHA_TRAIL_MARK     425

/* 最大 128 bit = 128 + 2 シンボル */
#define AEHA_MAX_BITS  128

void ir_send_aeha(const uint8_t *data, size_t len_bits)
{
    if (len_bits > AEHA_MAX_BITS) {
        ESP_LOGE(TAG, "AEHA: too many bits (%u)", (unsigned)len_bits);
        return;
    }

    rmt_symbol_word_t syms[AEHA_MAX_BITS + 2];
    size_t idx = 0;

    /* リーダー */
    push_symbol(syms, &idx, AEHA_LEADER_MARK, AEHA_LEADER_SPACE);

    /* データ (LSB ファースト, バイト単位) */
    for (size_t bit = 0; bit < len_bits; bit++) {
        uint8_t byte_val = data[bit / 8];
        uint32_t space = (byte_val & (1u << (bit % 8)))
                         ? AEHA_ONE_SPACE : AEHA_ZERO_SPACE;
        push_symbol(syms, &idx, AEHA_BIT_MARK, space);
    }

    /* ストップ */
    syms[idx].level0    = 1;
    syms[idx].duration0 = AEHA_TRAIL_MARK;
    syms[idx].level1    = 0;
    syms[idx].duration1 = 0;
    idx++;

    ESP_LOGI(TAG, "AEHA send: %u bits (x%d)", (unsigned)len_bits, IR_TX_REPEAT_COUNT);
    rmt_send_symbols(syms, idx, IR_TX_REPEAT_COUNT, IR_TX_REPEAT_GAP_MS);
}

/* ── RAW 送信 ───────────────────────────────────────────────── */

void ir_send_raw(const uint16_t *pattern, size_t len)
{
    /* len は mark+space のペア数の 2 倍 (偶数を推奨) */
    const size_t MAX_RAW = 256;
    if (len > MAX_RAW * 2) {
        ESP_LOGE(TAG, "raw pattern too long");
        return;
    }

    rmt_symbol_word_t syms[MAX_RAW];
    size_t idx = 0;
    size_t pairs = len / 2;

    for (size_t i = 0; i < pairs; i++) {
        syms[idx].level0    = 1;
        syms[idx].duration0 = pattern[i * 2];
        syms[idx].level1    = 0;
        syms[idx].duration1 = pattern[i * 2 + 1];
        idx++;
    }
    /* 奇数の場合は末尾マークだけ追加 */
    if (len % 2) {
        syms[idx].level0    = 1;
        syms[idx].duration0 = pattern[len - 1];
        syms[idx].level1    = 0;
        syms[idx].duration1 = 0;
        idx++;
    }

    ESP_LOGI(TAG, "RAW send: %u symbols (x%d)", (unsigned)idx, IR_TX_REPEAT_COUNT);
    rmt_send_symbols(syms, idx, IR_TX_REPEAT_COUNT, IR_TX_REPEAT_GAP_MS);
}
