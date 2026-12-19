/*
 * http_server.c
 * ESP-IDF httpd を使った Matter Bridge 設定 / IR 学習 Web UI & REST API
 *
 * エンドポイント:
 *   GET    /                        Web UI
 *   POST   /send?dev=<id>&cmd=<c>   コマンド送信 (dev省略時は regza)
 *   POST   /send_raw                JSON {"pattern":[...]} で RAW 送信
 *   GET    /commands                REGZA プリセットコマンド一覧 JSON
 *   POST   /learn?dev=<id>&cmd=<c>  リモコン学習 (10秒待機 → NVS 保存)
 *   GET    /learned                 学習済みデータ JSON エクスポート
 *   POST   /learned/import          他機学習データ JSON インポート
 *   DELETE /learned?dev=<id>&cmd=   学習済みコマンド削除
 *   GET    /devices                 Bridged デバイス一覧 JSON
 *   POST   /devices                 Bridged デバイス追加 {"dev","name","type"}
 *   DELETE /devices?dev=<id>        Bridged デバイス削除
 */

#include "http_server.h"
#include "ir_receive.h"
#include "ir_storage.h"
#include "ir_transmit.h"
#include "matter_bridge.h"
#include "regza_codes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "http_srv";

static const char *WEBUI_HTML =
"<!DOCTYPE html><html lang='ja'><head>"
"<meta charset='UTF-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>ESP32-S3 Matter IR Bridge</title>"
"<style>"
"*{box-sizing:border-box;margin:0;padding:0}"
"body{font-family:system-ui,sans-serif;background:#0f172a;color:#e2e8f0;padding:16px;max-width:640px;margin:0 auto}"
"h1{font-size:1.25rem;color:#38bdf8;margin-bottom:4px}"
"h2{font-size:1rem;color:#94a3b8;margin:14px 0 8px}"
".card{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:12px;margin-bottom:12px}"
".row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px}"
"input,select{background:#0f172a;color:#e2e8f0;border:1px solid #475569;border-radius:6px;padding:7px 9px;font-size:.9rem;flex:1;min-width:110px}"
".btn{padding:8px 12px;border:none;border-radius:7px;background:#2563eb;color:#fff;font-size:.88rem;cursor:pointer}"
".btn.sec{background:#334155}.btn.warn{background:#dc2626}.btn.ok{background:#059669}"
".dev-item{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:8px 0;border-bottom:1px solid #334155}"
".dev-item:last-child{border-bottom:none}"
".grid{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}"
"#status{padding:8px 10px;border-radius:6px;background:#0f172a;border:1px solid #334155;font-size:.85rem;color:#38bdf8;margin-bottom:12px;word-break:break-all}"
"textarea{width:100%;height:76px;background:#0f172a;color:#e2e8f0;border:1px solid #475569;border-radius:6px;padding:6px;font-family:monospace;font-size:.8rem}"
"</style></head><body>"
"<h1>ESP32-S3 Matter IR Bridge</h1>"
"<div id='status'>準備完了 (Google Home 連携 &amp; 赤外線学習)</div>"
"<div class='card'><h2>登録デバイス (Google Home Bridged Endpoints)</h2>"
"<div id='devList'>読込中...</div>"
"<div class='row' style='margin-top:10px'>"
"<input id='d_id' placeholder='ID (例: light1)'>"
"<input id='d_name' placeholder='名前 (例: 照明1)'>"
"<select id='d_type'><option value='on_off_light'>照明 (On/Off Light)</option><option value='on_off_plug_in_unit'>家電プラグ (Plug)</option></select>"
"<button class='btn ok' onclick='addDev()'>追加</button>"
"</div></div>"
"<div class='card'><h2>リモコン学習 (PL-IRM1838B へ照射)</h2>"
"<div class='row'>"
"<input id='l_dev' placeholder='デバイスID (例: light1)' value='light1'>"
"<select id='l_cmd'><option value='toggle'>toggle (ON/OFF兼用)</option><option value='on'>on (個別ON)</option><option value='off'>off (個別OFF)</option><option value='power'>power</option></select>"
"<button class='btn' onclick='learn()'>10秒学習開始</button>"
"</div>"
"<div id='cmdList' style='margin-top:8px'></div></div>"
"<div class='card'><h2>REGZA プリセット送信</h2><div class='grid'>"
"<button class='btn warn' onclick=\"sendCmd('regza','power')\">電源</button>"
"<button class='btn sec' onclick=\"sendCmd('regza','vol_up')\">音量+</button>"
"<button class='btn sec' onclick=\"sendCmd('regza','ch_up')\">CH ▲</button>"
"<button class='btn sec' onclick=\"sendCmd('regza','input')\">入力</button>"
"<button class='btn sec' onclick=\"sendCmd('regza','vol_down')\">音量-</button>"
"<button class='btn sec' onclick=\"sendCmd('regza','ch_down')\">CH ▼</button>"
"</div></div>"
"<div class='card'><h2>他デバイス共有 (Export / Import)</h2>"
"<div class='row'><button class='btn sec' onclick='exportJson()'>エクスポート</button>"
"<button class='btn sec' onclick='importJson()'>インポート</button></div>"
"<textarea id='syncJson' placeholder='GET /learned の JSON を貼り付け'></textarea></div>"
"<script>"
"const st=m=>document.getElementById('status').textContent=m;"
"async function refresh(){"
"  const [dr,lr]=await Promise.all([fetch('/devices'),fetch('/learned')]);"
"  const j=await dr.json();const lj=await lr.json();"
"  const el=document.getElementById('devList');"
"  if(!j.devices.length){el.innerHTML='<small>未登録です。下のフォームから追加してください。</small>';}"
"  else{el.innerHTML=j.devices.map(d=>`<div class='dev-item'><div><b>${d.name}</b> <small>(${d.dev} / ep:${d.endpoint_id} / ${d.on?'ON':'OFF'})</small></div>"
"  <div class='row' style='margin:0'><button class='btn sec' onclick=\"l_dev.value='${d.dev}';st('学習対象を '+l_dev.value+' に選択')\">学習選択</button>"
"  <button class='btn ok' onclick=\"sendCmd('${d.dev}','on')\">ON</button>"
"  <button class='btn sec' onclick=\"sendCmd('${d.dev}','off')\">OFF</button>"
"  <button class='btn' onclick=\"sendCmd('${d.dev}','toggle')\">切替</button>"
"  <button class='btn warn' onclick=\"delDev('${d.dev}')\">削除</button></div></div>`).join('');}"
"  const cl=document.getElementById('cmdList');"
"  cl.innerHTML=lj.commands.length?lj.commands.map(c=>`<div class='dev-item'><small><b>${c.dev}</b> / ${c.cmd} (${c.proto.toUpperCase()})</small>"
"  <div class='row' style='margin:0'><button class='btn sec' onclick=\"sendCmd('${c.dev}','${c.cmd}')\">送信</button>"
"  <button class='btn warn' onclick=\"delCmd('${c.dev}','${c.cmd}')\">削除</button></div></div>`).join(''):'<small>学習済みコマンドなし</small>';"
"}"
"async function sendCmd(dev,cmd){const r=await fetch(`/send?dev=${encodeURIComponent(dev)}&cmd=${encodeURIComponent(cmd)}`,{method:'POST'});st(await r.text());refresh();}"
"async function addDev(){const body={dev:d_id.value.trim(),name:d_name.value.trim(),type:d_type.value};"
"  const r=await fetch('/devices',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});st(await r.text());refresh();}"
"async function delDev(dev){const r=await fetch(`/devices?dev=${encodeURIComponent(dev)}`,{method:'DELETE'});st(await r.text());refresh();}"
"async function delCmd(dev,cmd){const r=await fetch(`/learned?dev=${encodeURIComponent(dev)}&cmd=${encodeURIComponent(cmd)}`,{method:'DELETE'});st(await r.text());refresh();}"
"async function learn(){st('学習待機中... 10秒以内にリモコンを向けて押してください');"
"  const r=await fetch(`/learn?dev=${encodeURIComponent(l_dev.value.trim())}&cmd=${encodeURIComponent(l_cmd.value)}`,{method:'POST'});st(await r.text());refresh();}"
"async function exportJson(){const r=await fetch('/learned');syncJson.value=await r.text();st('エクスポートしました');}"
"async function importJson(){const r=await fetch('/learned/import',{method:'POST',headers:{'Content-Type':'application/json'},body:syncJson.value});st(await r.text());}"
"refresh();"
"</script></body></html>";

