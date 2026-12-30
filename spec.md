# ESP32-S3 Matter IR Bridge システム仕様書

本ドキュメントは **ESP32-S3 Super Mini (4MB Flash)** を用いた Google Home 対応・学習赤外線リモコンブリッジ（`IrRemocon`）の**目的・機能・ハードウェア仕様・ソフトウェア仕様**をまとめた全体仕様書です。

---

## 1. このアプリの目的

既存の赤外線リモコン対応家電（照明・プラグ等）はスマートホーム非対応のまま残りがちですが、市販のスマートリモコンを部屋ごとに買い揃えるとコストやクラウド依存が課題になります。

本プロジェクトは、**安価な汎用部品（ESP32-S3 + トランジスタ 2SC1815 + 赤外線 LED + 受信モジュール）** を組み合わせて、以下を実現することを目的としています。

1. **ローカル完結の Google Home (Matter) 連携**: 外部クラウドや独自アカウント不要で、Google Home アプリや音声操作から直接家電を ON/OFF できること。
2. **ブラウザだけで完結する赤外線学習**: ソースコードの書き換えなしに、スマホや PC のブラウザ（`http://ir-remocon.local/`）からリモコン信号を学習・追加・削除できること。
3. **物理リモコンとの状態同期**: 壁スイッチや手元の物理リモコンで操作した際も、Google Home 上の ON/OFF 表示がズレないこと。

---

## 2. 出来ること（主な機能）

1. **Google Home / Matter Bridge（動的 Bridged Endpoints）**
   - 本体を Matter Bridge（Aggregator）として Google Home に登録し、Web UI から追加した家電を **Bridged Device**（照明 `On/Off Light` / 家電プラグ `On/Off Plug-in Unit`）として動的に公開します。
2. **Web UI / REST API（`http://ir-remocon.local/`）**
   - デバイスの追加・削除、10秒間の赤外線学習キャプチャ、学習済みコマンド一覧の確認・テスト送信・個別削除が行えます。
3. **赤外線フォーマット自動判別（NEC / AEHA / RAW）**
   - 受信した赤外線波形を解析し、**NEC** または **AEHA（家電協フォーマット 16〜128bit）** に該当する場合は規格化データとして省容量・高精度で再生成送信し、それ以外は **RAW パルス列** として保存・再生します。
4. **物理リモコン受信によるステータス自動反転・同期**
   - 待機中は常に赤外線を受信し、登録済みデバイスのコマンド（`on` / `off` / `toggle` / `power`）と一致すると Matter 側の `OnOff` 属性を更新・レポート通知します。
   - 自機送信中および送信後 `200ms` の受信を無視する**自己エコー防止**と、`600ms` の長押しリピート抑止を備えています。
5. **複数台運用（親機学習 ＋ 子機共有）**
   - 学習済みデータを JSON（`GET /learned` → `POST /learned/import`）で別端末へ複製できます。
   - `menuconfig` で `CONFIG_IR_RX_ENABLE=n` にすることで、受信回路を省略した**送信専用子機**としてもビルド可能です。
6. **本体 `BOOT` ボタン操作**
   - **短押し**: 先頭に登録されたデバイスを ON/OFF トグル送信＆状態同期。
   - **5秒長押し**: Matter の Factory Reset（ペアリング情報および NVS 初期化）。

---

## 3. システム全体構成

```mermaid
flowchart LR
    GH["Google Home / Matter Hub"] <-->|"Matter over Wi-Fi\n(Bridge + Bridged Endpoints)"| ESP["ESP32-S3 Super Mini\n(ESP-Matter + HTTP Web UI)"]
    Web["スマホ / PC ブラウザ"] <-->|"HTTP / mDNS\nhttp://ir-remocon.local/"| ESP
    ESP -->|"GPIO5 (RMT TX 38kHz)\n+ 2SC1815 x2"| LED["赤外線 LED\n(OSI5LA7WA1B)"]
    LED -->|"IR 送信"| APP["照明 / 家電"]
    REM["物理リモコン"] -->|"IR 受信 (学習 & 常時待受)"| RX["赤外線受信\n(PL-IRM1838B)"]
    RX -->|"GPIO1 (RMT RX)\n一致時に ON/OFF 同期"| ESP
```

