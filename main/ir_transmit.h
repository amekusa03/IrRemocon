#pragma once
#include <stdint.h>
#include <stddef.h>

/**
 * @brief IR送信モジュール (RMT使用)
 *
 * NEC / AEHA 両プロトコル対応
 * GPIO5 (IR_TX_GPIO) に 38kHz キャリアで変調して送信する
 */

#define IR_TX_GPIO      5          /* 赤外線LED制御GPIO */
#define IR_CARRIER_HZ   38000      /* キャリア周波数 38kHz */

/**
 * @brief RMTドライバを初期化する
 *        アプリ起動時に一度だけ呼ぶ
 */
void ir_tx_init(void);

/**
 * @brief NEC プロトコルでデータを送信する
 *
 * @param address   8bit アドレス
 * @param command   8bit コマンド
 */
void ir_send_nec(uint8_t address, uint8_t command);

/**
 * @brief AEHA プロトコルでデータを送信する
 *
 * @param data      送信データ配列
 * @param len_bits  送信ビット数
 */
void ir_send_aeha(const uint8_t *data, size_t len_bits);

/**
 * @brief 生のパルス列 (μs 単位) を送信する
 *
 * @param pattern   mark/space を交互に並べた配列 (最初は mark)
 * @param len       pattern の要素数 (偶数推奨)
 */
void ir_send_raw(const uint16_t *pattern, size_t len);