static esp_err_t read_req_body(httpd_req_t *req, char **out_buf, int max_bytes)
{
    int total = req->content_len;
    if (total <= 0 || total > max_bytes) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }
    char *buf = malloc((size_t)total + 1);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, buf + got, total - got);
        if (r <= 0) {
            free(buf);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Recv error");
            return ESP_FAIL;
        }
        got += r;
    }
    buf[total] = '\0';
    *out_buf = buf;
    return ESP_OK;
}

static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, WEBUI_HTML, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t send_post_handler(httpd_req_t *req)
{
    char qbuf[128] = {0};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query");
        return ESP_FAIL;
    }

    char dev_id[16] = "regza";
    httpd_query_key_value(qbuf, "dev", dev_id, sizeof(dev_id));

    char cmd_name[24] = {0};
    if (httpd_query_key_value(qbuf, "cmd", cmd_name, sizeof(cmd_name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'cmd' param");
        return ESP_FAIL;
    }

    esp_err_t err = ir_storage_send_cmd(dev_id, cmd_name);
    if (err != ESP_OK && (strcmp(cmd_name, "on") == 0 || strcmp(cmd_name, "off") == 0)) {
        err = ir_storage_send_power(dev_id, strcmp(cmd_name, "on") == 0);
    }
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Unknown dev/cmd");
        return ESP_FAIL;
    }

    const ir_device_t *dev = ir_storage_find_device(dev_id);
    if (dev) {
        if (strcmp(cmd_name, "on") == 0) {
            matter_bridge_sync_state(dev_id, true);
        } else if (strcmp(cmd_name, "off") == 0) {
            matter_bridge_sync_state(dev_id, false);
        } else if (strcmp(cmd_name, "toggle") == 0 || strcmp(cmd_name, "power") == 0) {
            matter_bridge_sync_state(dev_id, !dev->power_state);
        }
    }

    char resp[80];
    snprintf(resp, sizeof(resp), "OK: %s/%s", dev_id, cmd_name);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t send_raw_post_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (read_req_body(req, &body, 4096) != ESP_OK) return ESP_FAIL;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *pat = cJSON_GetObjectItem(root, "pattern");
    int n = cJSON_IsArray(pat) ? cJSON_GetArraySize(pat) : 0;
    if (n <= 0 || n > 512) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid 'pattern' array");
        return ESP_FAIL;
    }

    uint16_t *pattern = malloc((size_t)n * sizeof(uint16_t));
    if (!pattern) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }
    for (int i = 0; i < n; i++) {
        pattern[i] = (uint16_t)cJSON_GetNumberValue(cJSON_GetArrayItem(pat, i));
    }
    cJSON_Delete(root);

    ir_send_raw(pattern, (size_t)n);
    free(pattern);

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK: raw sent", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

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