---

## 4. ハードウェア仕様

### 4.1 採用マイコン・ピン配置

- **MCU**: **ESP32-S3 Super Mini**（内蔵 Flash 4MB / PSRAM 2MB、USB-Serial/JTAG 内蔵）
- **GPIO 割り当て**:

| 機能 | GPIO | 備考 |
|------|------|------|
| 赤外線送信 (IR TX) | `GPIO5` | `CONFIG_IR_TX_GPIO` で変更可。RMT TX で 38kHz 変調出力 |
| 赤外線受信 (IR RX) | `GPIO1` | `CONFIG_IR_RX_GPIO` で変更可。RMT RX 入力（アクティブ LOW） |
| 本体ボタン (`BOOT`) | `GPIO0` | 内蔵プルアップ。短押し＝トグル、5秒長押し＝Factory Reset |

> ※ ESP32-S3 では `GPIO0`, `GPIO3`, `GPIO45`, `GPIO46` が起動時ブート設定用の strapping pin、`GPIO19/20` が USB、`GPIO26〜37` 付近が Flash/PSRAM と競合するため、通常 GPIO の `GPIO5` と `GPIO1` を採用しています。

### 4.2 赤外線送信回路（3.3V / 2SC1815 駆動）

GPIO の電流定格（推奨 20mA 以下）を守りつつ実用距離を飛ばすため、NPN トランジスタ `2SC1815` でスイッチングします（`2SC1815` ピン配置は平面を手前にして左から **E / C / B**）。

```text
  [ ESP32 3V3 ] ──────────────────────┐
                                      │
                                  [赤外線LED] (アノード: 長い足)
                                      ↓ (カソード: 短い足)
                                      │
                               [18Ω〜22Ω 抵抗]
                                      │
                                  C (コレクタ)
 [ ESP32 GPIO5 ] ── [470Ω 抵抗] ─── B (ベース)   < 2SC1815 >
                                  E (エミッタ)
                                      │
    [ ESP32 GND ] ────────────────────┴──────────────────────
```

- **3.3V 電源の理由**: 電流制限抵抗 `18Ω〜22Ω` と組み合わせることでコレクタ電流を約 `70mA〜95mA` に収め、`2SC1815` の定格（最大 `150mA`）内で十分な赤外線出力を得ます。
- **複数 LED / 50cm 延長構成**:
  - 近距離と延長（例: 50cm 先）の LED を同時点灯させる場合は、`GPIO5` から **`470Ω + 2SC1815 + 18Ω〜22Ω + LED` の組を 2セット並列** 接続します（ベース電流合計約 10mA で GPIO 定格内、50cm 先には LED 用の 2 本線のみツイストして延長）。
  - さらに大電流（5V / 約 190mA）が必要な場合は、`2SC1815` を `SS8050`（1.5A）または `2N7000` に置き換えます。

### 4.3 赤外線受信回路

```text
  [ ESP32 3V3 ] ──┬─────────────────────── VCC (PL-IRM1838B)
                  │
               [0.1μF] (パスコン: モジュール直近)
                  │
  [ ESP32 GND ] ──┴─────────────────────── GND (PL-IRM1838B)

  [ ESP32 GPIO1 ] ←─────────────────────── OUT (38kHz 復調出力 / アクティブLOW)
```

- **パーツリスト（標準構成）**:
  - ESP32-S3 Super Mini (4MB Flash) ×1
  - トランジスタ `2SC1815` (NPN) ×2（1LED 時は ×1）
  - 電流制限抵抗 `18Ω` または `22Ω` (1/4W以上) ×2
  - ベース抵抗 `470Ω` (1/4W) ×2
  - 赤外線 LED `OSI5LA7WA1B` (940nm 広角フラット) ×2
  - 赤外線受信モジュール `PL-IRM1838B` (3.3V / 38kHz 対応) ×1（送信専用子機では省略）
  - 積層セラミックコンデンサ `0.1μF` (パスコン) ×1（Wi-Fi 送信リップルによる誤受信防止）
