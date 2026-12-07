#pragma once
#include <stdint.h>
#include <stdbool.h>

/**
 * @brief REGZA (東芝) テレビ 赤外線コード定義
 *
 * プロトコル: NEC 互換
 *   アドレス: 0x02 (REGZA 共通)
 *
 * ※ 機種によって異なる場合がある。
 *    実機で学習した値を regza_codes.c に追記してください。
 */

/* REGZA NEC アドレス */
#define REGZA_ADDR   0x02

/* ── コマンドコード ─────────────────────────────────────── */
#define REGZA_CMD_POWER        0x12   /* 電源ON/OFF */
#define REGZA_CMD_VOL_UP       0x1A   /* 音量+ */
#define REGZA_CMD_VOL_DOWN     0x1E   /* 音量- */
#define REGZA_CMD_MUTE         0x1D   /* ミュート */
#define REGZA_CMD_CH_UP        0x1C   /* チャンネル+ */
#define REGZA_CMD_CH_DOWN      0x18   /* チャンネル- */
#define REGZA_CMD_INPUT        0x38   /* 入力切替 */
#define REGZA_CMD_HOME         0x54   /* ホーム画面 */
#define REGZA_CMD_MENU         0x54   /* メニュー (HOME と同コードの場合あり) */
#define REGZA_CMD_UP           0x5C   /* カーソル↑ */
#define REGZA_CMD_DOWN         0x58   /* カーソル↓ */
#define REGZA_CMD_LEFT         0x5E   /* カーソル← */
#define REGZA_CMD_RIGHT        0x5A   /* カーソル→ */
#define REGZA_CMD_ENTER        0x56   /* 決定 */
#define REGZA_CMD_BACK         0x53   /* 戻る */
#define REGZA_CMD_CH1          0x01   /* チャンネル 1 */
#define REGZA_CMD_CH2          0x02   /* チャンネル 2 */
#define REGZA_CMD_CH3          0x03   /* チャンネル 3 */
#define REGZA_CMD_CH4          0x04   /* チャンネル 4 */
#define REGZA_CMD_CH5          0x05   /* チャンネル 5 */
#define REGZA_CMD_CH6          0x06   /* チャンネル 6 */
#define REGZA_CMD_CH7          0x07   /* チャンネル 7 */
#define REGZA_CMD_CH8          0x08   /* チャンネル 8 */
#define REGZA_CMD_CH9          0x09   /* チャンネル 9 */
#define REGZA_CMD_CH0          0x00   /* チャンネル 0 */
#define REGZA_CMD_SLEEP        0x59   /* スリープタイマー */
#define REGZA_CMD_ZOOM         0x34   /* ズーム/画面サイズ */
#define REGZA_CMD_INFO         0x3F   /* 番組情報 */
#define REGZA_CMD_EPG          0x49   /* 番組表 */

/**
 * @brief コマンド名文字列からコマンドコードを取得する
 *
 * @param name  コマンド名 (例: "power", "vol_up", ...)
 * @param cmd   出力: コマンドコード
 * @return      見つかれば true、不明なら false
 */
bool regza_find_command(const char *name, uint8_t *cmd);
