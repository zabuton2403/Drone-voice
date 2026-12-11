# Drone Voice — ESP32 連携 音声制御ドローン

日本語の音声でドローンを操作するアプリです。

```
 ┌──────────── PC ────────────┐  Bluetooth LE (Web Bluetooth) ┌──── ESP32 ────┐  PWM1〜4  ┌──────────────┐
 │ ブラウザ (Chrome / Edge)    │ ─────────────────────────────→ │ 状態機械       │ ────────→ │ MOTOR DRIVER │
 │  ・音声認識 (Web Speech API) │      または WiFi / UDP          │ 姿勢制御 (PID) │           │ v1 → M1〜M4  │
 │  ・操作画面 / 緊急停止       │ ⇄ server.py ⇄ ───────────────→ │ フェイルセーフ  │ ←─ I2C ── │ IMU          │
 └────────────────────────────┘   (コマンド解析・ハートビート)     └───────────────┘           └──────────────┘
```

ESP32 との通信は **Bluetooth (初期設定)** と **WiFi** から選べます (ファームウェアの `USE_BLE`)。
Bluetooth ではブラウザが ESP32 に直接つなぎ、`server.py` は日本語の解析だけを行います。

- **PC アプリ** (`pc_app/`): Python 標準ライブラリのみ。追加インストール不要。
- **ESP32-C3 / S3** (`esp32/drone_voice_esp32c3/`): Arduino スケッチ。追加ライブラリ不要。
  ESP32 自身が IMU で機体を水平に保ち、モータードライバ基板 (MOTOR DRIVER v1) でブラシモーターを直接回します。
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
| `esp32/drone_voice_esp32c3/drone_voice_esp32c3.ino` | ESP32 ファームウェア (C3 / S3) |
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

- ESP32-S3 または ESP32-C3 のボード
- モータードライバ基板 **MOTOR DRIVER v1** (1S LiPo / 4ch AO3400A) とブラシモーター 4 個
- IMU: **MPU6050 / MPU6500 / MPU9250 / ICM-20602 などの MPU 系** (I2C アドレス 0x68)
- 1S LiPo バッテリー

高度センサーはないので、ホバリングは「決まったスロットルで浮くだけ」です。
バッテリーが減ると下がっていき、風や個体差で横に流れます。

### 2. 配線

基板の MCU ヘッダと ESP32 をつなぎます。

| MCU ヘッダ | ESP32 | メモ |
|---|---|---|
| PWM1 / PWM2 / PWM3 / PWM4 | GPIO4 / 5 / 6 / 7 | M1 左前 / M2 右前 / M3 右後 / M4 左後 (基板の FRONT が前) |
| SDA / SCL | GPIO8 / 9 | IMU ヘッダとつながっている |
| 3V3 | 3V3 | IMU の電源 |
| GND | GND | |
| VBAT | (机上テスト中はつながない) | ESP32 は USB から給電する |

- IMU は**部品面を上**にして IMU ヘッダに付けます
- プロペラは、上から見て **M1・M3 が時計回り、M2・M4 が反時計回り** (違う場合はスケッチの `MOTOR_CW` を変える)
- ブラシモーターの回転方向は、モーターの線の +/- で決まります

### 3. ESP32 への書き込み

`drone_voice_esp32c3.ino` を Arduino IDE で開き、冒頭の設定を書き換えて書き込みます。

Arduino IDE の設定:
- ボードマネージャで「esp32 by Espressif Systems」をインストール
- **ESP32-S3**: ボード「**ESP32S3 Dev Module**」(Octal / WROOM2 ではない方)、
  Flash Size をボードに合わせる (8MB のボードなら 8MB)、Partition Scheme「Huge APP」
- **ESP32-C3**: ボード「ESP32C3 Dev Module」(Super Mini もこれで OK)
- **USB CDC On Boot**: ボードの「USB」口につなぐなら Enabled、「COM / UART」口なら Disabled
  (合っていないとシリアルモニタに何も表示されません)
- 書き込めない場合は BOOT ボタンを押しながら RST (または USB の挿し直し) をしてから書き込み