- **ユニバーサル基板実装図（秋月電子 Cタイプ基板 `109694` / 72×47mm）**:
  - **旧レイアウト（3.3V・LED 2個構成）**: [docs/layout_109694_s3_supermini.html](docs/layout_109694_s3_supermini.html)
  - **新レイアウト（USB 5V・LED 4個 2直列×2並列構成）**: [docs/layout_109694_s3_supermini_5v_4led.html](docs/layout_109694_s3_supermini_5v_4led.html)
    - `USB 5V (VBUS)` に電解 `100〜470μF`＋セラミック `0.1μF` を並列配置、`10Ω`（または `12Ω`）＋`LED×2直列`＋`2SC1815`＋`300Ω`（または `220Ω`）を 2系統並列駆動・**全穴1リード配置**（受信 `PL-IRM1838B` は引き続き `3V3`＋`0.1μF`）

---

## 5. ソフトウェア仕様

### 5.1 開発環境・ビルド基盤

- **フレームワーク**: ESP-IDF v5.4.x + ESP-Matter SDK（`hollow` デバイス HAL）
- **4MB Flash 最適化（[partitions.csv](partitions.csv) / [sdkconfig.defaults](sdkconfig.defaults)）**:
  - OTA を無効化したシングル `factory` アプリ構成（`0x3B0000` ≒ 3.68MB、実装済みバイナリ約 `1.47MB` で空き約 `62%`）。
  - `CONFIG_ENABLE_OTA_REQUESTOR=n`, `CONFIG_ENABLE_CHIP_SHELL=n`, 未使用 Matter クラスター除外により Flash / RAM を節約。
  - BLE は初回コミッショニング時のみ使用し、ペアリング後はメモリ解放（`CONFIG_USE_BLE_ONLY_FOR_COMMISSIONING=y`）。
  - `CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192`（Matter 初期化・Endpoint 有効化時のスタック余裕確保）。

| パーティション | Type / SubType | Offset | Size | 用途 |
|---|---|---|---|---|
| `esp_secure_cert` | `0x3F` | `0xD000` | `8KB` | Matter セキュア領域 |
| `nvs` | `data / nvs` | `0x10000` | `64KB` | Wi-Fi・Matter Fabric・`ir_store` 保存 |
| `nvs_keys` | `data / nvs_keys` | `0x20000` | `4KB` | NVS 暗号化キー領域 |
| `phy_init` | `data / phy` | `0x21000` | `4KB` | RF 校正データ |
| `factory` | `app / factory` | `0x30000` | `3.68MB` | アプリ本体（OTA なし） |
| `fctry` | `data / nvs` | `0x3E0000` | `24KB` | Matter 工場出荷情報領域 |

### 5.2 モジュール構成（`main/`）

| ファイル | 役割 |
|---|---|
| [main/main.c](main/main.c) | エントリポイント。NVS / `ir_storage` / IR TX・RX / `matter_bridge` 初期化、パッシブ RX 監視 & `BOOT` ボタン処理タスク |
| [main/matter_bridge.h](main/matter_bridge.h) / [.cpp](main/matter_bridge.cpp) | ESP-Matter Aggregator 構築、Bridged Endpoint の生成・復元・有効化・削除、Matter → IR 送信、パッシブ RX → `attribute::report()` 同期、mDNS エイリアス起動 |
| [main/ir_storage.h](main/ir_storage.h) / [.c](main/ir_storage.c) | デバイス定義および学習済み IR コマンド（NEC / AEHA / RAW）の NVS 永続化・送信ディスパッチ・RX 照合・JSON 入出力 |
| [main/ir_transmit.h](main/ir_transmit.h) / [.c](main/ir_transmit.c) | RMT TX ドライバ（38kHz キャリア変調）。NEC・AEHA・RAW 送信および送信前後エコーガード制御 |
| [main/ir_receive.h](main/ir_receive.h) / [.c](main/ir_receive.c) | RMT RX ドライバ（`PL-IRM1838B` 復調波形キャプチャ）。学習ハンドオフ、`ir_decode_nec()` / `ir_decode_aeha()` デコード |
| [main/http_server.h](main/http_server.h) / [.c](main/http_server.c) | `esp_http_server`（スタック `8192B`）。Web UI HTML および REST API 実装 |
| [main/Kconfig.projbuild](main/Kconfig.projbuild) | `idf.py menuconfig` 用プロジェクト設定項目定義 |

