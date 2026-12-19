# ESP32-S3 Matter IR Bridge (Google Home 対応 / 学習リモコン)

> 📌 **Status: Working Prototype（実機動作確認済み・機能拡張中）**  
> 🤝 **Contributors Wanted!**
>
> ESP32-S3 上での **ESP-Matter Bridge (Google Home 連携 / 複数 Bridged Endpoints)**、**NEC / AEHA / RAW 赤外線学習・送信**、**物理リモコン受信によるステータス同期**、**学習用 HTTP Web UI (`http://ir-remocon.local/`)** の基本動作を実機確認済みです。  
> さらなる機種対応・機能改善の Pull Request や Fork を大歓迎します！残タスクは [Issues](https://github.com/amekusa03/IrRemocon/issues)（`help wanted` / `good first issue`）をご覧ください。

ESP32-S3 + 2SC1815 + 赤外線LED + 赤外線受信モジュールで構成する、**Google Home 対応 ESP-Matter 赤外線学習ブリッジ**プロジェクトです。  
ESP-IDF v5.x + ESP-Matter SDK を使用します。

詳細は回路仕様書 [spec.md](spec.md) もあわせてご覧ください。

---

## コンセプト・主な機能

1. **ESP-Matter Bridge（案A: 動的 Bridged Endpoints）で Google Home 連携**
   - 本体を Matter Bridge（Aggregator）として動作させ、学習・登録した家電を **Bridged Device**（`on_off_light` / `on_off_plug_in_unit`）として Google Home に公開します。
   - 「OK Google、照明をつけて」等の音声操作・Google Home アプリからの操作で赤外線を送信します。
2. **Matter + 学習用 HTTP Web UI (`ir-remocon.local`) の共存**
   - 同一 Wi-Fi 上で軽量 HTTP サーバーと mDNS エイリアス（`http://ir-remocon.local/`）を同時稼働させ、ブラウザからリモコン信号の学習（NEC / AEHA 自動デコード + RAW フォールバック）、Bridged デバイスの作成・テスト送信・削除を行えます。
3. **物理リモコン受信による ON/OFF ステータス反転・同期**
   - 通常待機中に赤外線受信モジュールで空間の赤外線を常時待ち受けます。
   - 学習済み・登録済みデバイスの物理リモコンから信号を受信すると、Matter 側の `OnOff` 属性を自動更新し、**Google Home 上の電源表示も同期**します（自機送信中＋送信後 200ms の自己エコーはマスクして誤反転を防止）。
4. **複数台運用（1台学習 ＋ 他デバイスへ Wi-Fi 共有）**
   - 受信モジュールを載せた親機（1台）で学習したデータを、JSON エクスポート／インポート（`/learned`, `/learned/import`）で他の送信専用子機（`CONFIG_IR_RX_ENABLE=n`）へ Wi-Fi 経由で共有できます。

### システム構成イメージ

```mermaid
flowchart LR
    GH["Google Home / 音声操作"] <-->|"Matter over Wi-Fi\n(Bridge + Bridged Endpoints)"| ESP["ESP32-S3\n(ESP-Matter + Web UI)"]
    Web["スマホ / PC ブラウザ"] <-->|"HTTP Web UI\n(学習 / デバイス設定 / 同期)"| ESP
    ESP -->|"GPIO5 (RMT TX) + 2SC1815"| LED["赤外線 LED (OSI5LA7WA1B)"]
    LED -->|"IR 送信"| TV["テレビ / 照明 / 家電"]
    REM["物理リモコン"] -->|"IR 受信 (学習 & 常時待受)"| RX["赤外線受信 (PL-IRM1838B)"]
    RX -->|"GPIO1 (RMT RX)\n一致時に ON/OFF 反転"| ESP
```

---

## ハードウェア構成

| パーツ | 仕様 |
|--------|------|
| MCU | ESP32-S3 開発ボード（例: **ESP32-S3 Super Mini / Flash 4MB**。Matter + Web UI 共存時は OTA 無効の 4MB シングルアプリ構成・CHIP Shell 無効化で最適化。8MB 品なら OTA も可） |
| トランジスタ | 2SC1815 (NPN) |
| 電流制限抵抗 | 18Ω (1/4W以上、3V3 → LED → 抵抗 → コレクタ) |
| ベース抵抗 | 470Ω (1/4W、GPIO5 → ベース) |
| 赤外線 LED | 940nm, 5mm or 3mm（例: 広角フラット型 `OSI5LA7WA1B` 等） |
| 赤外線受信モジュール | 38kHz / 3.3V 対応品（例: `PL-IRM1838B`, `TSOP38238` 等）→ `GPIO1` |
| パスコン | 0.1μF 積層セラミックコンデンサ（受信モジュール VCC–GND 間） |

### 回路

```
[送信側]
[ ESP32 3V3 ] ────────── [赤外線LED(+)] → [18Ω] → C(2SC1815)
[ ESP32 GPIO5] ── [470Ω] → B(2SC1815)
[ ESP32 GND ] ────────────────────────── E(2SC1815) → GND

[受信側（学習 & ステータス同期用）]
[ ESP32 3V3 ] ──┬────────────────────── VCC (PL-IRM1838B)
             [0.1μF]
[ ESP32 GND ] ──┴────────────────────── GND (PL-IRM1838B)
[ ESP32 GPIO1] ←─────────────────────── OUT (PL-IRM1838B)
```

> デフォルトの送信ピンは `GPIO5`（`CONFIG_IR_TX_GPIO`）、受信ピンは `GPIO1`（`CONFIG_IR_RX_GPIO`）です（`idf.py menuconfig` の `IR Remocon Configuration` で変更可能）。  
> ESP32-S3 では `GPIO0` がブートモード用 strapping pin（LOW でダウンロードモード）を兼ねるため、起動干渉を避けて `GPIO5`・`GPIO1` を採用しています（`GPIO3`, `GPIO19/20`, `GPIO45/46` 等も避けています）。  
> 複数台作る場合、2台目以降の子機は受信モジュールとパスコンを省略し、送信専用構成にすることも可能です。

---

## Matter デバイス設計 & ステータス同期仕様

### Bridged Endpoints（案A: Matter Bridge）
- **Node / Root**: Matter Aggregator（Bridge）として Google Home へコミッショニング（BLE + Wi-Fi）
- **Bridged Devices（学習・登録した家電ごとに動的生成）**:
  - **On/Off Plug-in Unit / On/Off Light**: 照明・扇風機・電源トグル系リモコン
  - **Basic Video Player**: テレビ（REGZA 等）の電源・音量・チャンネル・再生制御
  - **Thermostat**（将来拡張）: エアコン等の温度・運転モード制御

### 物理リモコン受信時のステータス反転・同期フロー
1. 通常待機中、RMT RX（`GPIO1`）で 38kHz 復調信号を常時受信します。
2. 受信パルスを学習済みコマンド（NEC / AEHA / RAW 近似マッチ）と照合します。
3. 登録済み Bridged デバイスの電源トグル（または ON / OFF）コマンドに一致した場合：
   - **トグル型コマンド**: 該当 Endpoint の Matter `OnOff` 属性値を反転（`!current`）し、Matter 側へレポート通知
   - **ON/OFF 個別コード**: 一致した種別に応じて `true` / `false` へ更新（またはトグル設定なら反転）
4. **自己エコー防止**: 自機から IR 送信中および送信完了後 100〜200ms の間は RX 受信結果を破棄し、二重反転を防ぎます。

---

## ビルド & フラッシュ・Matter ペアリング

ESP-IDF v5.4 + ESP-Matter SDK 環境が必要です。4MB Flash の ESP32-S3 Super Mini 向けに OTA 無効のシングルアプリ構成（`partitions.csv` + `sdkconfig.defaults`）になっています。

```bash
# ESP-IDF & ESP-Matter 環境を有効化
. $HOME/esp/esp-idf/export.sh
. $HOME/esp/esp-matter/export.sh

# ターゲット設定 (ESP32-S3)
idf.py set-target esp32s3

# 必要に応じて GPIO / mDNS ホスト名 / RX 有効化などを調整
idf.py menuconfig
# → "IR Remocon Configuration"

# ビルド & 書き込み
idf.py build flash monitor
```

### Google Home とのペアリング (Matter over BLE/Wi-Fi)

初回起動時に BLE コミッショニングが開始されます。Google Home アプリの「デバイスを追加」→「Matter 対応デバイス」から開発用 QR コード（例: [Matter Test QR](https://project-chip.github.io/connectedhomeip/qrcode.html?data=MT:Y.K9042C00KA0648G00)）またはシリアルログに表示されるペアリングコードで登録すると、Wi-Fi 接続・コミッショニング完了後に Web UI も同時に利用できます。  
（`BOOT` ボタン長押し 5 秒で Factory Reset、短押しで 1 台目の登録デバイスまたはテスト NEC を送信します）

---

## HTTP API

ESP32-S3 が WiFi に接続すると、シリアルモニタに IP アドレスが表示され、`http://ir-remocon.local/`（または `http://<ESP32_IP>/`）でアクセスできます。

### Web UI

ブラウザで `http://ir-remocon.local/` を開くと、Bridged デバイス管理・リモコン信号学習・学習済みコマンドのテスト送信／削除・JSON エクスポート／インポートを行えます。

### REST API

| メソッド | パス | 状態 | 説明 |
|----------|------|------|------|
| `GET` | `/` | 実装済み | Web UI（Bridged デバイス登録・学習・コマンド一覧・JSON 同期） |
| `POST` | `/send?dev=<id>&cmd=<name>` | 実装済み | 指定デバイスの学習済みコマンドまたはプリセットコマンドを送信（`dev` 省略可） |
| `POST` | `/send_raw` | 実装済み | JSON で生パルス列を送信 |
| `GET` | `/commands` | 実装済み | プリセットコマンド一覧（REGZA 等） |
| `POST` | `/learn?dev=<id>&cmd=<name>` | 実装済み | 受信待機してリモコン信号を学習（NEC/AEHA 自動判定 + RAW）し NVS へ保存 |
| `GET` | `/learned` | 実装済み | 学習済みデバイス・コマンド一覧を JSON で取得（他機同期用エクスポート含む） |
| `POST` | `/learned/import` | 実装済み | 他機で学習した JSON データを一括インポート |
| `DELETE` | `/learned?dev=<id>&cmd=<name>` | 実装済み | 指定デバイスの学習済みコマンドを削除（`cmd` 省略時はそのデバイスの全コマンド削除） |
| `GET` / `POST` / `DELETE` | `/devices` | 実装済み | Matter Bridged Endpoint（`dev`, `name`, `type`）の取得・作成・削除 |

#### コマンド送信例（複数デバイス対応）

```bash
# 照明 1・照明 2（学習済みコマンド）
curl -X POST "http://192.168.1.100/send?dev=light1&cmd=on"
curl -X POST "http://192.168.1.100/send?dev=light2&cmd=toggle"

# REGZA テレビ（プリセット / 学習済みコマンド）
curl -X POST "http://192.168.1.100/send?dev=regza&cmd=power"
curl -X POST "http://192.168.1.100/send?dev=regza&cmd=vol_up"
curl -X POST "http://192.168.1.100/send?dev=regza&cmd=ch3"
```

#### デバイス登録 & 学習例

```bash
# 1. Matter Bridged デバイスとして照明 1 を登録
curl -X POST "http://ir-remocon.local/devices" \
  -H "Content-Type: application/json" \
  -d '{"dev":"light1","name":"リビング照明1","type":"on_off_light"}'

# 2. 物理リモコンを受信させて light1 のトグル電源信号を学習
curl -X POST "http://ir-remocon.local/learn?dev=light1&cmd=toggle"
```

#### RAW 送信例 (μs 単位の mark/space 交互配列)

```bash
curl -X POST "http://192.168.1.100/send_raw" \
  -H "Content-Type: application/json" \
  -d '{"pattern":[9000,4500,562,562,562,1687,...]}'
```

---

## プリセットコマンド一覧（REGZA 向け初期定義）

> ※ `light1` 等の学習済みデバイスでは `on` / `off` / `toggle` など任意のコマンド名を自由に割り当てられます。以下は現行プロトタイプに組み込み済みの REGZA 用プリセット一覧です。

| コマンド名 | 機能 |
|-----------|------|
| `power` | 電源 ON/OFF |
| `vol_up` / `vol_down` | 音量+ / 音量- |
| `mute` | ミュート |
| `ch_up` / `ch_down` | チャンネル+ / - |
| `ch0` ～ `ch9` | チャンネル直接指定 |
| `input` | 入力切替 |
| `home` | ホーム画面 |
| `up` / `down` / `left` / `right` | カーソル |
| `enter` | 決定 |
| `back` | 戻る |
| `epg` | 番組表 |
| `info` | 番組情報 |
| `zoom` | ズーム / 画面サイズ |
| `sleep` | スリープタイマー |

---

## コードのカスタマイズ

### GPIO / ホスト名変更

`idf.py menuconfig` の **`IR Remocon Configuration`**（定義は `main/Kconfig.projbuild`）から変更できます。

- `IR_TX_GPIO`: 赤外線送信 GPIO（デフォルト `5`）
- `IR_RX_ENABLE`: 赤外線受信の有効/無効（送信専用子機は `n`）
- `IR_RX_GPIO`: 赤外線受信 GPIO（デフォルト `1`）
- `IR_MDNS_HOSTNAME`: mDNS ホスト名（デフォルト `"ir-remocon"`）

### コマンドコード調整

REGZA のコードは機種によって異なります。  
実機でコードが合わない場合は `main/regza_codes.h` の `REGZA_CMD_*` を修正してください。  
学習リモコンや rtl_433 / flipper zero などで実際のパルスを取得し、`/send_raw` API で確認できます。

---

## ファイル構成

```
IrRemocon/
├── CMakeLists.txt          # プロジェクト CMake (ESP-Matter 対応)
├── LICENSE                 # MIT ライセンス
├── partitions.csv          # 4MB Flash シングルアプリ用パーティション構成 (OTA 無効)
├── sdkconfig.defaults      # ESP32-S3 / Matter / 省Flash デフォルト設定
├── spec.md                 # 回路仕様書
├── README.md               # このファイル
├── docs/
│   └── layout_109694_s3_supermini.html # 秋月 109694 + ESP32-S3 Super Mini 実装図
└── main/
    ├── CMakeLists.txt      # コンポーネント CMake
    ├── Kconfig.projbuild   # menuconfig 定義 (GPIO / RX有無 / mDNS 等)
    ├── main.c              # エントリポイント / RX受信タスク / BOOTボタン処理
    ├── matter_bridge.h/.cpp # ESP-Matter Bridge / 動的 Bridged Endpoints / mDNS エイリアス
    ├── ir_transmit.h/.c    # RMT TX ドライバ (NEC / AEHA / RAW)
    ├── ir_receive.h/.c     # RMT RX 学習キャプチャ・常時待受・NEC/AEHA デコード
    ├── ir_storage.h/.c     # 学習済み信号 & Bridged 設定の NVS 永続化・JSON 同期
    ├── regza_codes.h/.c    # REGZA コマンドコード定義（プリセット）
    └── http_server.h/.c    # HTTP サーバー / 学習・設定 Web UI
```

---

## コントリビュート (Contributing)

Pull Request、Issue での提案、Fork による自由な実装を歓迎します。  
まずは [Issues](https://github.com/amekusa03/IrRemocon/issues) の `good first issue` や `help wanted` ラベルが付いたタスクをご覧ください。

---

## ライセンス (License)

[MIT License](LICENSE)
