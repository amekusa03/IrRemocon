#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sdkconfig.h"

/**
 * @brief IR受信モジュール (RMT RX使用)
 *
 * PL-IRM1838B (アクティブLOW出力) を IR_RX_GPIO (デフォルト GPIO1) で受信し、
 * RAW パルス列 (μs単位の mark/space 交互配列) として取得する。
 */

#ifdef CONFIG_IR_RX_GPIO
#  define IR_RX_GPIO          CONFIG_IR_RX_GPIO
#else
#  define IR_RX_GPIO          1
#endif

#ifdef CONFIG_IR_ECHO_GUARD_MS
#  define IR_RX_ECHO_GUARD_US ((int64_t)CONFIG_IR_ECHO_GUARD_MS * 1000LL)
#else
#  define IR_RX_ECHO_GUARD_US 200000LL
#endif

/**
 * @brief RMT RX ドライバを初期化する
 */
void ir_rx_init(void);

/**
 * @brief 自機 IR 送信の開始・完了を通知し、自己エコーをマスクする
 *
 * @param tx_active true: 送信開始（RX受信破棄）、false: 送信完了（ガードタイマー開始）
 */
void ir_rx_set_tx_guard(bool tx_active);

/**
 * @brief 1フレーム分の赤外線信号を受信する (パッシブ待受タスク専用)
 *
 * 学習リクエスト待機中 (ir_rx_learn) に受信した場合は内部で学習側へ引き渡し、false を返す。
 *
 * @param out_pattern mark/space を交互に格納する配列 [μs]
 * @param max_len     out_pattern の最大要素数
 * @param out_len     受信した要素数が格納される
 * @param timeout_ms  タイムアウト [ms] (portMAX_DELAY相当は UINT32_MAX)
 * @return true 通常受信成功 / false タイムアウト・ノイズ・自己エコー・学習引渡済み
 */
bool ir_rx_receive(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms);

/**
 * @brief HTTP /learn 用に次の1フレームを受信待機する (他リモコン学習用)
 */
bool ir_rx_learn(uint16_t *out_pattern, size_t max_len, size_t *out_len, uint32_t timeout_ms);

/**
 * @brief 受信した RAW パルス列が NEC フォーマットであればデコードする
 *
 * @param pattern  mark/space 配列 [μs]
 * @param len      要素数
 * @param out_addr デコードしたアドレス (8bit、拡張NEC時は下位8bit)
 * @param out_cmd  デコードしたコマンド (8bit)
 * @return true NEC デコード成功 / false 非NECまたはチェックサム不一致
 */
bool ir_decode_nec(const uint16_t *pattern, size_t len, uint8_t *out_addr, uint8_t *out_cmd);

/**
 * @brief 受信した RAW パルス列が AEHA フォーマットであればデコードする (16〜128bit)
 *
 * @param pattern   mark/space 配列 [μs]
 * @param len       要素数
 * @param out_data  デコードしたバイト列 (LSBファースト)
 * @param max_bytes out_data バッファ長 (16バイト推奨)
 * @param out_bits  デコードしたビット数
 * @return true AEHA デコード成功 / false 非AEHA
 */
bool ir_decode_aeha(const uint16_t *pattern, size_t len, uint8_t *out_data, size_t max_bytes, size_t *out_bits);