### 5.3 Matter Bridge データモデル仕様

- **Endpoint 0**: Root Node（必須クラスター・Wi-Fi / Operational Credentials 等）
- **Endpoint 1**: `Aggregator`（`aggregator::create()`）
- **Endpoint 2〜N**: 動的 Bridged Endpoints（`CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT=16`、アプリ上限 `IR_STORAGE_MAX_DEVICES=12`）
  - 対応デバイス種別:
    - `IR_DEV_ON_OFF_LIGHT` → `ESP_MATTER_ON_OFF_LIGHT_DEVICE_TYPE_ID`
    - `IR_DEV_ON_OFF_PLUGIN` → `ESP_MATTER_ON_OFF_PLUG_IN_UNIT_DEVICE_TYPE_ID`
  - **BridgedDeviceBasicInformation 設定**:
    - `NodeLabel` / `ProductName`: 登録名（例: `照明`）
    - `UniqueID`: `"ir-" + dev_id`（コントローラー側での識別保証）
    - `Reachable`: `true`
  - **StartUpOnOff 設定**: `cfg.on_off_lighting.start_up_on_off = nullptr` を設定し、ESP32 再起動時に勝手に OFF 信号を送らないようにしています。
  - **動的公開と復元**: `esp_matter_bridge::create_device()` および `resume_device()` の実行後、ChipStack ロック外で必ず `esp_matter::endpoint::enable()` を呼び出し、Data Model 公開と `PartsList` 変更通知を行います。

### 5.4 ネットワーク・mDNS 共存仕様

- Matter 標準の `CONFIG_USE_MINIMAL_MDNS=y` では `espressif/mdns` が起動せず独自ホスト名を生やせないため、**`CONFIG_USE_MINIMAL_MDNS=n`** として Matter（`ESP32DnssdImpl`）と Web UI の mDNS を単一の `espressif/mdns` デーモンに統合しています。
- Matter が `_matter._tcp`（port `5540`）を MAC ベースホスト名（`<MAC>.local`）で広報する設定を上書きしないよう、`mdns_delegate_hostname_add(CONFIG_IR_MDNS_HOSTNAME, ...)` と `mdns_service_add_for_host(..., "_http", "_tcp", ..., 80)` を使用し、**`ir-remocon.local`** と **`<MAC>.local`** を共存させています。

### 5.5 赤外線送受信・状態同期仕様

- **キャリア周波数**: デフォルト `38000 Hz`（デューティ 33%）
- **連送仕様**: AEHA および RAW 送信は `25ms` のフレーム間隔を空けて **3回連続送信** し、受信側 AGC 引き込みの安定化を図っています（連送完了まで RX ガードを維持）。
- **NEC デコード（`ir_decode_nec`）**: リーダー `9000/4500μs`、32bit（8bit アドレス + 反転検証、8bit コマンド + 反転検証; 拡張 NEC 対応）
- **AEHA デコード（`ir_decode_aeha`）**: リーダー `~3400/1700μs`（`2600〜4500 / 1200〜2400μs`）、16〜128bit（LSB ファースト、`raw` の約 `1/10` 容量で保存）
- **RAW フォールバック**: 上記以外のパルス列は `raw_pattern[192]` としてそのまま保存・±25% トレランス近似比較で照合。
- **パッシブ RX 同期ルール（`matter_bridge_on_ir_received`）**:
  - `ir_storage_match_rx()` は **`s_devices` に現在登録されているデバイスのコマンドのみ** を照合対象とします（削除済み・未登録 ID の孤立データによる誤反応を防止）。
  - 一致したコマンド名に応じて状態決定:
    - `toggle` / `power` → 現在値を反転（`!power_state`）
    - `on` → `true`
    - `off` → `false`
  - 自機 IR 送信中および送信完了後 `CONFIG_IR_ECHO_GUARD_MS`（デフォルト `200ms`）の RX 入力は破棄し、同一デバイス／コマンドの連続受信は `600ms`（`RX_DEBOUNCE_US`）デバウンスします。