| 設定 | 説明 |
|---|---|
| `USE_BLE` | `1`: Bluetooth (初期値。WiFi 不要) / `0`: WiFi (UDP) |
| `BLE_NAME_PREFIX` | Bluetooth の名前の頭 (`DroneVoice`)。名前は 1 台ずつ自動で変わる (下の「何台も使うとき」) |
| `SIMULATION` | `true` にするとモーターを回さず、値をシリアルモニタに表示するだけ (**初期値 false = モーターが回る**) |
| `MOTOR_PINS` / `MOTOR_CW` | PWM のピンとプロペラの回転方向 |
| `IMU_ADDR` / `IMU_SWAP_XY` / `IMU_*_SIGN` | IMU のアドレスと向き |
| `HOVER_THROTTLE` など | ちょうど浮くスロットルを実測して調整 |
| `RATE_P` / `RATE_I` / `RATE_D` / `ANGLE_P` | 姿勢制御の強さ (揺れる・戻りが遅いときに調整) |
| `MAX_POWER_PERCENT` | 移動時の最大出力 (安全のため 70% で制限) |
| `USE_STATION_MODE` / `STA_SSID` / `STA_PASS` | (WiFi のとき) 接続先。`secrets.h.example` を `secrets.h` にコピーして書く |

#### 何台も使うとき (Bluetooth の名前)

全部の ESP32 に**同じプログラム**を書き込んで構いません。名前は 1 台ずつ自動で変わります。

- 書き込んだだけ: `DroneVoice-C214` のように、ESP32 ごとにちがう 4 文字が付く
- シリアルモニタで `ID 5` と送る: `DroneVoice-5` になる (ESP32 の中に保存され、書き込み直しても消えない)。
  `ID 0` で 4 文字の名前に戻る

番号を付けたら、機体にも同じ番号のシールを貼っておくと、つなぐときに迷いません。
起動時のシリアルモニタに `Bluetooth 待機中: 名前=…` と今の名前が出ます。

### 4. 動作確認 (プロペラを外して)

シリアルモニタ (115200、改行コード「LF」) で次を順に確認します。

1. 起動時に `[IMU] OK` と出る (出なければ IMU の配線・3V3・アドレスを確認)
2. `IMU` と打つと傾きが表示される。**右側を下げる → roll が +、FRONT を下げる → pitch が +、
   上から見て時計回り → yaw が +** になるか確認し、逆なら `IMU_*_SIGN` を `-1` に、
   roll と pitch が入れ替わっていたら `IMU_SWAP_XY = true` にする
3. `SIMULATION = false` にして書き込み、`MOTOR 1 20` 〜 `MOTOR 4 20` で
   **1 個ずつ**回して、番号の位置と回転方向が合っているか確認する (2 秒で止まる。最大 30%)
4. 機体を手で持って離陸させ、傾けると**下がった側のモーターが強くなる**か確認する
5. ひも等で固定して浮かせ、`HOVER_THROTTLE` と PID を調整してから自由に飛ばす

離陸のたびにアーム中の 1.5 秒で IMU のずれを測り、**置いてある向きを水平とみなします**。
離陸の前は水平な場所に置いて動かさないでください。60 度以上傾くと墜落とみなしてモーターを止めます。

> **音声認識には PC のインターネット接続が必要です。** ブラウザの音声認識はクラウドで処理されるため。
> - Bluetooth のとき: PC だけがインターネットにつながっていれば OK (ESP32 は WiFi 不要)。
> - WiFi のとき: PC と ESP32 をスマホのテザリングなど **インターネットに繋がる同じ WiFi** に接続してください。
>   ESP32 をアクセスポイントにする場合は、PC を有線 LAN 等で別途インターネットに繋いでください。

### 5. 起動

`start_app.bat` をダブルクリックします (Bluetooth / WiFi どちらでも同じ)。

**Bluetooth のとき**
1. PC の Bluetooth をオンにする (ペアリングは不要)
2. 操作画面の「🔵 Bluetooth で ドローンと つなぐ」を押す
3. 出てきた一覧から自分の機体の名前 (`DroneVoice-5` など) を選んで「ペア設定」を押す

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
- 姿勢制御の値 (PID) は初期値のままでは機体に合わないことがあります。最初はひも等で固定して確認してください。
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
(確認用: `IMU` で傾き表示の ON/OFF、`MOTOR <1〜4> <出力%>` でモーターを 1 個ずつ回す。シリアルモニタからも打てる)
方向: `forward` `back` `left` `right` `up` `down` `yaw_left` `yaw_right`
