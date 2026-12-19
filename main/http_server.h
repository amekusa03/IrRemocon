#pragma once

/**
 * @brief HTTP サーバーモジュール
 *
 * エンドポイント一覧:
 *   GET  /                    → Web UI (HTML)
 *   POST /send?cmd=<name>     → REGZA NEC コマンド送信
 *   POST /send_raw            → JSON ボディで生パルス送信
 *                               {"pattern": [9000,4500,562,...]}
 *   GET  /commands            → 利用可能コマンド一覧 (JSON)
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