### 5.6 NVS 永続化仕様（`ir_storage`）

- NVS 名前空間: `"ir_store"`（キー: `"devices"`, `"cmds"`）
- 上限値:
  - 最大デバイス数: `12`（`IR_STORAGE_MAX_DEVICES`、`dev_id` 最大 15文字、`name` 最大 32バイト）
  - 最大コマンド数: `32`（`IR_STORAGE_MAX_COMMANDS`、`cmd_name` 最大 15文字）
  - RAW 最大エッジ数: `192`（`IR_STORAGE_MAX_RAW_LEN`）
- コマンド解決優先順位（`ir_storage_send_power`）:
  - ON 時は `"on"` → `"toggle"` → `"power"`、OFF 時は `"off"` → `"toggle"` → `"power"` の順に学習済みコマンドを検索して送信します。

### 5.7 HTTP REST API 仕様

| メソッド | パス | リクエスト / パラメータ | レスポンス / 動作 |
|---|---|---|---|
| `GET` | `/` | なし | Web UI（HTML / JS）を返却 |
| `GET` | `/devices` | なし | `{"devices":[{"dev","name","type","endpoint_id","on"},...]}` |
| `POST` | `/devices` | JSON `{"dev","name","type"}` | デバイス保存＆Bridged Endpoint 作成・有効化 |
| `DELETE` | `/devices?dev=<id>` | クエリ `dev` | Bridged Endpoint 削除＆デバイス・紐づくコマンド削除 |
| `POST` | `/learn?dev=<id>&cmd=<name>` | クエリ `dev`, `cmd` | 最大10秒受信待機 → NEC/AEHA/RAW 判別し NVS 保存 |
| `GET` | `/learned` | なし | 登録デバイス一覧＋全学習コマンド JSON（波形含む） |
| `POST` | `/learned/import` | `/learned` 形式の JSON | デバイス（未登録分追加＋Endpoint 生成）＆コマンド一括取込 |
| `DELETE` | `/learned?dev=<id>[&cmd=<name>]` | クエリ `dev`（`cmd` 省略可） | 指定コマンド削除（`cmd` 省略時はそのデバイスの全コマンド削除） |
| `POST` | `/send?[dev=<id>&]cmd=<name>` | クエリ `dev`（省略時は先頭機）, `cmd` | 学習済み IR 送信＆Matter 電源状態同期 |
| `POST` | `/send_raw` | JSON `{"pattern":[...]}` | 指定 μs 配列（最大 512）を直接 RMT TX 送信 |

### 5.8 Kconfig 設定項目（`idf.py menuconfig` → `IR Remocon Configuration`）

| シンボル | デフォルト | 説明 |
|---|---|---|
| `CONFIG_IR_TX_GPIO` | `5` | 赤外線送信 GPIO 番号 |
| `CONFIG_IR_RX_ENABLE` | `y` | IR 受信機能の有効化（送信専用子機は `n`） |
| `CONFIG_IR_RX_GPIO` | `1` | 赤外線受信 GPIO 番号（`IR_RX_ENABLE=y` 時） |
| `CONFIG_IR_CARRIER_HZ` | `38000` | キャリア周波数 `[Hz]`（30000〜56000） |
| `CONFIG_IR_ECHO_GUARD_MS` | `200` | 送信後の自己エコー保護時間 `[ms]` |
| `CONFIG_IR_MDNS_HOSTNAME` | `"ir-remocon"` | Web UI 用 mDNS ホスト名（`.local`） |
