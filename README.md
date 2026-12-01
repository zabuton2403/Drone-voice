# Drone Voice — ESP32 連携 音声制御ドローン

日本語の音声でドローンを操作するアプリです。

```
 ┌──────────── PC ────────────┐  Bluetooth LE (Web Bluetooth) ┌── ESP32 ──┐   UART / MSP   ┌──────────────┐
 │ ブラウザ (Chrome / Edge)    │ ─────────────────────────────→ │           │                │ フライト      │
 │  ・音声認識 (Web Speech API) │      または WiFi / UDP          │ 状態機械   │ ─────────────→ │ コントローラ  │
 │  ・操作画面 / 緊急停止       │ ⇄ server.py ⇄ ───────────────→ │ フェイルセーフ│  RC チャンネル │ Betaflight/iNav│
 └────────────────────────────┘   (コマンド解析・ハートビート)     └───────────┘                └──────────────┘
```

ESP32 との通信は **Bluetooth (初期設定)** と **WiFi** から選べます (ファームウェアの `USE_BLE`)。
Bluetooth ではブラウザが ESP32 に直接つなぎ、`server.py` は日本語の解析だけを行います。

- **PC アプリ** (`pc_app/`): Python 標準ライブラリのみ。追加インストール不要。
- **ESP32-C3** (`esp32/drone_voice_esp32c3/`): Arduino スケッチ。追加ライブラリ不要。
- **エミュレータ** (`tools/esp32_emulator.py`): 実機なしで動作確認できます。

## フォルダ構成

| パス | 内容 |
|---|---|
| `pc_app/server.py` | アプリ本体 (起動するとブラウザで操作画面が開く) |
| `pc_app/command_parser.py` | 日本語 → コマンド変換 |
| `pc_app/drone_link.py` | ESP32 との UDP 通信・ハートビート・自動探索 |
| `pc_app/static/` | 操作画面 (HTML/JS/CSS)。GitHub Pages でそのまま公開できる |
| `pc_app/static/command_parser.js` | 日本語 → コマンド変換 (ブラウザ版。`command_parser.py` と同じ規則) |
| `pc_app/tests/` | コマンド解析のテスト |
| `esp32/drone_voice_esp32c3/drone_voice_esp32c3.ino` | ESP32-C3 ファームウェア |
| `tools/esp32_emulator.py` | ESP32 エミュレータ |
| `tools/make_qr.py` | 公開 URL の QR コード (PNG) を作る |
| `.github/workflows/pages.yml` | 操作画面を GitHub Pages に公開する |

## まず実機なしで試す

**`start_app_emulator.bat` をダブルクリック**するだけで、エミュレータとアプリが両方起動します。

コマンドで起動する場合は、`drone voice` フォルダでターミナルを 2 つ開いて:

```powershell
python3.15 tools\esp32_emulator.py
python3.15 pc_app\server.py --esp-ip 127.0.0.1
```

(`python` が Microsoft Store の案内になる環境では `python3.15` を使ってください)

ブラウザが開くので「🎤 おして はなしてね」を押し、マイクを許可して「離陸」「前に2秒」「着陸」などと話します。
ボタンでも操作できます。テキスト入力欄とログは画面下の「🔧 おとなの ひと むけ」を開くと表示されます。

## 実機での手順

### 1. 必要なもの

- ESP32-C3 ボード (ESP32-C3 Super Mini、ESP32-C3-DevKitM-1 など)
- MSP 対応のフライトコントローラ (Betaflight 4.x / iNav) を積んだドローン
- 高度維持のできる機体を強く推奨 (Betaflight 4.5 以降の ALTHOLD、iNav の ALTHOLD など)。
  高度維持がないとスロットル固定値ではホバリングが安定しません。

### 2. 配線

| ESP32-C3 | フライトコントローラ |
|---|---|
| GPIO5 (TX) | 空いている UART の RX |
| GPIO4 (RX) | 同じ UART の TX |
| GND | GND |
| 5V / VIN | 5V (FC の BEC から給電する場合) |

### 3. フライトコントローラの設定 (Betaflight Configurator の場合)

1. **Ports**: 配線した UART の「Configuration/MSP」を ON (115200bps)
2. **Receiver**: Receiver Mode を「MSP RX input」、チャンネルマップ `AETR1234`
3. **Modes**:
   - ARM → AUX1 (1700〜2100)
   - 高度維持 (ALTHOLD 等) → AUX2 (1700〜2100)