static esp_err_t learn_post_handler(httpd_req_t *req)
{
    char qbuf[128] = {0};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query");
        return ESP_FAIL;
    }

    char dev_id[16] = {0};
    char cmd_name[16] = {0};
    if (httpd_query_key_value(qbuf, "dev", dev_id, sizeof(dev_id)) != ESP_OK ||
        httpd_query_key_value(qbuf, "cmd", cmd_name, sizeof(cmd_name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Require 'dev' and 'cmd'");
        return ESP_FAIL;
    }

    uint16_t *pattern = malloc(IR_STORAGE_MAX_RAW_LEN * sizeof(uint16_t));
    if (!pattern) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }

    size_t len = 0;
    ESP_LOGI(TAG, "Waiting 10s to learn IR for %s/%s...", dev_id, cmd_name);
    if (!ir_rx_learn(pattern, IR_STORAGE_MAX_RAW_LEN, &len, 10000)) {
        free(pattern);
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "IR learn timeout");
        return ESP_FAIL;
    }

    ir_proto_t proto = IR_PROTO_RAW;
    esp_err_t err = ir_storage_save_cmd_auto(dev_id, cmd_name, pattern, len, &proto);
    free(pattern);

    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "NVS save failed");
        return ESP_FAIL;
    }

    const ir_cmd_record_t *rec = ir_storage_find_cmd(dev_id, cmd_name);
    char resp[144];
    if (proto == IR_PROTO_NEC && rec) {
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"dev\":\"%s\",\"cmd\":\"%s\",\"proto\":\"nec\",\"addr\":%u,\"code\":%u,\"pulses\":%u}",
                 dev_id, cmd_name, rec->nec_addr, rec->nec_cmd, (unsigned)len);
    } else if (proto == IR_PROTO_AEHA && rec) {
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"dev\":\"%s\",\"cmd\":\"%s\",\"proto\":\"aeha\",\"bits\":%u,\"pulses\":%u}",
                 dev_id, cmd_name, rec->aeha_bits, (unsigned)len);
    } else {
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"dev\":\"%s\",\"cmd\":\"%s\",\"proto\":\"raw\",\"pulses\":%u}",
                 dev_id, cmd_name, (unsigned)len);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t learned_get_handler(httpd_req_t *req)
{
    char *json = ir_storage_export_json();
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
    free(json);
    return ESP_OK;
}

