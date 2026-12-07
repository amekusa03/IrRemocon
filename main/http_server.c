/*
 * http_server.c
 * ESP-IDF httpd を使った IR リモコン HTTP サーバー
 *
 * エンドポイント:
 *   GET  /              Web UI
 *   POST /send          ?cmd=<コマンド名>  で REGZA NEC 送信
 *   POST /send_raw      JSON ボディ {"pattern":[...]} で RAW 送信
 *   GET  /commands      コマンド一覧 JSON
 */

#include "http_server.h"
#include "ir_transmit.h"
#include "regza_codes.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "cJSON.h"

static const char *TAG = "http_srv";

/* ── Web UI HTML (インライン) ──────────────────────────────── */
static const char *WEBUI_HTML =
"<!DOCTYPE html><html lang='ja'><head>"
"<meta charset='UTF-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>REGZA IR Remocon</title>"
"<style>"
"*{box-sizing:border-box;margin:0;padding:0}"
"body{font-family:sans-serif;background:#1a1a2e;color:#eee;min-height:100vh;display:flex;flex-direction:column;align-items:center;padding:20px}"
"h1{margin:20px 0;font-size:1.5rem;color:#e94560}"
".grid{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;width:100%;max-width:360px}"
".btn{padding:18px 0;border:none;border-radius:12px;background:#16213e;color:#eee;font-size:1rem;cursor:pointer;transition:background .2s,transform .1s}"
".btn:active{background:#e94560;transform:scale(0.96)}"
".btn.wide{grid-column:span 3}"
".btn.double{grid-column:span 2}"
"#status{margin-top:16px;font-size:.85rem;color:#aaa}"
"</style></head><body>"
"<h1>📺 REGZA リモコン</h1>"
"<div class='grid'>"
/* 電源 */
"<button class='btn wide' onclick='send(\"power\")'>⏻ 電源</button>"
/* 音量 / チャンネル */
"<button class='btn' onclick='send(\"vol_up\")'>🔊 音量+</button>"
"<button class='btn' onclick='send(\"mute\")'>🔇 消音</button>"
"<button class='btn' onclick='send(\"ch_up\")'>CH ▲</button>"
"<button class='btn' onclick='send(\"vol_down\")'>🔉 音量-</button>"
"<button class='btn'></button>"
"<button class='btn' onclick='send(\"ch_down\")'>CH ▼</button>"
/* カーソル */
"<button class='btn' onclick='send(\"up\")'>▲</button>"
"<button class='btn' onclick='send(\"input\")'>入力</button>"
"<button class='btn double' onclick='send(\"back\")'>戻る</button>"
"<button class='btn' onclick='send(\"left\")'>◀</button>"
"<button class='btn' onclick='send(\"enter\")'>決定</button>"
"<button class='btn' onclick='send(\"right\")'>▶</button>"
"<button class='btn' onclick='send(\"down\")'>▼</button>"
"<button class='btn' onclick='send(\"home\")'>🏠 ホーム</button>"
"<button class='btn' onclick='send(\"epg\")'>📅 番組表</button>"
/* 数字キー */
"<button class='btn' onclick='send(\"ch1\")'>1</button>"
"<button class='btn' onclick='send(\"ch2\")'>2</button>"
"<button class='btn' onclick='send(\"ch3\")'>3</button>"
"<button class='btn' onclick='send(\"ch4\")'>4</button>"
"<button class='btn' onclick='send(\"ch5\")'>5</button>"
"<button class='btn' onclick='send(\"ch6\")'>6</button>"
"<button class='btn' onclick='send(\"ch7\")'>7</button>"
"<button class='btn' onclick='send(\"ch8\")'>8</button>"
"<button class='btn' onclick='send(\"ch9\")'>9</button>"
"<button class='btn' onclick='send(\"info\")'>情報</button>"
"<button class='btn' onclick='send(\"ch0\")'>0</button>"
"<button class='btn' onclick='send(\"zoom\")'>ズーム</button>"
"</div>"
"<div id='status'>WiFi 接続中...</div>"
"<script>"
"async function send(cmd){"
"  const r=await fetch('/send?cmd='+cmd,{method:'POST'});"
"  const t=await r.text();"
"  document.getElementById('status').textContent=t;"
"}"
"document.getElementById('status').textContent='準備完了';"
"</script>"
"</body></html>";