4. **Failsafe**: Stage 2 を「Drop」または「Land」に設定 (ESP32 自体が止まった場合に備える)

### 4. ESP32-C3 への書き込み

`drone_voice_esp32c3.ino` を Arduino IDE で開き、冒頭の設定を書き換えて書き込みます。

Arduino IDE の設定:
- ボードマネージャで「esp32 by Espressif Systems」をインストール
- ボード: **ESP32C3 Dev Module** (Super Mini もこれで OK)
- **USB CDC On Boot: Enabled** (これを有効にしないとシリアルモニタに何も表示されません)
- 書き込めない場合は BOOT ボタンを押しながら USB を挿し直してから書き込み

| 設定 | 説明 |
|---|---|
| `USE_BLE` | `1`: Bluetooth (初期値。WiFi 不要) / `0`: WiFi (UDP) |
| `BLE_NAME` | Bluetooth の名前 (`DroneVoice` で始めること)。複数台なら `DroneVoice-1`, `-2` … と変える |
| `USE_STATION_MODE` | (WiFi のとき) `true`: 既存 WiFi に接続 / `false`: ESP32 がアクセスポイントになる |
| `STA_SSID` / `STA_PASS` | (WiFi のとき) 接続する WiFi (スマホのテザリングなど)。`secrets.h.example` を `secrets.h` にコピーして書く (git には入らない) |
| `SIMULATION` | `true` のうちは FC に送らずシリアルモニタに RC 値を表示 (**初期値 true**) |
| `HOVER_THROTTLE` など | 機体に合わせて調整 |
| `MAX_POWER_PERCENT` | 移動時の最大出力 (安全のため 70% で制限) |
| `REDUCE_TX_POWER` | WiFi 送信出力を下げる。Super Mini で WiFi に繋がらない場合の対策 (初期値 true) |
| `LED_PIN` | 状態表示 LED (Super Mini は GPIO8)。不要なら -1 |

> **音声認識には PC のインターネット接続が必要です。** ブラウザの音声認識はクラウドで処理されるため。
> - Bluetooth のとき: PC だけがインターネットにつながっていれば OK (ESP32 は WiFi 不要)。
> - WiFi のとき: PC と ESP32 をスマホのテザリングなど **インターネットに繋がる同じ WiFi** に接続してください。
>   ESP32 をアクセスポイントにする場合は、PC を有線 LAN 等で別途インターネットに繋いでください。

### 5. 起動

`start_app.bat` をダブルクリックします (Bluetooth / WiFi どちらでも同じ)。

**Bluetooth のとき**
1. PC の Bluetooth をオンにする (ペアリングは不要)
2. 操作画面の「🔵 Bluetooth で ドローンと つなぐ」を押す
3. 出てきた一覧から `DroneVoice-1` などを選んで「ペア設定」を押す

ページを開き直すたびに 2〜3 をやり直します (ブラウザの決まりで、ボタンを押さないとつなげません)。

**WiFi のとき**: ESP32 を自動探索します。自動探索できない場合はコマンドで:

```powershell
python3.15 pc_app\server.py --esp-ip 192.168.x.x
```

画面右上が「✅ つながって いるよ」になれば準備完了です。

## みんなに公開する (GitHub Pages + QR コード)

操作画面だけをインターネットに公開し、スマホや PC のブラウザで開いてもらえます。
公開版は `server.py` なしで動きます (日本語の解析は `pc_app/static/command_parser.js` がブラウザ内で行う)。

- ドローンへは **開いた人の端末から Bluetooth で直接** つなぎます。届くのは近く (約 10m) のドローンだけなので、
  遠くの人が他人のドローンを操作することはできません。WiFi (UDP) は公開版では使えません。
- **Android の Chrome / PC の Chrome・Edge**: 音声もドローン接続も使えます。
- **iPhone / iPad**: ブラウザが Bluetooth に対応していないため「れんしゅう モード」(音声とボタンの練習のみ) になります。

### 公開の手順 (最初の 1 回)

1. GitHub で新しいリポジトリを作る (例: `drone-voice`、**Public**)。README などは追加しない
2. このフォルダで:
   ```powershell
   git remote add origin https://github.com/<ユーザー名>/drone-voice.git
   git push -u origin main
   ```
3. GitHub のリポジトリの **Settings → Pages → Build and deployment → Source** を **GitHub Actions** にする
4. **Actions** タブで「GitHub Pages」が緑になったら、`https://<ユーザー名>.github.io/drone-voice/` で開ける

