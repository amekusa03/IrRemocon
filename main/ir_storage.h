#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IR_STORAGE_MAX_DEVICES   12
#define IR_STORAGE_MAX_COMMANDS  32
#define IR_STORAGE_MAX_RAW_LEN   192

typedef enum {
    IR_DEV_ON_OFF_LIGHT = 0,
    IR_DEV_ON_OFF_PLUGIN = 1,
} ir_dev_type_t;

typedef enum {
    IR_PROTO_RAW  = 0,
    IR_PROTO_NEC  = 1,
    IR_PROTO_AEHA = 2,
} ir_proto_t;

typedef struct {
    bool          used;
    char          dev_id[16];
    char          name[33];
    ir_dev_type_t type;
    uint16_t      endpoint_id;
    bool          power_state;
} ir_device_t;

typedef struct {
    bool       used;
    char       dev_id[16];
    char       cmd_name[16];
    ir_proto_t proto;
    uint8_t    nec_addr;
    uint8_t    nec_cmd;
    uint8_t    aeha_bits;
    uint8_t    aeha_data[16];
    uint16_t   raw_len;
    uint16_t   raw_pattern[IR_STORAGE_MAX_RAW_LEN];
} ir_cmd_record_t;

/**
 * @brief NVS からデバイス定義および学習済みコマンドを読み込む
 */
esp_err_t ir_storage_init(void);

/** デバイス管理 */
esp_err_t ir_storage_upsert_device(const char *dev_id, const char *name, ir_dev_type_t type,
                                   uint16_t endpoint_id, bool power_state);
esp_err_t ir_storage_set_endpoint(const char *dev_id, uint16_t endpoint_id);
esp_err_t ir_storage_set_power_state(const char *dev_id, bool power_state);
esp_err_t ir_storage_delete_device(const char *dev_id);
const ir_device_t *ir_storage_find_device(const char *dev_id);
const ir_device_t *ir_storage_find_by_endpoint(uint16_t endpoint_id);
size_t ir_storage_get_devices(ir_device_t *out_list, size_t max_count);

/** 学習済みコマンド管理 (NEC / AEHA 自動判別 + RAW フォールバック) */
esp_err_t ir_storage_save_cmd_auto(const char *dev_id, const char *cmd_name,
                                   const uint16_t *pattern, size_t len,
                                   ir_proto_t *out_proto);
esp_err_t ir_storage_save_cmd_raw(const char *dev_id, const char *cmd_name,
                                  const uint16_t *pattern, size_t len,
                                  bool is_nec, uint8_t nec_addr, uint8_t nec_cmd);
const ir_cmd_record_t *ir_storage_find_cmd(const char *dev_id, const char *cmd_name);
esp_err_t ir_storage_delete_cmd(const char *dev_id, const char *cmd_name);

/**
 * @brief 指定デバイス・コマンドの赤外線を送信する（学習済み優先、regza はプリセットフォールバック）
 */
esp_err_t ir_storage_send_cmd(const char *dev_id, const char *cmd_name);

/**
 * @brief Matter On/Off 操作時に送信する最適なコマンドを選ぶ ("on"/"off" 優先、なければ "toggle"/"power")
 */
esp_err_t ir_storage_send_power(const char *dev_id, bool turn_on);

/**
 * @brief パッシブ受信した IR 波形を学習済みコマンドと照合する (NEC一致または RAW ±25% 近似一致)
 *
 * @return true 一致あり（out_dev_id / out_cmd_name に格納）
 */
bool ir_storage_match_rx(const uint16_t *pattern, size_t len,
                         char *out_dev_id, size_t dev_id_sz,
                         char *out_cmd_name, size_t cmd_sz);

/**
 * @brief デバイス一覧および学習済みコマンド一覧の JSON 文字列を生成する (呼び出し側で free)
 */
char *ir_storage_export_json(void);
char *ir_storage_devices_json(void);

/**
 * @brief 他デバイスからエクスポートされた JSON をインポートして NVS へ保存する
 */
esp_err_t ir_storage_import_json(const char *json_str, int *out_imported_cmds);

#ifdef __cplusplus
}
#endif