static esp_err_t learned_import_post_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (read_req_body(req, &body, 16384) != ESP_OK) return ESP_FAIL;

    int imported = 0;
    esp_err_t err = ir_storage_import_json(body, &imported);
    free(body);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    char resp[64];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"imported\":%d}", imported);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t learned_delete_handler(httpd_req_t *req)
{
    char qbuf[128] = {0};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query");
        return ESP_FAIL;
    }
    char dev_id[16] = {0}, cmd_name[16] = {0};
    if (httpd_query_key_value(qbuf, "dev", dev_id, sizeof(dev_id)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'dev'");
        return ESP_FAIL;
    }
    httpd_query_key_value(qbuf, "cmd", cmd_name, sizeof(cmd_name));

    if (ir_storage_delete_cmd(dev_id, cmd_name) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK: deleted", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t devices_get_handler(httpd_req_t *req)
{
    char *json = ir_storage_devices_json();
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
    free(json);
    return ESP_OK;
}

static esp_err_t devices_post_handler(httpd_req_t *req)
{
    char *body = NULL;
    if (read_req_body(req, &body, 1024) != ESP_OK) return ESP_FAIL;

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *j_dev  = cJSON_GetObjectItem(root, "dev");
    cJSON *j_name = cJSON_GetObjectItem(root, "name");
    cJSON *j_type = cJSON_GetObjectItem(root, "type");
    if (!cJSON_IsString(j_dev) || !j_dev->valuestring[0]) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'dev'");
        return ESP_FAIL;
    }

    ir_dev_type_t dtype = IR_DEV_ON_OFF_LIGHT;
    if (cJSON_IsString(j_type) && strcmp(j_type->valuestring, "on_off_plug_in_unit") == 0) {
        dtype = IR_DEV_ON_OFF_PLUGIN;
    }
    const char *label = (cJSON_IsString(j_name) && j_name->valuestring[0]) ? j_name->valuestring : j_dev->valuestring;
    esp_err_t err = matter_bridge_add_device(j_dev->valuestring, label, dtype);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Bridge add failed");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK: bridged device saved", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t devices_delete_handler(httpd_req_t *req)
{
    char qbuf[128] = {0};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing query");
        return ESP_FAIL;
    }
    char dev_id[16] = {0};
    if (httpd_query_key_value(qbuf, "dev", dev_id, sizeof(dev_id)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing 'dev'");
        return ESP_FAIL;
    }
    if (matter_bridge_remove_device(dev_id) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Device not found");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_send(req, "OK: device removed", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

void http_server_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.lru_purge_enable = true;
    config.max_uri_handlers = 16;
    config.stack_size       = 6144;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_start(&server, &config));

    const httpd_uri_t routes[] = {
        { .uri = "/",               .method = HTTP_GET,    .handler = root_get_handler           },
        { .uri = "/send",           .method = HTTP_POST,   .handler = send_post_handler          },
        { .uri = "/send_raw",       .method = HTTP_POST,   .handler = send_raw_post_handler      },
        { .uri = "/commands",       .method = HTTP_GET,    .handler = commands_get_handler       },
        { .uri = "/learn",          .method = HTTP_POST,   .handler = learn_post_handler         },
        { .uri = "/learned",        .method = HTTP_GET,    .handler = learned_get_handler        },
        { .uri = "/learned/import", .method = HTTP_POST,   .handler = learned_import_post_handler},
        { .uri = "/learned",        .method = HTTP_DELETE, .handler = learned_delete_handler     },
        { .uri = "/devices",        .method = HTTP_GET,    .handler = devices_get_handler        },
        { .uri = "/devices",        .method = HTTP_POST,   .handler = devices_post_handler       },
        { .uri = "/devices",        .method = HTTP_DELETE, .handler = devices_delete_handler     },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }

    ESP_LOGI(TAG, "HTTP server started (%u routes)", (unsigned)(sizeof(routes) / sizeof(routes[0])));
}