/* ── ハンドラ実装 ─────────────────────────────────────────── */

/* GET / → Web UI */
static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, WEBUI_HTML, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* POST /send?cmd=<name> */
static esp_err_t send_post_handler(httpd_req_t *req)
{
    char buf[64] = {0};

    /* クエリ文字列から "cmd" パラメータを取得 */
    if (httpd_req_get_url_query_str(req, buf, sizeof(buf)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query");
        return ESP_FAIL;
    }

    char cmd_name[32] = {0};
    if (httpd_query_key_value(buf, "cmd", cmd_name, sizeof(cmd_name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'cmd' param");
        return ESP_FAIL;
    }

    uint8_t cmd_code = 0;
    if (!regza_find_command(cmd_name, &cmd_code)) {
        ESP_LOGW(TAG, "Unknown command: %s", cmd_name);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown command");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Send NEC: addr=0x%02X cmd=%s(0x%02X)", REGZA_ADDR, cmd_name, cmd_code);
    ir_send_nec(REGZA_ADDR, cmd_code);

    char resp[64];
    snprintf(resp, sizeof(resp), "OK: %s (0x%02X)", cmd_name, cmd_code);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* POST /send_raw  Body: {"pattern":[9000,4500,562,...]} */
static esp_err_t send_raw_post_handler(httpd_req_t *req)
{
    /* ボディ受信 (最大 4KB) */
    int total_len = req->content_len;
    if (total_len <= 0 || total_len > 4096) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }

    char *body = malloc(total_len + 1);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, body, total_len);
    if (received != total_len) {
        free(body);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Recv error");
        return ESP_FAIL;
    }
    body[total_len] = '\0';

    /* JSON パース */
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *pat = cJSON_GetObjectItem(root, "pattern");
    if (!cJSON_IsArray(pat)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'pattern' array");
        return ESP_FAIL;
    }

    int n = cJSON_GetArraySize(pat);
    if (n <= 0 || n > 512) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Pattern too long or empty");
        return ESP_FAIL;
    }

    uint16_t *pattern = malloc(n * sizeof(uint16_t));
    if (!pattern) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(pat, i);
        pattern[i] = (uint16_t)cJSON_GetNumberValue(item);
    }
    cJSON_Delete(root);

    ir_send_raw(pattern, (size_t)n);
    free(pattern);

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK: raw sent", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* GET /commands → JSON */
static esp_err_t commands_get_handler(httpd_req_t *req)
{
    const char *json =
        "{\"commands\":["
        "\"power\",\"vol_up\",\"vol_down\",\"mute\","
        "\"ch_up\",\"ch_down\",\"input\","
        "\"home\",\"menu\",\"up\",\"down\",\"left\",\"right\",\"enter\",\"back\","
        "\"ch0\",\"ch1\",\"ch2\",\"ch3\",\"ch4\","
        "\"ch5\",\"ch6\",\"ch7\",\"ch8\",\"ch9\","
        "\"sleep\",\"zoom\",\"info\",\"epg\""
        "]}";
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

/* ── サーバー起動 ─────────────────────────────────────────── */

void http_server_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.lru_purge_enable = true;
    config.max_uri_handlers = 8;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &config));

    /* エンドポイント登録 */
    const httpd_uri_t routes[] = {
        { .uri = "/",         .method = HTTP_GET,  .handler = root_get_handler      },
        { .uri = "/send",     .method = HTTP_POST, .handler = send_post_handler     },
        { .uri = "/send_raw", .method = HTTP_POST, .handler = send_raw_post_handler },
        { .uri = "/commands", .method = HTTP_GET,  .handler = commands_get_handler  },
    };

    for (size_t i = 0; i < sizeof(routes)/sizeof(routes[0]); i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }

    ESP_LOGI(TAG, "HTTP server started");
}
