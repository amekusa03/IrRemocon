#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "ir_storage.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ESP-Matter Bridge (Aggregator + 動的 Bridged Endpoints) を初期化・起動する
 *        Wi-Fi IP 取得後に HTTP Web UI サーバーも起動する
 */
esp_err_t matter_bridge_start(void);

/**
 * @brief Bridged デバイスを NVS 登録＋Matter Endpoint として追加（既存時は名称/型更新）
 */
esp_err_t matter_bridge_add_device(const char *dev_id, const char *name, ir_dev_type_t type);

/**
 * @brief Bridged デバイスを削除（Matter Endpoint 破棄 + NVS 削除）
 */
esp_err_t matter_bridge_remove_device(const char *dev_id);

/**
 * @brief 物理リモコン受信時に一致したコマンドに応じて Matter OnOff ステータスを反転・同期する
 */
void matter_bridge_on_ir_received(const uint16_t *pattern, size_t len);

/**
 * @brief HTTP API (/send) 等から電源状態を更新したときも Matter 側へ反映する
 */
void matter_bridge_sync_state(const char *dev_id, bool power_on);

/**
 * @brief Matter ファクトリーリセット (Wi-Fi/ペアリング情報初期化後に再起動)
 */
void matter_bridge_factory_reset(void);

#ifdef __cplusplus
}
#endif
