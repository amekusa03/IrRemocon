# ESP32-C6 IR Remocon (REGZA 対応)

> 📌 **Status: Idea / Planning（構想・設計中）**  
> 🤝 **Contributors Wanted!（実装してくれる方を募集中です）**
>
> アイデアと仕様書のみ公開しています。Pull Request（コードの提案）やFork（自由な実装）を大歓迎します！  
> ※ リポジトリ内の `main/` 以下には初期プロトタイプ／ひな形コードを含めていますが、実機検証や機能実装は未完了の設計段階です。タスクは [Issues](https://github.com/amekusa03/IrRemocon/issues) で管理しています（`help wanted` / `good first issue` をご参照ください）。

ESP32-C6 + 2SC1815 + 赤外線LED + 赤外線受信モジュールで、REGZA テレビの操作および**他のリモコンの赤外線信号を学習・再送信**できる Wi-Fi 学習リモコンプロジェクトです。  
ESP-IDF v5.x を使用します。

詳細は回路仕様書 [spec.md](spec.md) もあわせてご覧ください。

---

## ハードウェア構成

| パーツ | 仕様 |
|--------|------|
| MCU | ESP32-C6 開発ボード |
| トランジスタ | 2SC1815 (NPN) |
| 電流制限抵抗 | 18Ω (3V3 → LED → 抵抗 → コレクタ) |
| ベース抵抗 | 470Ω (GPIO5 → ベース) |
| 赤外線 LED | 940nm, 5mm or 3mm |
| 赤外線受信モジュール | 38kHz / 3.3V 対応品 (TSOP38238 / PL-IRM2161 等) → GPIO0 |
| パスコン | 0.1μF (受信モジュール VCC–GND 間) |

### 回路

```
[送信側]
[ ESP32-C6 3V3 ] ──────── [赤外線LED(+)] → [18Ω] → C(2SC1815)
[ ESP32-C6 GPIO5] ─ [470Ω] → B(2SC1815)
[ ESP32-C6 GND ] ────────────────────── E(2SC1815) → GND

[受信側（学習用）]
[ ESP32-C6 3V3 ] ──┬────────────────── VCC (IR受信モジュール)
                [0.1μF]
[ ESP32-C6 GND ] ──┴────────────────── GND (IR受信モジュール)
[ ESP32-C6 GPIO0] ←─────────────────── OUT (IR受信モジュール)
```

> デフォルトの送信ピンは `GPIO5`（`main/ir_transmit.h` の `IR_TX_GPIO`）、受信ピンは `GPIO0`（`IR_RX_GPIO` 予定）です。  
> 別ピンに変更したい場合は `IR_TX_GPIO` 等を書き換えてください（`GPIO8` / `GPIO9` は ESP32-C6 のブートモード用 strapping pin、`GPIO12` / `GPIO13` は USB-JTAG 用ピンのため避けることを推奨します）。

---

## ビルド & フラッシュ

```bash
# ESP-IDF 環境を有効化 (インストール済みの場合)
. $HOME/esp/esp-idf/export.sh

# ターゲット設定 (初回のみ)
idf.py set-target esp32c6

# WiFi SSID / パスワードを設定
idf.py menuconfig
# → "IR Remocon Configuration" → SSID / Password を入力

# ビルド & 書き込み
idf.py build flash monitor
```

---

## HTTP API

ESP32-C6 が WiFi に接続すると、シリアルモニタに IP アドレスが表示されます。

### Web UI

ブラウザで `http://<ESP32_IP>/` を開くとリモコン UI が表示されます。

### REST API

| メソッド | パス | 状態 | 説明 |
|----------|------|------|------|
| `GET` | `/` | 実装済み(雛形) | Web UI |
| `POST` | `/send?cmd=<name>` | 実装済み(雛形) | コマンド送信（REGZA NEC / 将来的に学習済みコマンドにも対応予定） |
| `POST` | `/send_raw` | 実装済み(雛形) | JSON で生パルス送信 |
| `GET` | `/commands` | 実装済み(雛形) | 利用可能コマンド一覧 |
| `POST` | `/learn?name=<name>` | 構想・未実装 | 受信待機してリモコン信号を学習し NVS へ保存（RAW/デコード結果を返却） |
| `GET` | `/learned` | 構想・未実装 | 学習済みコマンド一覧を取得 |
| `DELETE` | `/learned?name=<name>` | 構想・未実装 | 学習済みコマンドを削除 |

#### コマンド送信例

```bash
curl -X POST "http://192.168.1.100/send?cmd=power"
curl -X POST "http://192.168.1.100/send?cmd=vol_up"
curl -X POST "http://192.168.1.100/send?cmd=ch3"
```

#### RAW 送信例 (μs 単位の mark/space 交互配列)

```bash
curl -X POST "http://192.168.1.100/send_raw" \
  -H "Content-Type: application/json" \
  -d '{"pattern":[9000,4500,562,562,562,1687,...]}'
```

---

## 利用可能コマンド一覧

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

### GPIO 変更

`main/ir_transmit.h` の `IR_TX_GPIO` を変更してください。

```c
#define IR_TX_GPIO   4   // GPIO4 に変更する場合
```

### コマンドコード調整

REGZA のコードは機種によって異なります。  
実機でコードが合わない場合は `main/regza_codes.h` の `REGZA_CMD_*` を修正してください。  
学習リモコンや rtl_433 / flipper zero などで実際のパルスを取得し、`/send_raw` API で確認できます。

---

## ファイル構成

```
IrRemocon/
├── CMakeLists.txt          # プロジェクト CMake
├── LICENSE                 # MIT ライセンス
├── sdkconfig.defaults      # デフォルト設定
├── spec.md                 # 回路仕様書
├── README.md               # このファイル
└── main/
    ├── CMakeLists.txt      # コンポーネント CMake
    ├── Kconfig.projbuild   # menuconfig 定義
    ├── main.c              # エントリポイント / WiFi 初期化
    ├── ir_transmit.h/.c    # RMT ドライバ (NEC / AEHA / RAW)
    ├── ir_receive.h/.c     # (予定) RMT RX 学習キャプチャ / デコード
    ├── ir_storage.h/.c     # (予定) 学習済み信号の NVS 永続化
    ├── regza_codes.h/.c    # REGZA コマンドコード定義
    └── http_server.h/.c    # HTTP サーバー / Web UI
```

---

## コントリビュート (Contributing)

Pull Request、Issue での提案、Fork による自由な実装を歓迎します。  
まずは [Issues](https://github.com/amekusa03/IrRemocon/issues) の `good first issue` や `help wanted` ラベルが付いたタスクをご覧ください。

---

## ライセンス (License)

[MIT License](LICENSE)
