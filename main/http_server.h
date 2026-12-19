#pragma once

/**
 * @brief HTTP サーバーモジュール
 *
 * エンドポイント一覧:
 *   GET    /                        → Web UI (HTML)
 *   POST   /send?dev=<id>&cmd=<c>   → 学習済みコマンド送信
 *   POST   /send_raw                → JSON ボディで生パルス送信
 *                                     {"pattern": [9000,4500,562,...]}
 *   POST   /learn?dev=<id>&cmd=<c>  → リモコン学習 (NVS 保存)
 *   GET    /learned                 → 学習済みデータ JSON エクスポート
 *   POST   /learned/import          → 他機学習データ JSON インポート
 *   DELETE /learned?dev=<id>&cmd=   → 学習済みコマンド削除
 *   GET/POST/DELETE /devices        → Matter Bridged デバイス管理
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief HTTP サーバーを起動する
 *        WiFi 接続後に一度だけ呼ぶ
 */
void http_server_start(void);

#ifdef __cplusplus
}
#endif
