/*
 * main.c
 * ESP32-S3 赤外線リモコン (WiFi HTTP API)
 *
 * 起動フロー:
 *   1. NVS 初期化
 *   2. WiFi Station 接続 (SSID / PASS は menuconfig または sdkconfig.defaults)
 *   3. IR RMT 初期化 (IR_TX_GPIO / GPIO5)
 *   4. HTTP サーバー起動
 *   5. IP アドレスをシリアルへ出力
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"

#include "driver/gpio.h"
#include "ir_transmit.h"
#include "ir_receive.h"
#include "regza_codes.h"
#include "http_server.h"

/* ── WiFi 設定 ─────────────────────────────────────────────── */
/*  実際の SSID / パスワードは menuconfig (idf.py menuconfig) か
 *  sdkconfig.defaults で設定してください。
 *  ここではデフォルト値を定義しています。               */

#ifndef CONFIG_WIFI_SSID
#  define WIFI_SSID   "your_ssid"
#else
#  define WIFI_SSID   CONFIG_WIFI_SSID
#endif

#ifndef CONFIG_WIFI_PASSWORD
#  define WIFI_PASS   "your_password"
#else
#  define WIFI_PASS   CONFIG_WIFI_PASSWORD
#endif

#define WIFI_MAX_RETRY  10

static const char *TAG = "main";

/* WiFi イベント管理 */
static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1

static int s_retry_count = 0;

/* ── WiFi イベントハンドラ ────────────────────────────────── */

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_count < WIFI_MAX_RETRY) {
            esp_wifi_connect();
            s_retry_count++;
            ESP_LOGW(TAG, "WiFi retry %d/%d", s_retry_count, WIFI_MAX_RETRY);
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
            ESP_LOGE(TAG, "WiFi connection failed");
        }

    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

/* ── WiFi 初期化 ──────────────────────────────────────────── */

static bool wifi_init_sta(void)
{
    if (strcmp(WIFI_SSID, "your_ssid") == 0 || strcmp(WIFI_SSID, "myssid") == 0) {
        ESP_LOGW(TAG, "WiFi SSID is placeholder; skipping STA connect (IR test active)");
        return false;
    }

    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    /* イベントハンドラ登録 */
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_cfg = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = { .capable = true, .required = false },
        },
    };
    strlcpy((char *)wifi_cfg.sta.ssid,     WIFI_SSID, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, WIFI_PASS,  sizeof(wifi_cfg.sta.password));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connecting to SSID: %s", WIFI_SSID);

    /* 接続完了 or 失敗を待つ */
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE,
        pdMS_TO_TICKS(30000)  /* 30秒タイムアウト */
    );

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi connected");
        return true;
    }
    ESP_LOGE(TAG, "WiFi failed");
    return false;
}

/* ── 実機テストタスク (RX受信表示 & BOOTボタンでTX再送信) ──── */

#define TEST_BOOT_GPIO  GPIO_NUM_0
#define TEST_MAX_PULSES 256

static uint16_t s_rx_pattern[TEST_MAX_PULSES];
static uint16_t s_last_pattern[TEST_MAX_PULSES];
static size_t   s_last_len = 0;

static void ir_hw_test_task(void *arg)
{
    (void)arg;

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << TEST_BOOT_GPIO),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

    ESP_LOGI(TAG, "=======================================================");
    ESP_LOGI(TAG, "IR Hardware Test Ready (TX=GPIO%d, RX=GPIO%d)", IR_TX_GPIO, IR_RX_GPIO);
    ESP_LOGI(TAG, "1) Point remote at PL-IRM1838B -> prints RAW & NEC");
    ESP_LOGI(TAG, "2) Short-press BOOT (GPIO0) -> send captured/test IR");
    ESP_LOGI(TAG, "3) Hold BOOT (GPIO0) -> continuous 38kHz TX (camera/tester)");
    ESP_LOGI(TAG, "=======================================================");

    static const uint16_t s_cont_pattern[40] = {
        10000, 100, 10000, 100, 10000, 100, 10000, 100, 10000, 100,
        10000, 100, 10000, 100, 10000, 100, 10000, 100, 10000, 100,
        10000, 100, 10000, 100, 10000, 100, 10000, 100, 10000, 100,
        10000, 100, 10000, 100, 10000, 100, 10000, 100, 10000, 100,
    };

    bool prev_btn_pressed = false;
    while (1) {
        size_t len = 0;
        if (ir_rx_receive(s_rx_pattern, TEST_MAX_PULSES, &len, 50)) {
            memcpy(s_last_pattern, s_rx_pattern, len * sizeof(uint16_t));
            s_last_len = len;

            uint8_t addr = 0, cmd = 0;
            if (ir_decode_nec(s_rx_pattern, len, &addr, &cmd)) {
                ESP_LOGI(TAG, "RX (%u pulses) NEC decoded: addr=0x%02X cmd=0x%02X",
                         (unsigned)len, addr, cmd);
            } else {
                ESP_LOGI(TAG, "RX (%u pulses) non-NEC / RAW frame", (unsigned)len);
            }

            printf("{\"pattern\":[");
            for (size_t i = 0; i < len; i++) {
                printf("%u%s", s_rx_pattern[i], (i + 1 < len) ? "," : "");
            }
            printf("]}\n");
        }

        bool btn_pressed = (gpio_get_level(TEST_BOOT_GPIO) == 0);
        if (btn_pressed && !prev_btn_pressed) {
            if (s_last_len > 0) {
                ESP_LOGI(TAG, "BOOT pressed: re-sending captured IR (%u pulses) on GPIO%d",
                         (unsigned)s_last_len, IR_TX_GPIO);
                ir_send_raw(s_last_pattern, s_last_len);
            } else {
                ESP_LOGI(TAG, "BOOT pressed: sending test NEC (REGZA power 0x%02X/0x%02X) on GPIO%d",
                         REGZA_ADDR, REGZA_CMD_POWER, IR_TX_GPIO);
                ir_send_nec(REGZA_ADDR, REGZA_CMD_POWER);
            }
            vTaskDelay(pdMS_TO_TICKS(250)); /* チャタリング防止 & 長押し判定待ち */

            if (gpio_get_level(TEST_BOOT_GPIO) == 0) {
                ESP_LOGI(TAG, "Continuous 38kHz TX test ACTIVE on GPIO%d (release BOOT to stop)...", IR_TX_GPIO);
                while (gpio_get_level(TEST_BOOT_GPIO) == 0) {
                    ir_send_raw(s_cont_pattern, sizeof(s_cont_pattern) / sizeof(s_cont_pattern[0]));
                }
                ESP_LOGI(TAG, "Continuous 38kHz TX test stopped.");
            }
        }
        prev_btn_pressed = btn_pressed;
    }
}

/* ── app_main ─────────────────────────────────────────────── */

void app_main(void)
{
    ESP_LOGI(TAG, "IR Remocon starting...");

    /* NVS 初期化 */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* IR 送受信初期化 (TX=GPIO5, RX=GPIO1) */
    ir_tx_init();
    ir_rx_init();

    /* ハードウェア送受信テストタスクを即座に開始 */
    xTaskCreate(ir_hw_test_task, "ir_hw_test", 4096, NULL, 5, NULL);

    /* WiFi 接続 */
    if (!wifi_init_sta()) {
        ESP_LOGW(TAG, "Running in offline IR hardware test mode (HTTP server skipped).");
    } else {
        /* HTTP サーバー起動 */
        http_server_start();
        ESP_LOGI(TAG, "Ready! Open http://<ESP32_IP>/ in your browser.");
    }
}
