/*
 * main.c
 * ESP32-C6 赤外線リモコン (WiFi HTTP API)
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

#include "ir_transmit.h"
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

/* ── app_main ─────────────────────────────────────────────── */

void app_main(void)
{
    ESP_LOGI(TAG, "IR Remocon for REGZA starting...");

    /* NVS 初期化 */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* IR 送信初期化 (IR_TX_GPIO / GPIO5) */
    ir_tx_init();

    /* WiFi 接続 */
    if (!wifi_init_sta()) {
        ESP_LOGE(TAG, "Cannot connect to WiFi. Check SSID/PASS in menuconfig.");
        /* WiFi なしでも起動を継続して IR は使えるようにする */
    }

    /* HTTP サーバー起動 */
    http_server_start();

    ESP_LOGI(TAG, "Ready! Open http://<ESP32_IP>/ in your browser.");
}
