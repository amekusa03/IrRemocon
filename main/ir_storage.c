/*
 * ir_storage.c
 * 学習済み IR コマンドと Matter Bridged デバイス定義の NVS 永続化・照合・同期
 */

#include "ir_storage.h"
#include "ir_receive.h"
#include "ir_transmit.h"
#include "regza_codes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "ir_storage";

#define NVS_NS_STORAGE "ir_store"
#define NVS_KEY_DEVS   "devices"
#define NVS_KEY_CMDS   "cmds"

static ir_device_t     s_devices[IR_STORAGE_MAX_DEVICES];
static ir_cmd_record_t s_cmds[IR_STORAGE_MAX_COMMANDS];
static SemaphoreHandle_t s_lock = NULL;

static void lock_take(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void lock_give(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static esp_err_t persist_blob(const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS_STORAGE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void load_blob(const char *key, void *dst, size_t expected_len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS_STORAGE, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = expected_len;
    esp_err_t err = nvs_get_blob(h, key, dst, &len);
    if (err == ESP_OK && len == expected_len) {
        ESP_LOGI(TAG, "Loaded NVS blob '%s' (%u bytes)", key, (unsigned)len);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "NVS blob '%s' load skipped (err=%d, len=%u)", key, err, (unsigned)len);
        memset(dst, 0, expected_len);
    }
    nvs_close(h);
}

esp_err_t ir_storage_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    memset(s_devices, 0, sizeof(s_devices));
    memset(s_cmds, 0, sizeof(s_cmds));
    load_blob(NVS_KEY_DEVS, s_devices, sizeof(s_devices));
    load_blob(NVS_KEY_CMDS, s_cmds, sizeof(s_cmds));
    return ESP_OK;
}

static int find_device_idx(const char *dev_id)
{
    if (!dev_id || !dev_id[0]) return -1;
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (s_devices[i].used && strcmp(s_devices[i].dev_id, dev_id) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_cmd_idx(const char *dev_id, const char *cmd_name)
{
    if (!dev_id || !cmd_name) return -1;
    for (int i = 0; i < IR_STORAGE_MAX_COMMANDS; i++) {
        if (s_cmds[i].used &&
            strcmp(s_cmds[i].dev_id, dev_id) == 0 &&
            strcmp(s_cmds[i].cmd_name, cmd_name) == 0) {
            return i;
        }
    }
    return -1;
}

esp_err_t ir_storage_upsert_device(const char *dev_id, const char *name, ir_dev_type_t type,
                                   uint16_t endpoint_id, bool power_state)
{
    if (!dev_id || !dev_id[0]) return ESP_ERR_INVALID_ARG;
    lock_take();

    int idx = find_device_idx(dev_id);
    if (idx < 0) {
        for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
            if (!s_devices[i].used) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0) {
        lock_give();
        return ESP_ERR_NO_MEM;
    }

    s_devices[idx].used = true;
    strlcpy(s_devices[idx].dev_id, dev_id, sizeof(s_devices[idx].dev_id));
    strlcpy(s_devices[idx].name, (name && name[0]) ? name : dev_id, sizeof(s_devices[idx].name));
    s_devices[idx].type = type;
    if (endpoint_id != 0) {
        s_devices[idx].endpoint_id = endpoint_id;
    }
    s_devices[idx].power_state = power_state;

    esp_err_t err = persist_blob(NVS_KEY_DEVS, s_devices, sizeof(s_devices));
    lock_give();
    return err;
}

esp_err_t ir_storage_set_endpoint(const char *dev_id, uint16_t endpoint_id)
{
    lock_take();
    int idx = find_device_idx(dev_id);
    if (idx < 0) {
        lock_give();
        return ESP_ERR_NOT_FOUND;
    }
    s_devices[idx].endpoint_id = endpoint_id;
    esp_err_t err = persist_blob(NVS_KEY_DEVS, s_devices, sizeof(s_devices));
    lock_give();
    return err;
}

esp_err_t ir_storage_set_power_state(const char *dev_id, bool power_state)
{
    lock_take();
    int idx = find_device_idx(dev_id);
    if (idx < 0) {
        lock_give();
        return ESP_ERR_NOT_FOUND;
    }
    s_devices[idx].power_state = power_state;
    esp_err_t err = persist_blob(NVS_KEY_DEVS, s_devices, sizeof(s_devices));
    lock_give();
    return err;
}

esp_err_t ir_storage_delete_device(const char *dev_id)
{
    lock_take();
    int idx = find_device_idx(dev_id);
    if (idx < 0) {
        lock_give();
        return ESP_ERR_NOT_FOUND;
    }
    memset(&s_devices[idx], 0, sizeof(s_devices[idx]));
    esp_err_t err = persist_blob(NVS_KEY_DEVS, s_devices, sizeof(s_devices));
    lock_give();
    return err;
}

const ir_device_t *ir_storage_find_device(const char *dev_id)
{
    int idx = find_device_idx(dev_id);
    return (idx >= 0) ? &s_devices[idx] : NULL;
}

const ir_device_t *ir_storage_find_by_endpoint(uint16_t endpoint_id)
{
    if (endpoint_id == 0) return NULL;
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (s_devices[i].used && s_devices[i].endpoint_id == endpoint_id) {
            return &s_devices[i];
        }
    }
    return NULL;
}

size_t ir_storage_get_devices(ir_device_t *out_list, size_t max_count)
{
    if (!out_list || max_count == 0) return 0;
    lock_take();
    size_t n = 0;
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES && n < max_count; i++) {
        if (s_devices[i].used) {
            out_list[n++] = s_devices[i];
        }
    }
    lock_give();
    return n;
}

static esp_err_t save_cmd_internal(const char *dev_id, const char *cmd_name,
                                     const uint16_t *pattern, size_t len,
                                     ir_proto_t proto, uint8_t nec_addr, uint8_t nec_cmd,
                                     const uint8_t *aeha_data, uint8_t aeha_bits)
{
    if (!dev_id || !dev_id[0] || !cmd_name || !cmd_name[0] || !pattern || len < 4) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_take();

    int idx = find_cmd_idx(dev_id, cmd_name);
    if (idx < 0) {
        for (int i = 0; i < IR_STORAGE_MAX_COMMANDS; i++) {
            if (!s_cmds[i].used) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0) {
        lock_give();
        return ESP_ERR_NO_MEM;
    }

    size_t copy_len = (len > IR_STORAGE_MAX_RAW_LEN) ? IR_STORAGE_MAX_RAW_LEN : len;
    memset(&s_cmds[idx], 0, sizeof(s_cmds[idx]));
    s_cmds[idx].used = true;
    strlcpy(s_cmds[idx].dev_id, dev_id, sizeof(s_cmds[idx].dev_id));
    strlcpy(s_cmds[idx].cmd_name, cmd_name, sizeof(s_cmds[idx].cmd_name));
    s_cmds[idx].proto = proto;
    s_cmds[idx].nec_addr = nec_addr;
    s_cmds[idx].nec_cmd = nec_cmd;
    s_cmds[idx].aeha_bits = aeha_bits;
    if (aeha_data && aeha_bits > 0) {
        size_t nbytes = (aeha_bits + 7) / 8;
        if (nbytes > sizeof(s_cmds[idx].aeha_data)) nbytes = sizeof(s_cmds[idx].aeha_data);
        memcpy(s_cmds[idx].aeha_data, aeha_data, nbytes);
    }
    s_cmds[idx].raw_len = (uint16_t)copy_len;
    memcpy(s_cmds[idx].raw_pattern, pattern, copy_len * sizeof(uint16_t));

    esp_err_t err = persist_blob(NVS_KEY_CMDS, s_cmds, sizeof(s_cmds));
    lock_give();
    ESP_LOGI(TAG, "Saved IR cmd %s/%s (%s, %u pulses)",
             dev_id, cmd_name,
             proto == IR_PROTO_NEC ? "NEC" : (proto == IR_PROTO_AEHA ? "AEHA" : "RAW"),
             (unsigned)copy_len);
    return err;
}

esp_err_t ir_storage_save_cmd_auto(const char *dev_id, const char *cmd_name,
                                   const uint16_t *pattern, size_t len,
                                   ir_proto_t *out_proto)
{
    uint8_t nec_addr = 0, nec_cmd = 0;
    uint8_t aeha_data[16] = {0};
    size_t  aeha_bits = 0;
    ir_proto_t proto = IR_PROTO_RAW;

    if (ir_decode_nec(pattern, len, &nec_addr, &nec_cmd)) {
        proto = IR_PROTO_NEC;
    } else if (ir_decode_aeha(pattern, len, aeha_data, sizeof(aeha_data), &aeha_bits)) {
        proto = IR_PROTO_AEHA;
    }
    if (out_proto) *out_proto = proto;
    return save_cmd_internal(dev_id, cmd_name, pattern, len, proto, nec_addr, nec_cmd,
                             aeha_data, (uint8_t)aeha_bits);
}

esp_err_t ir_storage_save_cmd_raw(const char *dev_id, const char *cmd_name,
                                  const uint16_t *pattern, size_t len,
                                  bool is_nec, uint8_t nec_addr, uint8_t nec_cmd)
{
    if (is_nec) {
        return save_cmd_internal(dev_id, cmd_name, pattern, len, IR_PROTO_NEC, nec_addr, nec_cmd, NULL, 0);
    }
    return ir_storage_save_cmd_auto(dev_id, cmd_name, pattern, len, NULL);
}

const ir_cmd_record_t *ir_storage_find_cmd(const char *dev_id, const char *cmd_name)
{
    int idx = find_cmd_idx(dev_id, cmd_name);
    return (idx >= 0) ? &s_cmds[idx] : NULL;
}

esp_err_t ir_storage_delete_cmd(const char *dev_id, const char *cmd_name)
{
    if (!dev_id || !dev_id[0]) return ESP_ERR_INVALID_ARG;
    lock_take();

    bool changed = false;
    for (int i = 0; i < IR_STORAGE_MAX_COMMANDS; i++) {
        if (!s_cmds[i].used) continue;
        if (strcmp(s_cmds[i].dev_id, dev_id) == 0 &&
            (!cmd_name || !cmd_name[0] || strcmp(s_cmds[i].cmd_name, cmd_name) == 0)) {
            memset(&s_cmds[i], 0, sizeof(s_cmds[i]));
            changed = true;
        }
    }
    esp_err_t err = changed ? persist_blob(NVS_KEY_CMDS, s_cmds, sizeof(s_cmds)) : ESP_ERR_NOT_FOUND;
    lock_give();
    return err;
}

esp_err_t ir_storage_send_cmd(const char *dev_id, const char *cmd_name)
{
    if (!cmd_name || !cmd_name[0]) return ESP_ERR_INVALID_ARG;
    const char *target_dev = (dev_id && dev_id[0]) ? dev_id : "regza";

    ir_cmd_record_t copy;
    bool found = false;
    lock_take();
    int idx = find_cmd_idx(target_dev, cmd_name);
    if (idx >= 0) {
        copy = s_cmds[idx];
        found = true;
    }
    lock_give();

    if (found) {
        if (copy.proto == IR_PROTO_NEC) {
            ir_send_nec(copy.nec_addr, copy.nec_cmd);
        } else if (copy.proto == IR_PROTO_AEHA && copy.aeha_bits > 0) {
            ir_send_aeha(copy.aeha_data, copy.aeha_bits);
        } else {
            ir_send_raw(copy.raw_pattern, copy.raw_len);
        }
        return ESP_OK;
    }

    /* regza プリセットフォールバック */
    if (strcmp(target_dev, "regza") == 0) {
        uint8_t code = 0;
        if (regza_find_command(cmd_name, &code)) {
            ir_send_nec(REGZA_ADDR, code);
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t ir_storage_send_power(const char *dev_id, bool turn_on)
{
    if (!dev_id || !dev_id[0]) return ESP_ERR_INVALID_ARG;

    const char *preferred = turn_on ? "on" : "off";
    if (ir_storage_send_cmd(dev_id, preferred) == ESP_OK) {
        return ESP_OK;
    }
    if (ir_storage_send_cmd(dev_id, "toggle") == ESP_OK) {
        return ESP_OK;
    }
    return ir_storage_send_cmd(dev_id, "power");
}

static bool pulses_match_approx(const uint16_t *a, size_t len_a, const uint16_t *b, size_t len_b)
{
    size_t min_len = (len_a < len_b) ? len_a : len_b;
    size_t diff_len = (len_a > len_b) ? (len_a - len_b) : (len_b - len_a);
    if (min_len < 12 || diff_len > 2) {
        return false;
    }
    /* パルス幅 ±25% (最小 150us 許容) で85%以上一致するか判定 */
    size_t matched = 0;
    for (size_t i = 0; i < min_len; i++) {
        uint32_t va = a[i];
        uint32_t vb = b[i];
        uint32_t diff = (va > vb) ? (va - vb) : (vb - va);
        uint32_t tol = (va / 4u);
        if (tol < 150u) tol = 150u;
        if (diff <= tol) {
            matched++;
        }
    }
    return (matched * 100u) >= (min_len * 85u);
}

bool ir_storage_match_rx(const uint16_t *pattern, size_t len,
                         char *out_dev_id, size_t dev_id_sz,
                         char *out_cmd_name, size_t cmd_sz)
{
    if (!pattern || len < 4) return false;

    uint8_t rx_addr = 0, rx_cmd = 0;
    bool rx_is_nec = ir_decode_nec(pattern, len, &rx_addr, &rx_cmd);

    uint8_t rx_aeha[16] = {0};
    size_t  rx_aeha_bits = 0;
    bool rx_is_aeha = !rx_is_nec && ir_decode_aeha(pattern, len, rx_aeha, sizeof(rx_aeha), &rx_aeha_bits);

    lock_take();
    for (int i = 0; i < IR_STORAGE_MAX_COMMANDS; i++) {
        if (!s_cmds[i].used) continue;
        /* 未登録・削除済みデバイスのコマンドにはマッチさせない */
        if (find_device_idx(s_cmds[i].dev_id) < 0) continue;

        bool hit = false;
        if (rx_is_nec && s_cmds[i].proto == IR_PROTO_NEC) {
            hit = (s_cmds[i].nec_addr == rx_addr && s_cmds[i].nec_cmd == rx_cmd);
        } else if (rx_is_aeha && s_cmds[i].proto == IR_PROTO_AEHA) {
            size_t nbytes = (rx_aeha_bits + 7) / 8;
            hit = (s_cmds[i].aeha_bits == rx_aeha_bits &&
                   memcmp(s_cmds[i].aeha_data, rx_aeha, nbytes) == 0);
        } else {
            hit = pulses_match_approx(pattern, len, s_cmds[i].raw_pattern, s_cmds[i].raw_len);
        }

        if (hit) {
            if (out_dev_id && dev_id_sz > 0) {
                strlcpy(out_dev_id, s_cmds[i].dev_id, dev_id_sz);
            }
            if (out_cmd_name && cmd_sz > 0) {
                strlcpy(out_cmd_name, s_cmds[i].cmd_name, cmd_sz);
            }
            lock_give();
            return true;
        }
    }
    lock_give();
    return false;
}

char *ir_storage_devices_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "devices");

    lock_take();
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (!s_devices[i].used) continue;
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "dev", s_devices[i].dev_id);
        cJSON_AddStringToObject(d, "name", s_devices[i].name);
        cJSON_AddStringToObject(d, "type",
                                s_devices[i].type == IR_DEV_ON_OFF_LIGHT ? "on_off_light" : "on_off_plug_in_unit");
        cJSON_AddNumberToObject(d, "endpoint_id", s_devices[i].endpoint_id);
        cJSON_AddBoolToObject(d, "on", s_devices[i].power_state);
        cJSON_AddItemToArray(arr, d);
    }
    lock_give();

    char *str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return str;
}

char *ir_storage_export_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *devs = cJSON_AddArrayToObject(root, "devices");
    cJSON *cmds = cJSON_AddArrayToObject(root, "commands");

    lock_take();
    for (int i = 0; i < IR_STORAGE_MAX_DEVICES; i++) {
        if (!s_devices[i].used) continue;
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "dev", s_devices[i].dev_id);
        cJSON_AddStringToObject(d, "name", s_devices[i].name);
        cJSON_AddStringToObject(d, "type",
                                s_devices[i].type == IR_DEV_ON_OFF_LIGHT ? "on_off_light" : "on_off_plug_in_unit");
        cJSON_AddItemToArray(devs, d);
    }
    for (int i = 0; i < IR_STORAGE_MAX_COMMANDS; i++) {
        if (!s_cmds[i].used) continue;
        cJSON *c = cJSON_CreateObject();
        cJSON_AddStringToObject(c, "dev", s_cmds[i].dev_id);
        cJSON_AddStringToObject(c, "cmd", s_cmds[i].cmd_name);
        const char *proto_str = (s_cmds[i].proto == IR_PROTO_NEC) ? "nec" :
                                (s_cmds[i].proto == IR_PROTO_AEHA ? "aeha" : "raw");
        cJSON_AddStringToObject(c, "proto", proto_str);
        if (s_cmds[i].proto == IR_PROTO_NEC) {
            cJSON_AddNumberToObject(c, "addr", s_cmds[i].nec_addr);
            cJSON_AddNumberToObject(c, "code", s_cmds[i].nec_cmd);
        } else if (s_cmds[i].proto == IR_PROTO_AEHA) {
            cJSON_AddNumberToObject(c, "bits", s_cmds[i].aeha_bits);
        }
        cJSON *pat = cJSON_AddArrayToObject(c, "pattern");
        for (uint16_t k = 0; k < s_cmds[i].raw_len; k++) {
            cJSON_AddItemToArray(pat, cJSON_CreateNumber(s_cmds[i].raw_pattern[k]));
        }
        cJSON_AddItemToArray(cmds, c);
    }
    lock_give();

    char *str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return str;
}

