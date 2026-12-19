/*
 * main.c
 * ESP32-S3 Matter IR Bridge エントリポイント
 *
 * 起動フロー:
 *   1. NVS 初期化 & ir_storage 読込
 *   2. IR RMT TX (GPIO5) / RX (GPIO1) 初期化
 *   3. パッシブ IR 待受・BOOT ボタン監視タスク起動
 *   4. ESP-Matter Bridge 起動 (Wi-Fi IP 取得後に HTTP Web UI / mDNS も起動)
 */

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "ir_receive.h"
#include "ir_storage.h"
#include "ir_transmit.h"
#include "matter_bridge.h"
#include "regza_codes.h"

static const char *TAG = "main";

#define BOOT_BTN_GPIO        GPIO_NUM_0
#define RX_BUF_MAX_PULSES    256
#define FACTORY_RESET_HOLD_MS 5000

static uint16_t s_rx_buf[RX_BUF_MAX_PULSES];

static void ir_rx_and_button_task(void *arg)
{
    (void)arg;

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BOOT_BTN_GPIO),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

    TickType_t press_start = 0;
    bool was_pressed = false;
    bool reset_triggered = false;

    while (1) {
        size_t len = 0;
        if (ir_rx_receive(s_rx_buf, RX_BUF_MAX_PULSES, &len, 50)) {
            uint8_t addr = 0, cmd = 0;
            uint8_t aeha[16] = {0};
            size_t aeha_bits = 0;
            if (ir_decode_nec(s_rx_buf, len, &addr, &cmd)) {
                ESP_LOGI(TAG, "RX (%u pulses) NEC: addr=0x%02X cmd=0x%02X", (unsigned)len, addr, cmd);
            } else if (ir_decode_aeha(s_rx_buf, len, aeha, sizeof(aeha), &aeha_bits)) {
                ESP_LOGI(TAG, "RX (%u pulses) AEHA: %u bits", (unsigned)len, (unsigned)aeha_bits);
            } else {
                ESP_LOGI(TAG, "RX (%u pulses) RAW", (unsigned)len);
            }
            matter_bridge_on_ir_received(s_rx_buf, len);
        }

        bool pressed = (gpio_get_level(BOOT_BTN_GPIO) == 0);
        if (pressed && !was_pressed) {
            press_start = xTaskGetTickCount();
            reset_triggered = false;
        } else if (pressed && was_pressed && !reset_triggered) {
            TickType_t held_ms = (xTaskGetTickCount() - press_start) * portTICK_PERIOD_MS;
            if (held_ms >= FACTORY_RESET_HOLD_MS) {
                reset_triggered = true;
                matter_bridge_factory_reset();
            }
        } else if (!pressed && was_pressed && !reset_triggered) {
            /* 短押し: 先頭登録デバイスをトグル、未登録時は REGZA 電源テスト送信 */
            ir_device_t devs[1];
            if (ir_storage_get_devices(devs, 1) > 0) {
                bool next = !devs[0].power_state;
                ESP_LOGI(TAG, "BOOT short-press: toggle '%s' -> %s", devs[0].dev_id, next ? "ON" : "OFF");
                ir_storage_send_power(devs[0].dev_id, next);
                matter_bridge_sync_state(devs[0].dev_id, next);
            } else {
                ESP_LOGI(TAG, "BOOT short-press: test REGZA power TX on GPIO%d", IR_TX_GPIO);
                ir_send_nec(REGZA_ADDR, REGZA_CMD_POWER);
            }
        }
        was_pressed = pressed;
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-S3 Matter IR Bridge starting (TX=GPIO%d, RX=GPIO%d)...",
             IR_TX_GPIO, IR_RX_GPIO);

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(ir_storage_init());

    ir_tx_init();
    ir_rx_init();

    xTaskCreate(ir_rx_and_button_task, "ir_rx_btn", 4096, NULL, 5, NULL);

    ESP_ERROR_CHECK(matter_bridge_start());

    ESP_LOGI(TAG, "Ready! Pair with Google Home (Matter) or hold BOOT 5s to factory reset.");
}