以後は `pc_app/static/` を変更して `git push` するたびに自動で更新されます。

### QR コード

```powershell
python3.15 tools\make_qr.py https://<ユーザー名>.github.io/drone-voice/
```

できた `share_qr.png` を印刷・スライドに貼るなどして共有します (`tools/make_qr.py` も標準ライブラリのみ)。

## 音声コマンド

| 言い方の例 | 動作 |
|---|---|
| 離陸 / テイクオフ / 飛んで | アーム → 離陸 → ホバリング |
| 着陸 / 降りて | 下降 → モーター停止 |
| 止まれ / ストップ / ホバリング | 移動をやめてその場でホバリング |
| **緊急停止** / 非常停止 | **即座にモーター停止 (機体は落下します)** |
| 前 / 後ろ (下がって) / 右 / 左 | 水平移動 |
| 上昇 / 下降 | 高度変更 |
| 右に回転 / 左を向いて / 時計回り | 向きを変える |

修飾語:
- 時間: 「2秒」「三秒」「1秒半」「少し」(0.5秒)「たくさん」(2秒)。既定 1 秒、最大 5 秒
- 強さ: 「ゆっくり」(20%)「速く」(60%)。既定 35%

例: 「ゆっくり前に3秒進んで」「右に少し回転」「高度を上げて」

「緊急」「ストップ」「止まれ」などは認識の確定を待たずに即送信します。

キーボード: **Space / Esc = 緊急停止**

## 安全機能

- **ハートビート監視**: PC から 0.2 秒ごとに送信。1.5 秒途絶えると ESP32 が自動着陸
- **ブラウザ監視**: 操作画面のタブを閉じる・PC がスリープすると 3 秒でハートビート停止 → 自動着陸
  (Bluetooth のときはブラウザが直接ハートビートを送るので、タブを閉じる・Bluetooth が切れると 1.5 秒で自動着陸)
- 操作画面のタブは**前面に出したまま**使ってください。裏に回すとブラウザがタイマーを間引くため、
  ハートビートが遅れて自動着陸することがあります。
- **移動は時間制限付き**: 移動コマンドは指定時間 (最大 5 秒) で自動的にホバリングに戻る
- **出力制限**: ESP32 側で最大出力を制限
- **ローカル限定**: `server.py` の操作画面は `localhost` のみで待ち受け (他の PC からは操作不可)
- **公開版は Bluetooth のみ**: GitHub Pages の公開版は各自の端末から近くのドローンへ直接つなぐだけで、遠隔操作の経路はない

## ⚠ 注意

- 最初は**必ずプロペラを外して**、`SIMULATION = true` → `false` の順で動作確認してください。
- 着陸は時間ベースです (`LAND_DESCEND_MS`)。高度センサーで接地を検知しているわけではないので、
  飛行高度に合わせて調整してください。
- 音声認識の誤認識はゼロにはできません。屋外・人の近くでは飛ばさず、ネット付きの屋内や
  安全な場所で、いつでも緊急停止できる状態で使ってください。
- 日本国内で 100g 以上の機体は航空法の登録・規制対象です。屋外飛行時は法令を確認してください。

## テスト

```powershell
cd pc_app
python -m unittest discover -s tests -v
```

## 通信プロトコル

WiFi は UDP ポート 4210。Bluetooth は Nordic UART Service と同じ UUID
(サービス `6e400001-…`、RX 書き込み `6e400002-…`、TX 通知 `6e400003-…`) で、中身の文字列は同じです。
(Bluetooth では `DISCOVER` / `HELLO` は使いません)

| 方向 | 形式 | 例 |
|---|---|---|
| PC → ESP32 | `<seq> <CMD> [args]` | `5 MOVE forward 2000 35` |
| PC → ESP32 | `0 HB` (ハートビート) | |
| PC → ESP32 | `DISCOVER` (ブロードキャスト探索) | |
| ESP32 → PC | `ACK <seq> <CMD>` / `NAK <seq> <CMD> <理由>` | `NAK 5 MOVE not_hovering` |
| ESP32 → PC | `STATE <状態> thr=.. roll=.. pitch=.. yaw=.. arm=..` | 0.25 秒ごと |
| ESP32 → PC | `HELLO <名前>` (探索への応答) | |

コマンド: `TAKEOFF` `LAND` `HOVER` `ESTOP` `MOVE <方向> <ミリ秒> <出力%>`
方向: `forward` `back` `left` `right` `up` `down` `yaw_left` `yaw_right`