esp_err_t ir_storage_import_json(const char *json_str, int *out_imported_cmds)
{
    if (!json_str) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(json_str);
    if (!root) return ESP_ERR_INVALID_ARG;

    int count = 0;
    cJSON *cmds = cJSON_GetObjectItem(root, "commands");
    if (cJSON_IsArray(cmds)) {
        int n = cJSON_GetArraySize(cmds);
        for (int i = 0; i < n; i++) {
            cJSON *item = cJSON_GetArrayItem(cmds, i);
            cJSON *j_dev = cJSON_GetObjectItem(item, "dev");
            cJSON *j_cmd = cJSON_GetObjectItem(item, "cmd");
            cJSON *j_pat = cJSON_GetObjectItem(item, "pattern");
            if (!cJSON_IsString(j_dev) || !cJSON_IsString(j_cmd) || !cJSON_IsArray(j_pat)) {
                continue;
            }
            int pn = cJSON_GetArraySize(j_pat);
            if (pn < 4) continue;
            if (pn > IR_STORAGE_MAX_RAW_LEN) pn = IR_STORAGE_MAX_RAW_LEN;

            uint16_t buf[IR_STORAGE_MAX_RAW_LEN];
            for (int k = 0; k < pn; k++) {
                buf[k] = (uint16_t)cJSON_GetNumberValue(cJSON_GetArrayItem(j_pat, k));
            }
            cJSON *j_proto = cJSON_GetObjectItem(item, "proto");
            cJSON *j_addr  = cJSON_GetObjectItem(item, "addr");
            cJSON *j_code  = cJSON_GetObjectItem(item, "code");
            bool is_nec = (cJSON_IsString(j_proto) && strcmp(j_proto->valuestring, "nec") == 0 &&
                           cJSON_IsNumber(j_addr) && cJSON_IsNumber(j_code));
            uint8_t addr = is_nec ? (uint8_t)j_addr->valueint : 0;
            uint8_t code = is_nec ? (uint8_t)j_code->valueint : 0;
            if (ir_storage_save_cmd_raw(j_dev->valuestring, j_cmd->valuestring, buf, (size_t)pn,
                                        is_nec, addr, code) == ESP_OK) {
                count++;
            }
        }
    }

    cJSON_Delete(root);
    if (out_imported_cmds) *out_imported_cmds = count;
    return ESP_OK;
}
