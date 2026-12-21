/*
 * Drone Voice - ESP32-C3 / ESP32-S3 ファームウェア (自作モータードライバ基板用)
 *
 * PC アプリから Bluetooth (BLE) または WiFi (UDP) でコマンドを受け取り、
 * ESP32 自身が IMU で機体を水平に保ちながら、4 つのブラシモーターを PWM で直接回す。
 *
 *   PC のブラウザ --(Bluetooth LE)--> ESP32 --(PWM1〜4)--> MOTOR DRIVER --> M1〜M4
 *                                       ^--(I2C)-- IMU (MPU6050 / MPU6500 など)
 *
 * 通信方式は下の USE_BLE で切り替える。どちらもコマンドの文字列は同じ。
 * BLE は Nordic UART Service と同じ UUID を使う
 *   (RX = 書き込み: PC → ESP32、TX = 通知: ESP32 → PC)。
 *
 * 基板の版は下の BOARD_VERSION で切り替える。
 *
 * MOTOR DRIVER v2 (BOARD_VERSION 2): ESP32-S3 SuperMini と MPU-6500 が基板に載っているので配線は不要
 *   PWM1〜PWM4 = GPIO11 / 4 / 1 / 13 (M1 左前 / M2 右前 / M3 右後 / M4 左後)
 *   SDA / SCL  = GPIO8 / 9、MPU-6500 のアドレスは 0x69 (AD0 が 3V3)
 *
 * 配線 (MOTOR DRIVER v1 の MCU ヘッダ、BOARD_VERSION 1):
 *   PWM1〜PWM4 <- GPIO4 / 5 / 6 / 7   (M1 左前 / M2 右前 / M3 右後 / M4 左後)
 *   SDA / SCL  <- GPIO8 / 9           (IMU ヘッダとつながっている)
 *   3V3        <- ESP32 の 3V3 (IMU の電源)
 *   GND        <- GND
 *   VBAT       : 机上テスト中はつながない (ESP32 は USB 給電)
 *
 * 高度センサはないので、ホバリングは「決まったスロットルで浮くだけ」。
 * バッテリーが減ると下がっていく。ホバリングの強さは POWER コマンドで機体に合わせて調整すること。
 *
 * シリアルモニタ (115200、改行コード「LF」) から打てる確認用コマンド:
 *   IMU          傾きの表示 ON/OFF (IMU の向きの確認)
 *   MOTOR 1 20   モーター 1 を 20% で 2 秒回す (停止中のみ。プロペラは外す。MOTOR 0 20 で 4 つ同時)
 *   ID 5         Bluetooth の名前を DroneVoice-5 にする (保存され、再起動する。ID 0 で元に戻す)
 *   FLIP AUTO    IMU が裏返し (部品面が下) かどうかを、起動したときの向きで自動で決める (はじめはこれ)
 *   FLIP 1       IMU を裏返し (基板の X が右、Y が後ろ) に固定する (FLIP 0 = 表向きに固定。どれも保存される)
 *   FLIP 2       IMU を裏返し (基板の X が前、Y が右) に固定する (FLIP 1 で roll と pitch が合わないとき)
 *   RAW          IMU の設定と生の値を表示する (値がおかしいときの調査用。RAW 6B 00 でレジスタに書いてから表示)
 *   PINS 7 6 5 4 M1〜M4 に使うピンの並びを変える (PWM の線を違う順につないだ機体用。PINS 0 で元に戻す)
 *   POWER 70     ホバリングの強さを 70% にする (30〜95。保存される。上昇は +15%、下降は -12%)
 *   ESTOP        すぐ全モーター停止
 *
 * 必ずプロペラを外して動作確認してから飛行させること。
 * Arduino-ESP32 コア 2.x / 3.x で動作 (追加ライブラリ不要)。
 */

// ===================== 通信方式 =====================
// 1 = Bluetooth (BLE): PC のブラウザ (Chrome / Edge) と直接つながる。WiFi もテザリングも不要
// 0 = WiFi (UDP): 下の WiFi 設定で同じネットワークにつなぐ
#define USE_BLE 1

#include <Wire.h>
#include <Preferences.h>

#if USE_BLE
// Arduino-ESP32 コア 4.x で BLE ライブラリの書き方が変わったので、両方に対応する
#define NEW_BLE_API (ESP_ARDUINO_VERSION_MAJOR >= 4)
#if NEW_BLE_API
#include <BLE.h>
#else
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#endif
#else
#include <WiFi.h>
#include <WiFiUdp.h>
#endif

// ===================== 設定 =====================

// Bluetooth の名前。ブラウザの「つなぐ」画面にこの名前が出る。
// 全部の ESP32 に同じプログラムを書き込んでよい。名前は 1 台ずつ自動で変わる:
//   ・番号を決めていないとき: "DroneVoice-C214" (ESP32 ごとにちがう 4 文字)
//   ・シリアルモニタで「ID 5」と送ると: "DroneVoice-5" (ESP32 の中に保存され、書き込み直しても消えない)
// (アプリは「DroneVoice」で始まる名前を探す)
const char* BLE_NAME_PREFIX = "DroneVoice";
char bleName[24];
uint32_t restartAtMs = 0;  // ID を変えたあとの再起動の時刻 (0 = しない)

// WiFi モード: true = 既存の WiFi (スマホのテザリング等) に接続
//              false = ESP32-C3 自身がアクセスポイントになる
// ※ PC の音声認識 (Chrome/Edge) はインターネット接続が必要なため、
//    通常は true にして PC と ESP32-C3 を同じインターネット接続可能な WiFi に繋ぐ。
const bool USE_STATION_MODE = true;
// 接続する WiFi の名前とパスワードは、同じフォルダの secrets.h に書く
// (secrets.h.example をコピーして作る。secrets.h は git に入らない)。
#if __has_include("secrets.h")
#include "secrets.h"
#else
const char* STA_SSID = "YOUR_SSID";
const char* STA_PASS = "YOUR_PASSWORD";
#endif
const char* AP_SSID = "DroneVoice";
const char* AP_PASS = "drone1234";  // 8 文字以上

// ESP32-C3 Super Mini はアンテナの都合で送信出力を下げないと WiFi に繋がらない個体が多い。
// 繋がらない場合は true にする。
const bool REDUCE_TX_POWER = true;

const uint16_t UDP_PORT = 4210;

// true: モーターは回さず、値をシリアルモニタに表示するだけ (机上テスト用)
const bool SIMULATION = false;

// ===================== 基板の版 =====================
// 1 = MOTOR DRIVER v1 (ESP32 と IMU モジュールを線でつなぐ)
// 2 = MOTOR DRIVER v2 (ESP32-S3 SuperMini と MPU-6500 が基板に載っている)
#define BOARD_VERSION 2

// ----- モーター -----
// PWM1〜PWM4 につなぐピン。M1 左前 / M2 右前 / M3 右後 / M4 左後 (基板の FRONT が前)
#if BOARD_VERSION == 2
const int MOTOR_PINS[4] = {11, 4, 1, 13};  // v2 基板: PWM1=GPIO11、PWM2=GPIO4、PWM3=GPIO1、PWM4=GPIO13
#else
const int MOTOR_PINS[4] = {4, 5, 6, 7};
#endif
// 実際に使うピン。PWM の線を違う順番でつないだ機体は、シリアルモニタの PINS 7 6 5 4 のように
// M1〜M4 の順にピンを打つと、機体ごとに保存される (PINS 0 で上の並びに戻す)
int motorPins[4] = {MOTOR_PINS[0], MOTOR_PINS[1], MOTOR_PINS[2], MOTOR_PINS[3]};
const uint32_t PWM_FREQ = 20000;  // 20kHz (耳に聞こえにくい)
const uint8_t PWM_BITS = 10;      // 0〜1023
// 上から見たプロペラの回転方向 (true = 時計回り)。斜め向かいどうしが同じ向きになる
const bool MOTOR_CW[4] = {true, false, true, false};
const int MOTOR_TEST_MAX_PERCENT = 30;
const uint32_t MOTOR_TEST_MS = 2000;

// ----- IMU (MPU6050 / MPU6500 / MPU9250 / ICM-20602 などの MPU 系) -----
const int I2C_SDA_PIN = 8;
const int I2C_SCL_PIN = 9;
// AD0 ピンが LOW なら 0x68、HIGH なら 0x69 (見つからなければ自動でもう片方も試す)
#if BOARD_VERSION == 2
const uint8_t IMU_ADDR = 0x69;  // v2 基板: MPU-6500 の AD0 を 3V3 につないでいる
#else
const uint8_t IMU_ADDR = 0x68;
#endif
// IMU の向き。シリアルモニタで IMU と打ち、次のようにならなければ変える:
//   右側を下げる → roll が +、機首 (FRONT) を下げる → pitch が +、上から見て時計回り → yaw が +
// IMU が裏返し (部品面が下) に付いていても、起動したときに自動で見分ける (機体は表向きに置いて電源を入れる)。
// 裏返しのときは、機体の裏に IMU 基板の X が右 (M1→M2)、Y が後ろ (M2→M3) を向くように付けてある前提 (FLIP 1)
const bool IMU_SWAP_XY = false;  // 部品面が上で、IMU を 90 度回して付けたときは true
const int IMU_ROLL_SIGN = 1;     // 逆なら -1
const int IMU_PITCH_SIGN = 1;    // 逆なら -1
const int IMU_YAW_SIGN = 1;      // 逆なら -1
// 0 = 部品面が上 (X が前、Y が左)、1 = 裏返し (X が右、Y が後ろ)、2 = 裏返し (X が前、Y が右)
int imuFlip = 0;
// true = 起動したときの向きで、裏返しかどうかを自動で決める (FLIP 0/1/2 と打つと固定になる)
bool imuFlipAuto = true;

// ----- 姿勢制御 (機体ごとに要調整) -----
const float MAX_ANGLE_DEG = 30;     // スティック最大のときの傾き
const float MAX_YAW_RATE = 180;     // スティック最大のときの回転 (度/秒)
const float ANGLE_P = 4.0;          // 傾きのずれ → 戻す速さ
const float RATE_P = 0.0015;        // 回転の速さのずれ → モーター出力
const float RATE_I = 0.01;
const float RATE_D = 0.00003;
const float YAW_P = 0.003;
const float YAW_I = 0.01;
const float I_LIMIT = 0.15;         // I の上限 (出力の 15%)
const float I_MIN_THROTTLE = 0.3;   // これ以下のスロットル (接地中) では I をためない
const float CRASH_ANGLE_DEG = 60;   // これ以上傾いたら墜落とみなしてモーター停止
// 離陸前に置いてある向きを「水平」として固定する。IMU が斜めに付いていてもよいが、
// これ以上傾いている (ひっくり返っている・横倒し) なら離陸しない
const float LEVEL_MAX_DEG = 45;
const uint32_t CONTROL_INTERVAL_US = 4000;  // 250Hz

// 状態表示 LED。GPIO8 は SDA に使うので、C3 Super Mini の内蔵 LED は使えない。使わない場合は -1
const int LED_PIN = -1;
const bool LED_ACTIVE_LOW = true;

// RC 値 (マイクロ秒の形式で持つ。1000 = 0%、2000 = 100%)
const uint16_t RC_MIN = 1000;
const uint16_t RC_MID = 1500;
const uint16_t RC_MAX = 2000;
const uint16_t AUX_LOW = 1000;
const uint16_t AUX_HIGH = 2000;

// スロットル (機体ごとに要調整!)
// 高度維持はないので、ホバリングの強さはその機体がちょうど浮くくらいの値を実測して設定する。
// シリアルモニタで POWER 70 のように打つと変わり、機体ごとに保存される (上昇・下降の強さも一緒に決まる)
const uint16_t THROTTLE_IDLE = 1100;     // アーム後のアイドル
const int HOVER_PERCENT_DEFAULT = 50;
const int TAKEOFF_EXTRA = 150;           // 上昇はホバリングより 15% 強く
const int LAND_LESS = 120;               // 下降はホバリングより 12% 弱く
int hoverPercent = HOVER_PERCENT_DEFAULT;
uint16_t hoverThrottle = 1500, takeoffThrottle = 1650, landThrottle = 1380;  // setHoverPercent() で決まる

const uint32_t ARM_DELAY_MS = 1500;       // アームしてからスロットルを上げるまで
const uint32_t TAKEOFF_RAMP_MS = 1000;    // アイドル -> 上昇スロットルまでの時間
const uint32_t TAKEOFF_CLIMB_MS = 1500;   // 上昇スロットルを維持する時間
const uint32_t LAND_DESCEND_MS = 5000;    // 下降時間 (高度に合わせて調整)
const uint32_t LAND_SETTLE_MS = 1000;     // 接地後アイドルで待つ時間

const uint16_t MAX_DEFLECTION = 250;      // 出力 100% のときのスティック量 (±µs)
const int MAX_POWER_PERCENT = 70;         // PC から来る出力の上限
const uint32_t MAX_MOVE_MS = 5000;

const uint32_t LINK_TIMEOUT_MS = 1500;    // ハートビート途絶でフェイルセーフ着陸
const uint32_t STATE_INTERVAL_MS = 250;

// ================================================

enum State { DISARMED, ARMING, TAKING_OFF, HOVERING, MOVING, LANDING };
const char* STATE_NAMES[] = {"DISARMED", "ARMING", "TAKING_OFF", "HOVERING", "MOVING", "LANDING"};

// roll, pitch, throttle, yaw, ARM
enum { CH_ROLL, CH_PITCH, CH_THROTTLE, CH_YAW, CH_AUX1, NUM_CH };

#if USE_BLE
// Nordic UART Service
#define NUS_SERVICE_UUID "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define NUS_RX_UUID      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  // PC → ESP32 (書き込み)
#define NUS_TX_UUID      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  // ESP32 → PC (通知)
const int BLE_LINE_MAX = 128;
#if NEW_BLE_API
BLEServer bleServer;    // コア 4.x はポインタではなく値で持つ (中身は共有される)
BLECharacteristic bleTx;
#else
BLECharacteristic* bleTx = nullptr;
#endif
volatile bool bleConnected = false;
volatile bool bleRestartAdvertising = false;
// BLE のコールバックは別タスクで動くので、受け取った行はキューに入れて loop() で処理する
QueueHandle_t bleRxQueue;
#else
WiFiUDP udp;
IPAddress remoteIp;
uint16_t remotePort = 0;
bool haveRemote = false;
#endif

State state = DISARMED;
uint32_t stateStart = 0;
uint32_t moveDuration = 0;
int16_t moveRoll = 0, movePitch = 0, moveYaw = 0, moveThrottle = 0;
uint32_t lastPacketMs = 0;
uint32_t lastControlUs = 0;
uint32_t lastStateMs = 0;
uint16_t rc[NUM_CH];

// IMU / 姿勢
bool imuOk = false;
uint8_t imuAddr = IMU_ADDR;
uint32_t imuClock = 400000;  // IMU との通信の速さ (setupImu で確実に読める速さを選ぶ)
int imuSda = I2C_SDA_PIN, imuScl = I2C_SCL_PIN;  // IMU が見つかったピン (逆につながっていると入れ替わる)
int imuFailCount = 0;
const int IMU_FROZEN_READS = 20;  // まったく同じ値がこの回数続いたら、IMU が止まったとみなす
bool imuFrozenCheck = true;       // I2CTEST で眠らせて試すときだけ false
int imuSameCount = 0;
float roll = 0, pitch = 0;                  // 度 (右下がり +、機首下げ +)
float rollRate = 0, pitchRate = 0, yawRate = 0;  // 度/秒 (上から見て時計回り +)
float gyroBias[3] = {0, 0, 0};
// 機体の向きの値を「離陸前に置いてあった向き = 水平」の向きに直す回転 (起動時と離陸のたびに測る)
float levelR[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
float calibSum[6];  // 離陸前に測る ジャイロ x,y,z と 加速度 x,y,z の合計
int calibCount = 0;
bool imuPrint = false;

// 制御
float iRoll = 0, iPitch = 0, iYaw = 0;
float prevRollRate = 0, prevPitchRate = 0;
float motorOut[4] = {0, 0, 0, 0};
int motorTestIndex = -1;
float motorTestPower = 0;
uint32_t motorTestUntil = 0;

void setLed(bool on) {
  if (LED_PIN < 0) return;
  digitalWrite(LED_PIN, (on != LED_ACTIVE_LOW) ? HIGH : LOW);
}

void setState(State s) {
  if (s == state) return;
  state = s;
  stateStart = millis();
  Serial.printf("[STATE] %s\n", STATE_NAMES[s]);
}

// ホバリングの強さ (%) から、ホバリング・上昇・下降のスロットルを決める
void setHoverPercent(int pct) {
  hoverPercent = pct;
  hoverThrottle = 1000 + pct * 10;
  takeoffThrottle = min(2000, hoverThrottle + TAKEOFF_EXTRA);
  landThrottle = hoverThrottle - LAND_LESS;
}

bool isFlying() {
  return state == TAKING_OFF || state == HOVERING || state == MOVING;
}

// --- PC への応答 -------------------------------------------------------------

#if USE_BLE
void reply(const char* msg) {
  if (!bleConnected || !bleTx) return;
#if NEW_BLE_API
  bleTx.setValue((const uint8_t*)msg, strlen(msg));
  bleTx.notify();
#else
  bleTx->setValue((uint8_t*)msg, strlen(msg));
  bleTx->notify();
#endif
}
#else
void replyTo(IPAddress ip, uint16_t port, const char* msg) {
  udp.beginPacket(ip, port);
  udp.print(msg);
  udp.endPacket();
}

void reply(const char* msg) {
  if (haveRemote) replyTo(remoteIp, remotePort, msg);
}
#endif

// --- コマンド処理 -----------------------------------------------------------

// 戻り値: NULL = 受理、それ以外 = 拒否理由
const char* handleCommand(const char* cmd, const char* args) {
  if (strcmp(cmd, "HB") == 0) return NULL;

  if (strcmp(cmd, "ESTOP") == 0) {
    motorTestUntil = 0;
    setState(DISARMED);
    Serial.println("[ESTOP] モーター停止");
    return NULL;
  }
  if (strcmp(cmd, "TAKEOFF") == 0) {
    if (state != DISARMED) return "already_flying";
    if (!imuOk) setupImu();  // 配線を直したあとなら、ここで見つかる
    if (!imuOk) {
      // モーターを回さないシミュレーションなら、IMU なしでもアプリの動作確認ができるようにする
      if (!SIMULATION) return "no_imu";
      Serial.println("[IMU] IMU なしで進めます (SIMULATION なのでモーターは回りません)");
    }
    motorTestUntil = 0;
    startCalibration();
    setState(ARMING);
    return NULL;
  }
  if (strcmp(cmd, "LAND") == 0) {
    if (state == DISARMED) return "not_flying";
    if (state == ARMING) { setState(DISARMED); return NULL; }
    setState(LANDING);
    return NULL;
  }
  if (strcmp(cmd, "HOVER") == 0) {
    if (state == MOVING) setState(HOVERING);
    return NULL;
  }
  if (strcmp(cmd, "MOVE") == 0) {
    if (state != HOVERING && state != MOVING) return "not_hovering";
    char dir[16];
    unsigned long duration = 0;
    int power = 0;
    if (sscanf(args, "%15s %lu %d", dir, &duration, &power) != 3) return "bad_args";
    power = constrain(power, 0, MAX_POWER_PERCENT);
    if (duration > MAX_MOVE_MS) duration = MAX_MOVE_MS;
    int16_t d = (int32_t)MAX_DEFLECTION * power / 100;

    moveRoll = movePitch = moveYaw = moveThrottle = 0;
    if      (strcmp(dir, "forward") == 0)   movePitch = d;
    else if (strcmp(dir, "back") == 0)      movePitch = -d;
    else if (strcmp(dir, "right") == 0)     moveRoll = d;
    else if (strcmp(dir, "left") == 0)      moveRoll = -d;
    else if (strcmp(dir, "up") == 0)        moveThrottle = d;
    else if (strcmp(dir, "down") == 0)      moveThrottle = -d;
    else if (strcmp(dir, "yaw_right") == 0) moveYaw = d;
    else if (strcmp(dir, "yaw_left") == 0)  moveYaw = -d;
    else return "bad_direction";

    moveDuration = duration;
    state = HOVERING;  // MOVING 中の新しい移動でもタイマーをリセットする
    setState(MOVING);
    return NULL;
  }
  if (strcmp(cmd, "IMU") == 0) {
    if (!imuOk) setupImu();  // 見つかっていなければ探し直す (見つからない理由も表示される)
    imuPrint = imuOk && !imuPrint;
    return NULL;
  }
  if (strcmp(cmd, "MOTOR") == 0) {
    if (state != DISARMED) return "already_flying";
    int n = 0, power = 0;
    if (sscanf(args, "%d %d", &n, &power) != 2) return "bad_args";
    if (n < 0 || n > 4 || power < 0 || power > MOTOR_TEST_MAX_PERCENT) return "bad_args";
    motorTestIndex = n - 1;  // MOTOR 0 なら -1 = 4 つ全部
    motorTestPower = power / 100.0f;
    motorTestUntil = millis() + MOTOR_TEST_MS;
    if (SIMULATION) Serial.println("[MOTOR] SIMULATION=true なので実際には回りません");
    return NULL;
  }
  if (strcmp(cmd, "I2CTEST") == 0) {  // IMU の読み取りが通信の速さでどう変わるか調べる
    if (state != DISARMED) return "already_flying";
    // IMU が眠っているとき (電気をほとんど使わない) と起きているときで比べる。
    // 眠っているときだけ読めるなら、IMU の電源 (VCC・GND) の接触不良が原因
    const uint32_t clks[2] = {400000, 100000};
    for (int awake = 0; awake < 2; awake++) {
      i2cRestart(imuSda, imuScl, 100000);
      imuWrite(0x6B, awake ? 0x01 : 0x40);
      delay(50);
      for (uint32_t clk : clks) {
        i2cRestart(imuSda, imuScl, clk);
        delay(10);
        int ok = 0;
        float a[3], g[3];
        imuFrozenCheck = false;  // 眠らせると値が止まるので、ここでは止まったか調べない
        for (int i = 0; i < 100; i++) {
          if (imuReadRaw(a, g)) ok++;
          delay(2);
        }
        imuFrozenCheck = true;
        Serial.printf("[I2C] IMU %s・%ukHz: 100 回中 %d 回読めた\n", awake ? "起きている" : "眠っている",
                      (unsigned)(clk / 1000), ok);
      }
    }
    i2cRestart(imuSda, imuScl, imuClock ? imuClock : 400000);
    return NULL;
  }
  if (strcmp(cmd, "RAW") == 0) {  // IMU の設定と生の値を表示する (値がおかしいときの調査用)
    if (state != DISARMED) return "already_flying";
    unsigned reg = 0, val = 0;
    if (args && sscanf(args, "%x %x", &reg, &val) == 2 && reg < 0x80 && val < 0x100) {
      imuWrite(reg, val);  // RAW 6B 00 のように、レジスタに書いてから表示する (調査用)
      delay(100);
      Serial.printf("[RAW] 0x%02X に 0x%02X を書きました\n", reg, val);
    }
    Serial.printf("[RAW] PWR_MGMT_1(6B)=0x%02X PWR_MGMT_2(6C)=0x%02X CONFIG(1A)=0x%02X GYRO(1B)=0x%02X ACCEL(1C)=0x%02X "
                  "INT_STATUS(3A)=0x%02X WHO_AM_I(75)=0x%02X\n",
                  imuReadReg(0x6B), imuReadReg(0x6C), imuReadReg(0x1A), imuReadReg(0x1B), imuReadReg(0x1C),
                  imuReadReg(0x3A), imuReadReg(0x75));
    Serial.printf("[RAW] 1 バイトずつ: 加速度 x=%02X%02X y=%02X%02X z=%02X%02X 温度=%02X%02X\n",
                  imuReadReg(0x3B), imuReadReg(0x3C), imuReadReg(0x3D), imuReadReg(0x3E), imuReadReg(0x3F),
                  imuReadReg(0x40), imuReadReg(0x41), imuReadReg(0x42));
    for (int s = 0; s < 3; s++) {
      Wire.beginTransmission(imuAddr);
      Wire.write(0x3B);
      Wire.endTransmission(false);
      if (Wire.requestFrom((int)imuAddr, 14) != 14) { Serial.println("[RAW] 読めません"); continue; }
      int16_t v[7];
      for (int i = 0; i < 7; i++) { int hi = Wire.read(); int lo = Wire.read(); v[i] = (int16_t)((hi << 8) | lo); }
      Serial.printf("[RAW] 加速度 x=%6d y=%6d z=%6d (±8g なら 4096 で 1g)  温度=%6d  ジャイロ x=%6d y=%6d z=%6d\n",
                    v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
      delay(20);
    }
    return NULL;
  }
  if (strcmp(cmd, "PINS") == 0) {  // M1〜M4 に使うピンの並び (保存して再起動する)
    if (state != DISARMED) return "already_flying";
    int p[4] = {0, 0, 0, 0};
    int n = sscanf(args ? args : "", "%d %d %d %d", &p[0], &p[1], &p[2], &p[3]);
    int code = 0;
    if (n == 1 && p[0] == 0) {
      code = 0;  // 元の並びに戻す
    } else if (n == 4) {
      for (int i = 0; i < 4; i++) {
        bool found = false;
        for (int j = 0; j < 4; j++) found |= (p[i] == MOTOR_PINS[j]);
        for (int j = 0; j < i; j++) if (p[i] == p[j]) return "bad_args";
        if (!found) return "bad_args";  // PWM 用のピン (4〜7) を 1 回ずつ使う
        code = code * 10 + p[i];
      }
    } else {
      return "bad_args";
    }
    Preferences prefs;
    prefs.begin("drone", false);
    prefs.putInt("pins", code);
    prefs.end();
    Serial.println("[MOTOR] ピンの並びを保存しました。再起動します");
    restartAtMs = millis() + 500;
    return NULL;
  }
  if (strcmp(cmd, "POWER") == 0) {  // ホバリングの強さ (%)。すぐ効き、保存される
    if (state != DISARMED) return "already_flying";
    int pct = 0;
    if (sscanf(args ? args : "", "%d", &pct) != 1 || pct < 30 || pct > 95) return "bad_args";
    Preferences prefs;
    prefs.begin("drone", false);
    prefs.putInt("hover", pct);
    prefs.end();
    setHoverPercent(pct);
    Serial.printf("[POWER] ホバリング %d%%、上昇 %d%%、下降 %d%% にしました\n", pct,
                  (takeoffThrottle - 1000) / 10, (landThrottle - 1000) / 10);
    return NULL;
  }
  if (strcmp(cmd, "FLIP") == 0) {  // IMU を裏返しに付けたときの設定 (すぐ効き、保存される)
    if (state != DISARMED) return "already_flying";
    int f = -2;
    if (args && strcasecmp(args, "AUTO") == 0) f = -1;
    else if (sscanf(args ? args : "", "%d", &f) != 1 || f < 0 || f > 2) return "bad_args";
    Preferences prefs;
    prefs.begin("drone", false);
    prefs.putInt("flip", f);
    prefs.end();
    if (f < 0) {
      // 自動に戻すときは、起動しなおして置いた向きから判断させる
      Serial.println("[IMU] FLIP を自動にしました。再起動します (表向きに置いておいてください)");
      restartAtMs = millis() + 500;
      return NULL;
    }
    imuFlip = f;
    imuFlipAuto = false;
    Serial.printf("[IMU] FLIP %d に固定しました。IMU と打って、置いたときに roll と pitch が 0 に近いか確かめてください\n", f);
    return NULL;
  }
  if (strcmp(cmd, "ID") == 0) {
    if (state != DISARMED) return "already_flying";
    int id = -1;
    if (sscanf(args ? args : "", "%d", &id) != 1 || id < 0 || id > 999) return "bad_args";
    Preferences prefs;
    prefs.begin("drone", false);
    prefs.putInt("id", id);
    prefs.end();
    if (id == 0) Serial.println("[ID] 番号を消しました。再起動します");
    else Serial.printf("[ID] 番号を %d にしました (名前: %s-%d)。再起動します\n", id, BLE_NAME_PREFIX, id);
    restartAtMs = millis() + 500;  // OK の返事を送ってから再起動する
    return NULL;
  }
  return "unknown_command";
}

// 1 行のコマンドを処理する。形式: "<seq> <CMD> [args]"  (buf は書き換えられる)
void processLine(char* buf) {
  lastPacketMs = millis();

  char* seq = strtok(buf, " \r\n");
  char* cmd = strtok(NULL, " \r\n");
  char* args = strtok(NULL, "\r\n");
  if (!seq || !cmd) return;
  if (!args) args = (char*)"";

  const char* err = handleCommand(cmd, args);
  if (strcmp(cmd, "HB") == 0) return;

  char out[64];
  if (err) snprintf(out, sizeof(out), "NAK %s %s %s", seq, cmd, err);
  else     snprintf(out, sizeof(out), "ACK %s %s", seq, cmd);
  reply(out);
  Serial.printf("[CMD] %s %s -> %s\n", cmd, args, err ? err : "OK");
}

// シリアルモニタから打ったコマンド (例: "MOTOR 1 20")。先頭の単語は大文字にする
void receiveSerial() {
  static char buf[64];
  static int len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (len < (int)sizeof(buf) - 1) buf[len++] = c;
      continue;
    }
    buf[len] = '\0';
    for (int i = 0; i < len && buf[i] != ' '; i++) buf[i] = toupper(buf[i]);
    if (len > 0) {
      char line[72];
      snprintf(line, sizeof(line), "0 %s", buf);
      processLine(line);
    }
    len = 0;
  }
}

#if USE_BLE
void receivePackets() {
  char buf[BLE_LINE_MAX];
  while (xQueueReceive(bleRxQueue, buf, 0) == pdTRUE) processLine(buf);
}
#else
void receivePackets() {
  while (udp.parsePacket() > 0) {
    char buf[128];
    int len = udp.read(buf, sizeof(buf) - 1);
    if (len <= 0) continue;
    buf[len] = '\0';

    if (strncmp(buf, "DISCOVER", 8) == 0) {
      replyTo(udp.remoteIP(), udp.remotePort(), "HELLO drone_voice_esp32c3");
      continue;
    }

    remoteIp = udp.remoteIP();
    remotePort = udp.remotePort();
    haveRemote = true;
    processLine(buf);
  }
}
#endif

// --- 状態機械 → RC 値 ------------------------------------------------------

void updateRc() {
  uint32_t now = millis();

  // フェイルセーフ: リンクが切れたら着陸 (離陸前ならアーム中止)
  if (state == ARMING && now - lastPacketMs > LINK_TIMEOUT_MS) {
    Serial.println("[FAILSAFE] リンク断 -> アーム中止");
    setState(DISARMED);
  }
  if (isFlying() && now - lastPacketMs > LINK_TIMEOUT_MS) {
    Serial.println("[FAILSAFE] リンク断 -> 着陸");
    setState(LANDING);
  }
  uint32_t t = now - stateStart;

  for (int i = 0; i < NUM_CH; i++) rc[i] = RC_MID;
  rc[CH_THROTTLE] = RC_MIN;
  rc[CH_AUX1] = AUX_LOW;

  switch (state) {
    case DISARMED:
      break;

    case ARMING:
      rc[CH_AUX1] = AUX_HIGH;
      if (t >= ARM_DELAY_MS) {
        // アーム中 (モーター停止) に IMU のずれを測っておき、ここで確定する
        const char* err = finishCalibration();
        if (err) {
          Serial.printf("[ARM] 離陸を中止: %s\n", strcmp(err, "tilted") == 0
                        ? "傾きすぎです。水平な場所に置いてください (IMU が裏返しなら FLIP 1)"
                        : "IMU の値が読めません");
          char out[48];
          snprintf(out, sizeof(out), "NAK 0 TAKEOFF %s", err);  // アプリにも理由を知らせる
          reply(out);
          setState(DISARMED);
        } else {
          setState(TAKING_OFF);
        }
      }
      break;

    case TAKING_OFF:
      rc[CH_AUX1] = AUX_HIGH;
      if (t < TAKEOFF_RAMP_MS) {
        rc[CH_THROTTLE] = THROTTLE_IDLE + (int32_t)(takeoffThrottle - THROTTLE_IDLE) * t / TAKEOFF_RAMP_MS;
      } else {
        rc[CH_THROTTLE] = takeoffThrottle;
        if (t >= TAKEOFF_RAMP_MS + TAKEOFF_CLIMB_MS) setState(HOVERING);
      }
      break;

    case MOVING:
      if (t >= moveDuration) {
        setState(HOVERING);
      } else {
        rc[CH_ROLL] += moveRoll;
        rc[CH_PITCH] += movePitch;
        rc[CH_YAW] += moveYaw;
      }
      // fallthrough
    case HOVERING:
      rc[CH_AUX1] = AUX_HIGH;
      rc[CH_THROTTLE] = hoverThrottle + (state == MOVING ? moveThrottle : 0);
      break;

    case LANDING:
      rc[CH_AUX1] = AUX_HIGH;
      if (t < LAND_DESCEND_MS) {
        rc[CH_THROTTLE] = landThrottle;
      } else if (t < LAND_DESCEND_MS + LAND_SETTLE_MS) {
        rc[CH_THROTTLE] = RC_MIN;
      } else {
        setState(DISARMED);
        rc[CH_AUX1] = AUX_LOW;
        rc[CH_THROTTLE] = RC_MIN;
      }
      break;
  }

  for (int i = 0; i < NUM_CH; i++) rc[i] = constrain(rc[i], RC_MIN, RC_MAX);
}

// --- モーター ---------------------------------------------------------------

// 保存したピンの並び (例: 7654 = M1〜M4 が GPIO7, 6, 5, 4)。0 や変な値なら MOTOR_PINS のまま
void loadMotorPins() {
  Preferences prefs;
  prefs.begin("drone", true);
  int code = prefs.getInt("pins", 0);
  prefs.end();
  int p[4];
  for (int i = 3; i >= 0; i--) { p[i] = code % 10; code /= 10; }
  bool ok = true;
  for (int i = 0; i < 4 && ok; i++) {
    bool found = false;
    for (int j = 0; j < 4; j++) found |= (p[i] == MOTOR_PINS[j]);
    for (int j = 0; j < i; j++) ok &= (p[i] != p[j]);
    ok &= found;
  }
  for (int i = 0; i < 4; i++) motorPins[i] = ok ? p[i] : MOTOR_PINS[i];
}

void setupMotors() {
  loadMotorPins();
  for (int i = 0; i < 4; i++) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttach(motorPins[i], PWM_FREQ, PWM_BITS);
#else
    ledcSetup(i, PWM_FREQ, PWM_BITS);
    ledcAttachPin(motorPins[i], i);
#endif
  }
  writeMotors();
}

// motorOut (0.0〜1.0) をピンに出す。SIMULATION のときは常に 0
void writeMotors() {
  const uint32_t maxDuty = (1u << PWM_BITS) - 1;
  for (int i = 0; i < 4; i++) {
    float m = SIMULATION ? 0.0f : constrain(motorOut[i], 0.0f, 1.0f);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWrite(motorPins[i], (uint32_t)(m * maxDuty));
#else
    ledcWrite(i, (uint32_t)(m * maxDuty));
#endif
  }
}

// --- IMU (MPU 系) -----------------------------------------------------------

void imuWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

// IMU を起こして設定する (起動時と、IMU が止まったときの起こし直しに使う)
void imuConfigure() {
  imuWrite(0x6B, 0x01);  // スリープ解除、ジャイロのクロックを使う
  imuWrite(0x6C, 0x00);  // 加速度・ジャイロの全部の軸を動かす (止まっていると値が 0 になる)
  imuWrite(0x19, 0x00);  // サンプリング分周なし
  imuWrite(0x1A, 0x03);  // ローパスフィルタ 約 44Hz (モーターの振動を減らす。MPU6050 は加速度にもかかる)
  imuWrite(0x1D, 0x03);  // MPU6500 系は加速度のフィルタが別なので、こちらも 約 44Hz にする (MPU6050 では使われない)
  imuWrite(0x1B, 0x08);  // ジャイロ ±500 度/秒
  imuWrite(0x1C, 0x10);  // 加速度 ±8g
}

// 生の値を読み、機体の向き (x 前、y 左、z 上) にそろえて返す。加速度は g、角速度は 度/秒
bool imuReadRaw(float acc[3], float gyro[3]) {
  Wire.beginTransmission(imuAddr);
  Wire.write(0x3B);  // ACCEL_XOUT_H から 14 バイト
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)imuAddr, 14) != 14) return false;
  int16_t v[7];
  for (int i = 0; i < 7; i++) {
    int hi = Wire.read();
    int lo = Wire.read();
    v[i] = (int16_t)((hi << 8) | lo);
  }
  // IMU の電源が一瞬切れると、IMU は眠った状態で起き直し、最後の値を返し続ける (読み取りは成功する)。
  // 本物の値は細かく揺れるので、まったく同じ値が続いたら「止まった」とみなして読み取り失敗にする
  static int16_t lastV[7];
  if (memcmp(v, lastV, sizeof(v)) == 0) {
    if (imuFrozenCheck && ++imuSameCount >= IMU_FROZEN_READS) return false;  // 値が止まっている
  } else {
    imuSameCount = 0;
    memcpy(lastV, v, sizeof(v));
  }
  for (int i = 0; i < 3; i++) {
    acc[i] = v[i] / 4096.0f;       // ±8g
    gyro[i] = v[i + 4] / 65.5f;    // ±500 度/秒  (v[3] は温度)
  }
  float* vs[2] = {acc, gyro};
  for (int j = 0; j < 2; j++) {
    float* a = vs[j];
    float sx = a[0], sy = a[1], sz = a[2];  // IMU 基板に印刷された X / Y / Z の向きの値
    if (imuFlip == 1) {
      // 裏返し・基板の X が右 (M1→M2)、Y が後ろ (M2→M3)、Z が下 (この機体の付け方)
      a[0] = -sy; a[1] = -sx; a[2] = -sz;
    } else if (imuFlip == 2) {
      // 裏返し・基板の X が前、Y が右、Z が下
      a[0] = sx; a[1] = -sy; a[2] = -sz;
    } else if (IMU_SWAP_XY) {
      a[0] = sy; a[1] = sx;
    }
  }
  return true;
}

// 加速度から求めた傾き (度)
void accelAngles(const float acc[3], float* r, float* p) {
  *r = IMU_ROLL_SIGN * atan2f(acc[1], acc[2]) * RAD_TO_DEG;
  *p = IMU_PITCH_SIGN * atan2f(-acc[0], sqrtf(acc[1] * acc[1] + acc[2] * acc[2])) * RAD_TO_DEG;
}

// WHO_AM_I を読む。返事がなければ 0xFF
uint8_t imuWhoErr = 0;  // WHO_AM_I が読めなかったときの理由 (Wire のエラー番号。0 = 書き込みは通ったが読めない)
// IMU のレジスタを 1 つ読む。読めなければ 0xFF
uint8_t imuReadReg(uint8_t reg) {
  Wire.beginTransmission(imuAddr);
  Wire.write(reg);
  Wire.endTransmission(false);
  if (Wire.requestFrom((int)imuAddr, 1) == 1) return Wire.read();
  return 0xFF;
}

uint8_t imuWhoAmI(uint8_t addr) {
  imuWhoErr = 0;
  Wire.beginTransmission(addr);
  Wire.write(0x75);  // WHO_AM_I
  uint8_t err = Wire.endTransmission(false);
  if (err == 0 && Wire.requestFrom((int)addr, 1) == 1) return Wire.read();
  imuWhoErr = err;
  return 0xFF;
}

// I2C のアドレスを全部ためして、返事のあった数を返す
int scanI2cAddresses(bool print) {
  int found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      if (print) {
        uint8_t who = imuWhoAmI(a);
        Serial.printf("[I2C]   0x%02X に機器があります (WHO_AM_I=0x%02X、err=%u)\n", a, who, imuWhoErr);
      }
      found++;
    }
  }
  return found;
}

// 線 1 本の様子を調べる。ESP32 側を弱く LOW に引いても HIGH なら、
// IMU モジュールのプルアップ抵抗 (電源の入った IMU) とつながっている
bool lineHasPullup(int pin) {
  pinMode(pin, INPUT_PULLDOWN);
  delay(5);
  return digitalRead(pin) == HIGH;
}

// I2C につながっている機器を探して表示する (IMU が見つからないときの原因さがし用)
void scanI2c() {
  Serial.printf("[I2C] SDA=GPIO%d / SCL=GPIO%d の機器を探します...\n", I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(100000);  // 線が長くても届くよう、探すときはゆっくり通信する
  int found = scanI2cAddresses(true);
  Wire.setClock(400000);
  if (found > 0) return;
  Serial.println("[I2C]   何も見つかりません。線を 1 本ずつ調べます...");

  Wire.end();
  bool sdaOk = lineHasPullup(I2C_SDA_PIN);
  bool sclOk = lineHasPullup(I2C_SCL_PIN);
  Serial.printf("[I2C]   GPIO%d (SDA): %s\n", I2C_SDA_PIN,
                sdaOk ? "IMU とつながっている" : "IMU とつながっていない (または IMU に電源が来ていない)");
  Serial.printf("[I2C]   GPIO%d (SCL): %s\n", I2C_SCL_PIN,
                sclOk ? "IMU とつながっている" : "IMU とつながっていない (または IMU に電源が来ていない)");

  // SDA と SCL を入れ替えて試す
  Wire.begin(I2C_SCL_PIN, I2C_SDA_PIN);
  Wire.setClock(100000);
  Serial.println("[I2C]   SDA と SCL を入れ替えて探します...");
  int swapped = scanI2cAddresses(true);
  Serial.printf("[I2C]   入れ替えたとき: %d 個から返事 (WHO_AM_I 0x68=0x%02X、0x69=0x%02X)\n", swapped,
                imuWhoAmI(0x68), imuWhoAmI(0x69));
  Wire.end();
  pinMode(I2C_SDA_PIN, INPUT);
  pinMode(I2C_SCL_PIN, INPUT);
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(400000);

  if (swapped > 0) {
    Serial.printf("[I2C] → SDA と SCL が逆です。IMU の SDA を GPIO%d、SCL を GPIO%d につなぎ直してください\n",
                  I2C_SDA_PIN, I2C_SCL_PIN);
  } else if (!sdaOk && !sclOk) {
    Serial.println("[I2C] → 2 本とも反応なし。IMU に電源が来ていない可能性が高いです:");
    Serial.println("        ・IMU の VCC → 3V3、GND → GND (IMU の LED が光るか確認)");
    Serial.println("        ・IMU のピンがはんだ付けされているか");
  } else if (!sdaOk || !sclOk) {
    Serial.println("[I2C] → 反応がない線があります。その線の挿し間違い・接触不良を確認してください");
  } else {
    Serial.println("[I2C] → 線はつながっているのに返事がありません。IMU 本体の不良の可能性があります");
  }
}

// I2C を最初からやり直す (バスクリアしてから Wire を始め直す)
void i2cRestart(int sda, int scl, uint32_t clock) {
  Wire.end();
  // ESP32 が IMU と通信している途中でリセットされると、IMU が SDA を LOW のまま止まることがある。
  // SCL を手で 16 回動かしてから STOP を送り、IMU を通信の途中から抜けさせる (I2C のバスクリア)。
  // (ついでにピンの割り当てもふつうの GPIO に戻り、SDA と SCL を入れ替えても前の割り当てが残らない)
  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, OUTPUT_OPEN_DRAIN);
  digitalWrite(scl, HIGH);
  for (int i = 0; i < 16; i++) {
    digitalWrite(scl, LOW);
    delayMicroseconds(10);
    digitalWrite(scl, HIGH);
    delayMicroseconds(10);
  }
  pinMode(sda, OUTPUT_OPEN_DRAIN);
  digitalWrite(sda, LOW);
  delayMicroseconds(10);
  digitalWrite(sda, HIGH);  // SCL が HIGH のまま SDA を上げる = STOP
  delayMicroseconds(10);
  pinMode(sda, INPUT);
  pinMode(scl, INPUT);
  Wire.begin(sda, scl, clock);
}

// 指定のピンで I2C を始めて IMU を探す。見つかれば WHO_AM_I、なければ 0xFF
uint8_t findImu(int sda, int scl, uint32_t clock) {
  i2cRestart(sda, scl, clock);
  delay(10);
  // 設定のアドレス → もう片方 (0x68 / 0x69) の順に試す
  const uint8_t candidates[2] = {IMU_ADDR, (uint8_t)(IMU_ADDR ^ 1)};
  // ピンを切り替えた直後は IMU が前の通信の途中で止まっていて返事しないことがあるので、何回か試す
  for (int tries = 0; tries < 10; tries++) {
    for (uint8_t a : candidates) {
      // まず呼びかけだけして返事 (ACK) があるか確かめてから、WHO_AM_I を読む
      Wire.beginTransmission(a);
      if (Wire.endTransmission() != 0) continue;
      uint8_t who = imuWhoAmI(a);
      if (who != 0xFF && who != 0x00) {
        imuAddr = a;
        return who;
      }
      imuWhoErr = 100 + who;  // 呼びかけには返事があったが WHO_AM_I が変 (100 + 読めた値の下位)
    }
    delay(5);
  }
  // それでもだめなら、全部のアドレスに順番に呼びかける (この方法でだけ返事をする IMU があるため)
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() != 0) continue;
    if (a != candidates[0] && a != candidates[1]) continue;
    uint8_t who = imuWhoAmI(a);
    if (who != 0xFF && who != 0x00) {
      imuAddr = a;
      return who;
    }
  }
  return 0xFF;
}

void setupImu() {
  // SDA と SCL が逆につながっていても、線が長くて速い通信が届かなくても動くように、
  // 「向き」と「速さ」を変えながら探す
  const int pinSets[2][2] = {{I2C_SDA_PIN, I2C_SCL_PIN}, {I2C_SCL_PIN, I2C_SDA_PIN}};
  const uint32_t clocks[2] = {400000, 100000};
  uint8_t who = 0xFF;
  for (uint32_t clk : clocks) {
    for (int k = 0; k < 2 && who == 0xFF; k++) {
      who = findImu(pinSets[k][0], pinSets[k][1], clk);
      if (who == 0xFF) {
        Serial.printf("[IMU]   SDA=GPIO%d SCL=GPIO%d %ukHz: 返事なし (err=%u)\n", pinSets[k][0], pinSets[k][1],
                      (unsigned)(clk / 1000), imuWhoErr);
        continue;
      }
      imuSda = pinSets[k][0];
      imuScl = pinSets[k][1];
      if (k == 1) {
        Serial.printf("[IMU] SDA と SCL が逆につながっています。入れ替えて使います (SDA=GPIO%d、SCL=GPIO%d)\n",
                      imuSda, imuScl);
      }
    }
    if (who != 0xFF) break;
  }
  if (who == 0xFF) {
    findImu(I2C_SDA_PIN, I2C_SCL_PIN, 400000);  // 元のピンに戻す
    Serial.println("[IMU] IMU (MPU6050 など) が見つかりません");
    scanI2c();
    return;
  }

  // IMU をリセットして設定する。リセットの瞬間に通信が乱れて ESP32 側の I2C が
  // おかしくなることがあるので、リセットのあとに I2C を始め直す。設定はゆっくりした通信で確実に書く
  imuWrite(0x6B, 0x80);  // リセット
  delay(100);
  i2cRestart(imuSda, imuScl, 100000);
  delay(10);
  imuConfigure();
  delay(50);

  // 確実に読める通信の速さを選ぶ (線が長い・はんだが弱いと、速い通信は届かない)
  const uint32_t speeds[3] = {400000, 100000, 50000};
  imuClock = 0;
  for (uint32_t clk : speeds) {
    i2cRestart(imuSda, imuScl, clk);  // 前の速さで失敗した影響を残さないよう、毎回始め直す
    delay(10);
    int ok = 0;
    float a[3], g[3];
    for (int i = 0; i < 20; i++) {
      if (imuReadRaw(a, g)) ok++;  // 実際と同じ 14 バイトの読み取りで試す
      delay(2);
    }
    if (ok == 20) {
      imuClock = clk;
      break;
    }
    Serial.printf("[IMU]   %ukHz では 20 回中 %d 回しか読めません\n", (unsigned)(clk / 1000), ok);
  }
  if (imuClock == 0) {
    Serial.println("[IMU] 通信が不安定で使えません。IMU の SDA・SCL・VCC・GND のはんだ付けを確認してください");
    return;
  }
  if (imuClock < 400000) {
    Serial.printf("[IMU] %ukHz でゆっくり通信します (線を短く・はんだを確実にすると速くできます)\n",
                  (unsigned)(imuClock / 1000));
  }

  // 自動のとき: 上下が逆に読めたら、IMU が裏返しに付いていると判断して FLIP 1 として読む
  // (機体は表向きに置いて電源を入れる前提)
  float acc[3], gyro[3], sum[3] = {0, 0, 0};
  bool autoFlipped = false;
  if (imuFlipAuto) {
    imuFlip = 0;
    float s[3] = {0, 0, 0};
    for (int i = 0; i < 20; i++) {
      if (imuReadRaw(acc, gyro)) for (int k = 0; k < 3; k++) s[k] += acc[k];
      delay(2);
    }
    // 大きさではなく向きで決める (加速度の感度がずれた IMU でも見分けられるように)
    float len = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    if (len > 0.001f && s[2] / len < -0.5f) {
      imuFlip = 1;
      autoFlipped = true;
    }
  }

  // 起動時に一度ジャイロのずれと置いてある向きを測る (離陸のたびにも測り直す)
  int n = 0;
  float accSum[3] = {0, 0, 0};
  for (int i = 0; i < 300; i++) {
    if (imuReadRaw(acc, gyro)) {
      for (int k = 0; k < 3; k++) { sum[k] += gyro[k]; accSum[k] += acc[k]; }
      n++;
    }
    delay(2);
  }
  if (n < 100) {
    Serial.printf("[IMU] 値が読めません (300 回中 %d 回だけ読めた。配線を確認)。離陸できません\n", n);
    return;
  }
  for (int k = 0; k < 3; k++) { gyroBias[k] = sum[k] / n; accSum[k] /= n; }
  // 置いてあるだけなら加速度は重力の 1g くらいになるはず。0 に近い・大きすぎる値は読み取りが壊れている。
  // 傾きは重力の向きだけで計算するので、感度が少しずれた IMU (互換品のチップなど) は警告だけにして使う
  float g1 = sqrtf(accSum[0] * accSum[0] + accSum[1] * accSum[1] + accSum[2] * accSum[2]);
  if (g1 < 0.3f || g1 > 2.0f) {
    Serial.printf("[IMU] 値がおかしいです (重力 %.2fg、1g くらいのはず)。配線か IMU を確認してください。離陸できません\n", g1);
    return;
  }
  if (g1 < 0.8f || g1 > 1.2f) {
    Serial.printf("[IMU] 加速度の感度がずれています (重力 %.2fg、1g のはず)。向きだけ使うので飛べますが、"
                  "IMU の交換をおすすめします\n", g1);
  }
  float bootTilt = tiltDeg(accSum);
  if (bootTilt <= LEVEL_MAX_DEG) setLevelFrom(accSum);  // 起動したときの向きを、ひとまず水平とみなす
  float lv[3] = {accSum[0], accSum[1], accSum[2]};
  applyLevel(lv);
  accelAngles(lv, &roll, &pitch);
  imuOk = true;
  Serial.printf("[IMU] 起動したときの傾き %.1f 度%s (離陸のたびに、置いてある向きを水平として測り直します)\n",
                bootTilt, bootTilt <= LEVEL_MAX_DEG ? " を水平とみなします" : "");
  const char* chip = who == 0x68 ? " MPU6050" : who == 0x70 ? " MPU6500" : who == 0x71 ? " MPU9250" : "";
  Serial.printf("[IMU] OK%s (アドレス 0x%02X、WHO_AM_I=0x%02X、FLIP %d%s)\n", chip, imuAddr, who, imuFlip,
                imuFlipAuto ? " 自動" : " 固定");
  if (autoFlipped) {
    Serial.println("[IMU] IMU が裏返しに付いているので、裏返しとして読みます (自動)");
  } else if (acc[2] < -0.5f) {
    Serial.println("[IMU] 上下が逆です (傾きすぎで離陸できません)。機体が裏返しなら表に戻してください。"
                   "IMU を裏返しに付けたなら、シリアルモニタで FLIP AUTO か FLIP 1 と打ってください");
  }
}

// 重力の向き g (置いてあるときの加速度。上向きが +) が、機体の真上 (z) から何度ずれているか
float tiltDeg(const float g[3]) {
  float len = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
  if (len < 0.01f) return 180;
  return acosf(constrain(g[2] / len, -1.0f, 1.0f)) * RAD_TO_DEG;
}

// g が真上 (0, 0, 1) になる回転を levelR にする (ロドリゲスの式: R = I + K + K^2 / (1 + cos))。
// これで「今置いてある向き」が水平になり、IMU が斜めに付いていても前後・左右の軸がずれない
void setLevelFrom(const float g[3]) {
  float len = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
  float nx = g[0] / len, ny = g[1] / len, c = g[2] / len;
  if (c < -0.9f) return;  // ほぼ逆さ (この傾きでは離陸しないので作らない)
  float K[3][3] = {{0, 0, -nx}, {0, 0, -ny}, {nx, ny, 0}};  // v = n × z = (ny, -nx, 0) の外積の行列
  float f = 1.0f / (1.0f + c);
  for (int i = 0; i < 3; i++) {
    for (int j = 0; j < 3; j++) {
      float k2 = 0;
      for (int m = 0; m < 3; m++) k2 += K[i][m] * K[m][j];
      levelR[i][j] = (i == j ? 1.0f : 0.0f) + K[i][j] + k2 * f;
    }
  }
}

// 機体の向きの値を、水平とみなした向きの値に直す
void applyLevel(float a[3]) {
  float t[3];
  for (int i = 0; i < 3; i++) t[i] = levelR[i][0] * a[0] + levelR[i][1] * a[1] + levelR[i][2] * a[2];
  for (int i = 0; i < 3; i++) a[i] = t[i];
}

void startCalibration() {
  for (int k = 0; k < 6; k++) calibSum[k] = 0;
  calibCount = 0;
}

// 戻り値: NULL = OK、それ以外 = 離陸しない理由 (アプリに送る短い名前)
const char* finishCalibration() {
  if (!imuOk && SIMULATION) return NULL;  // IMU なしのシミュレーションでは測らない
  if (calibCount < 50) return "imu_read";
  float g[3];
  for (int k = 0; k < 3; k++) {
    gyroBias[k] = calibSum[k] / calibCount;
    g[k] = calibSum[k + 3] / calibCount;
  }
  float tilt = tiltDeg(g);
  if (tilt > LEVEL_MAX_DEG) {
    Serial.printf("[ARM] 傾き %.1f 度 (%.0f 度まで)\n", tilt, LEVEL_MAX_DEG);
    return "tilted";
  }
  setLevelFrom(g);  // 飛ばす前に置いてある向きを水平として固定する
  roll = 0;
  pitch = 0;
  Serial.printf("[ARM] 今の向き (傾き %.1f 度) を水平として固定しました\n", tilt);
  return NULL;
}

// --- 姿勢制御 ---------------------------------------------------------------

void resetPid() {
  iRoll = iPitch = iYaw = 0;
  prevRollRate = rollRate;
  prevPitchRate = pitchRate;
}

void stopMotors() {
  for (int i = 0; i < 4; i++) motorOut[i] = 0;
}

void controlStep(float dt) {
  // 1. IMU を読んで傾きを更新する (ジャイロと加速度を混ぜる相補フィルタ)
  float acc[3], gyro[3];
  if (imuOk && imuReadRaw(acc, gyro)) {
    if (imuFailCount >= 3) Serial.println("[IMU] また読めるようになりました");
    imuFailCount = 0;
    if (state == ARMING) {
      for (int k = 0; k < 3; k++) {
        calibSum[k] += gyro[k];
        calibSum[k + 3] += acc[k];
      }
      calibCount++;
    }
    // ジャイロのずれを引いてから、両方とも「離陸前の向き = 水平」の向きに直す
    for (int k = 0; k < 3; k++) gyro[k] -= gyroBias[k];
    applyLevel(acc);
    applyLevel(gyro);
    float ar, ap;
    accelAngles(acc, &ar, &ap);
    rollRate = IMU_ROLL_SIGN * gyro[0];
    pitchRate = IMU_PITCH_SIGN * gyro[1];
    yawRate = -IMU_YAW_SIGN * gyro[2];
    const float ALPHA = 0.99f;
    roll = ALPHA * (roll + rollRate * dt) + (1 - ALPHA) * ar;
    pitch = ALPHA * (pitch + pitchRate * dt) + (1 - ALPHA) * ap;
  } else if (imuOk && ++imuFailCount % 50 == 3) {
    // 続けて失敗したら I2C を始め直し、IMU も起こし直す (通信の乱れや、IMU の電源が一瞬切れたときから戻す)。
    // 戻らなければ 0.2 秒ごとにくり返す
    if (imuFailCount == 3) {
      Serial.println(imuSameCount >= IMU_FROZEN_READS ? "[IMU] 値が止まりました -> 起こし直します"
                                                      : "[IMU] 読めません -> 通信を始め直します");
    }
    i2cRestart(imuSda, imuScl, imuClock);
    imuConfigure();
    if (imuFailCount > 25 && state != DISARMED) {
      Serial.println("[IMU] 読めなくなりました -> モーター停止");
      setState(DISARMED);
    }
  } else if (imuOk && imuFailCount > 25) {
    // 0.1 秒読めなければ、そのまま飛び続けるより止めるほうが安全
    if (state != DISARMED) {
      Serial.println("[IMU] 読めなくなりました -> モーター停止");
      setState(DISARMED);
    }
  }

  // 2. 停止中: モーターテスト以外は止める
  float thr = (rc[CH_THROTTLE] - RC_MIN) / (float)(RC_MAX - RC_MIN);
  bool armed = rc[CH_AUX1] > RC_MID && state != DISARMED && state != ARMING;
  if (!armed || thr < 0.05f) {
    stopMotors();
    if (state == DISARMED && motorTestUntil && (int32_t)(millis() - motorTestUntil) < 0) {
      for (int i = 0; i < 4; i++) {
        if (motorTestIndex < 0 || motorTestIndex == i) motorOut[i] = motorTestPower;
      }
    } else {
      motorTestUntil = 0;
    }
    resetPid();
    writeMotors();
    return;
  }

  // 3. ひっくり返ったらすぐ止める
  if (fabsf(roll) > CRASH_ANGLE_DEG || fabsf(pitch) > CRASH_ANGLE_DEG) {
    Serial.printf("[CRASH] 傾きすぎ (roll=%.0f pitch=%.0f) -> モーター停止\n", roll, pitch);
    setState(DISARMED);
    stopMotors();
    writeMotors();
    return;
  }

  // 4. 目標の傾き → 目標の回転速度 → モーター出力 (PID)
  float targetRoll = (rc[CH_ROLL] - RC_MID) / 500.0f * MAX_ANGLE_DEG;
  float targetPitch = (rc[CH_PITCH] - RC_MID) / 500.0f * MAX_ANGLE_DEG;
  float targetYawRate = (rc[CH_YAW] - RC_MID) / 500.0f * MAX_YAW_RATE;

  float errRollRate = ANGLE_P * (targetRoll - roll) - rollRate;
  float errPitchRate = ANGLE_P * (targetPitch - pitch) - pitchRate;
  float errYawRate = targetYawRate - yawRate;

  if (thr > I_MIN_THROTTLE) {  // 接地中は I をためない
    iRoll = constrain(iRoll + RATE_I * errRollRate * dt, -I_LIMIT, I_LIMIT);
    iPitch = constrain(iPitch + RATE_I * errPitchRate * dt, -I_LIMIT, I_LIMIT);
    iYaw = constrain(iYaw + YAW_I * errYawRate * dt, -I_LIMIT, I_LIMIT);
  }
  float uRoll = RATE_P * errRollRate + iRoll - RATE_D * (rollRate - prevRollRate) / dt;
  float uPitch = RATE_P * errPitchRate + iPitch - RATE_D * (pitchRate - prevPitchRate) / dt;
  float uYaw = YAW_P * errYawRate + iYaw;
  prevRollRate = rollRate;
  prevPitchRate = pitchRate;

  // 5. 4 つのモーターに配分する (ミキサー)
  //   uRoll  + : 右に傾けたい → 左側 (M1, M4) を強く
  //   uPitch + : 前に傾けたい → 後ろ (M3, M4) を強く
  //   uYaw   + : 時計回りに回りたい → 反時計回りのプロペラを強く
  const float sideRoll[4] = {+1, -1, -1, +1};
  const float sidePitch[4] = {-1, -1, +1, +1};
  for (int i = 0; i < 4; i++) {
    float yawSign = MOTOR_CW[i] ? -1.0f : 1.0f;
    motorOut[i] = constrain(thr + sideRoll[i] * uRoll + sidePitch[i] * uPitch + yawSign * uYaw, 0.0f, 1.0f);
  }
  writeMotors();
}

// --- セットアップ / ループ ---------------------------------------------------

#if USE_BLE

// 受け取った 1 行を loop() 用のキューに入れる (いっぱいなら捨てる。HB はすぐ次が来る)
void queueBleLine(const uint8_t* data, size_t len) {
  char buf[BLE_LINE_MAX];
  if (len > BLE_LINE_MAX - 1) len = BLE_LINE_MAX - 1;
  memcpy(buf, data, len);
  buf[len] = '\0';
  xQueueSend(bleRxQueue, buf, 0);
}

void onBleConnect() {
  bleConnected = true;
  Serial.println("[BLE] 接続されました");
}

void onBleDisconnect() {
  bleConnected = false;
  bleRestartAdvertising = true;  // loop() で広告を再開し、もう一度つなげるようにする
  Serial.println("[BLE] 切断されました (飛行中なら 1.5 秒後に自動着陸)");
}

#if NEW_BLE_API

void bleStartAdvertising() { BLE.startAdvertising(); }

void setupBle() {
  bleRxQueue = xQueueCreate(16, BLE_LINE_MAX);
  BLE.begin(bleName);
  BLE.setMTU(185);  // STATE などの長いメッセージを 1 回で送れるように

  bleServer = BLE.createServer();
  bleServer.onConnect([](BLEServer&, const BLEConnInfo&) { onBleConnect(); });
  bleServer.onDisconnect([](BLEServer&, const BLEConnInfo&, uint8_t) { onBleDisconnect(); });
  bleServer.advertiseOnDisconnect(false);  // 広告の再開は loop() でそろえて行う

  BLEService service = bleServer.createService(BLEUUID(NUS_SERVICE_UUID));
  BLECharacteristic rx = service.createCharacteristic(
      BLEUUID(NUS_RX_UUID), BLEProperty::Write | BLEProperty::WriteNR, BLEPermission::WriteOpen);
  rx.onWrite([](BLECharacteristic& c, const BLEConnInfo&) {
    size_t len = 0;
    const uint8_t* data = c.getValue(&len);
    if (data) queueBleLine(data, len);
  });

  // 通知用の設定 (CCCD) はコア 4.x では自動で付く
  bleTx = service.createCharacteristic(BLEUUID(NUS_TX_UUID), BLEProperty::Notify, BLEPermission::None);

  bleServer.start();
  BLEAdvertising adv = BLE.getAdvertising();
  adv.addServiceUUID(BLEUUID(NUS_SERVICE_UUID));
  adv.setScanResponse(true);  // 名前はスキャン応答に入れる (広告パケットに入りきらないため)
  BLE.startAdvertising();
  Serial.printf("Bluetooth 待機中: 名前=%s\n", bleName);
}

#else  // コア 2.x / 3.x

void bleStartAdvertising() { BLEDevice::startAdvertising(); }

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer*) override { onBleConnect(); }
  void onDisconnect(BLEServer*) override { onBleDisconnect(); }
};

class RxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    // コア 2.x は std::string、3.x は String を返すが、どちらも c_str() と length() が使える
    auto value = c->getValue();
    queueBleLine((const uint8_t*)value.c_str(), value.length());
  }
};

void setupBle() {
  bleRxQueue = xQueueCreate(16, BLE_LINE_MAX);
  BLEDevice::init(bleName);
  BLEDevice::setMTU(185);  // STATE などの長いメッセージを 1 回で送れるように

  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());
  BLEService* service = server->createService(NUS_SERVICE_UUID);

  BLECharacteristic* rx = service->createCharacteristic(
      NUS_RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new RxCallbacks());

  bleTx = service->createCharacteristic(NUS_TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  bleTx->addDescriptor(new BLE2902());

  service->start();
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(NUS_SERVICE_UUID);
  adv->setScanResponse(true);  // 名前はスキャン応答に入れる (広告パケットに入りきらないため)
  BLEDevice::startAdvertising();
  Serial.printf("Bluetooth 待機中: 名前=%s\n", bleName);
}

#endif  // NEW_BLE_API

#else

// 周囲の WiFi を表示し、接続先が見えているかを返す (つながらない原因の切り分け用)
bool scanForTarget() {
  Serial.println("周囲の WiFi を検索中...");
  int n = WiFi.scanNetworks();
  bool found = false;
  for (int i = 0; i < n; i++) {
    bool match = WiFi.SSID(i) == STA_SSID;
    found |= match;
    Serial.printf("  %s %-24s 電波:%4d dBm  ch:%2d%s\n", match ? "★" : "  ",
                  WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i),
                  WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "  (パスワードなし)" : "");
  }
  WiFi.scanDelete();
  if (n <= 0) Serial.println("  WiFi が 1 つも見つかりません (アンテナ / 電源を確認)");
  if (!found) {
    Serial.printf("[!] \"%s\" が見つかりません。\n", STA_SSID);
    Serial.println("    ・SSID の綴りが一致しているか (大文字小文字・全角半角)");
    Serial.println("    ・テザリングが 2.4GHz か (iPhone は「互換性を優先」をオン)");
    Serial.println("    ・iPhone はテザリング設定画面を開いたままにする");
  }
  return found;
}

const char* wifiStatusText(wl_status_t s) {
  switch (s) {
    case WL_NO_SSID_AVAIL: return "SSID が見つからない";
    case WL_CONNECT_FAILED: return "接続失敗 (パスワード違いの可能性)";
    case WL_CONNECTION_LOST: return "接続が切れた";
    case WL_DISCONNECTED: return "未接続 (パスワード違い / 電波が弱い可能性)";
    case WL_IDLE_STATUS: return "待機中";
    default: return "不明";
  }
}

void setupWifi() {
  if (USE_STATION_MODE) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // 遅延を減らす
    bool blink = false;
    for (int attempt = 1; WiFi.status() != WL_CONNECTED; attempt++) {
      scanForTarget();
      Serial.printf("WiFi 接続中 (%d 回目): %s ", attempt, STA_SSID);
      WiFi.begin(STA_SSID, STA_PASS);
      // Super Mini 対策: 送信出力の変更は begin() の後に行う
      if (REDUCE_TX_POWER) WiFi.setTxPower(WIFI_POWER_8_5dBm);
      uint32_t start = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
        setLed(blink = !blink);
        delay(250);
        Serial.print(".");
      }
      if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("\n[!] つながりません: %s (status=%d)。再試行します\n",
                      wifiStatusText(WiFi.status()), WiFi.status());
        WiFi.disconnect();
        delay(1000);
      }
    }
    Serial.printf("\n接続完了 IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASS);
    if (REDUCE_TX_POWER) WiFi.setTxPower(WIFI_POWER_8_5dBm);
    Serial.printf("AP 起動: SSID=%s IP: %s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  }
  setLed(false);
}

#endif

// Bluetooth の名前を決める。保存した番号があれば "DroneVoice-5"、
// なければ ESP32 ごとにちがう MAC アドレスの最後の 4 文字で "DroneVoice-C214"
void makeBleName() {
  Preferences prefs;
  prefs.begin("drone", true);
  int id = prefs.getInt("id", 0);
  int flip = prefs.getInt("flip", -1);  // IMU の向きも一緒に読んでおく (-1 = 自動)
  imuFlipAuto = flip < 0;
  imuFlip = flip < 0 ? 0 : flip;
  setHoverPercent(constrain(prefs.getInt("hover", HOVER_PERCENT_DEFAULT), 30, 95));  // ホバリングの強さも
  prefs.end();
  if (id > 0) {
    snprintf(bleName, sizeof(bleName), "%s-%d", BLE_NAME_PREFIX, id);
  } else {
    uint64_t mac = ESP.getEfuseMac();  // MAC の 1 バイト目が一番下に入っている
    snprintf(bleName, sizeof(bleName), "%s-%02X%02X", BLE_NAME_PREFIX,
             (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
  }
}

void setup() {
  setupMotors();  // 最初にモーターを止めた状態にする
  Serial.begin(115200);
  delay(1000);  // USB CDC の接続待ち (起動直後のログを取りこぼさないように)
  if (LED_PIN >= 0) pinMode(LED_PIN, OUTPUT);
  setLed(false);
  makeBleName();
  Serial.printf("[POWER] ホバリング %d%% (POWER コマンドで変えられます)\n", hoverPercent);
  if (memcmp(motorPins, MOTOR_PINS, sizeof(motorPins)) != 0) {
    Serial.printf("[MOTOR] M1〜M4 のピン: GPIO%d, %d, %d, %d (PINS で変えた並び)\n",
                  motorPins[0], motorPins[1], motorPins[2], motorPins[3]);
  }
  setupImu();
#if USE_BLE
  setupBle();
#else
  setupWifi();
  udp.begin(UDP_PORT);
  Serial.printf("UDP ポート %u で待機中\n", UDP_PORT);
#endif
  Serial.printf("SIMULATION=%s\n", SIMULATION ? "ON" : "OFF");
}

void loop() {
  receivePackets();
  receiveSerial();

  if (restartAtMs && (int32_t)(millis() - restartAtMs) >= 0) {
    stopMotors();
    ESP.restart();
  }

  uint32_t nowUs = micros();
  if (nowUs - lastControlUs >= CONTROL_INTERVAL_US) {
    float dt = (nowUs - lastControlUs) / 1e6f;
    if (dt > 0.02f) dt = 0.02f;  // 起動直後や処理が詰まったとき
    lastControlUs = nowUs;
    updateRc();
    controlStep(dt);
  }

  uint32_t now = millis();

  if (now - lastStateMs >= STATE_INTERVAL_MS) {
    lastStateMs = now;
    char out[96];
    snprintf(out, sizeof(out), "STATE %s thr=%u roll=%u pitch=%u yaw=%u arm=%u",
             STATE_NAMES[state], rc[CH_THROTTLE], rc[CH_ROLL], rc[CH_PITCH], rc[CH_YAW],
             rc[CH_AUX1] > RC_MID ? 1 : 0);
    reply(out);
    if (SIMULATION && state != DISARMED) {
      Serial.printf("%s  M1〜4=%.0f/%.0f/%.0f/%.0f%%\n", out, motorOut[0] * 100, motorOut[1] * 100,
                    motorOut[2] * 100, motorOut[3] * 100);
    }
    if (imuPrint) {
      Serial.printf("[IMU] roll=%+6.1f  pitch=%+6.1f  yaw速度=%+7.1f 度/秒%s\n", roll, pitch, yawRate,
                    imuOk ? "" : "  (IMU なし)");
    }
  }

#if USE_BLE
  // 切断されたら少し待ってから広告を再開する (すぐ再開すると失敗することがある)
  static uint32_t disconnectedAtMs = 0;
  if (bleRestartAdvertising) {
    bleRestartAdvertising = false;
    disconnectedAtMs = now ? now : 1;
  }
  if (disconnectedAtMs && now - disconnectedAtMs >= 500) {
    disconnectedAtMs = 0;
    bleStartAdvertising();
    Serial.println("[BLE] 接続待ちに戻りました");
  }
#else
  // WiFi が切れたまま (テザリング側から切断された等) なら 10 秒ごとに再接続を試みる
  static uint32_t lastWifiCheckMs = 0;
  if (USE_STATION_MODE && now - lastWifiCheckMs >= 10000) {
    lastWifiCheckMs = now;
    if (WiFi.status() != WL_CONNECTED) {
      Serial.printf("[WIFI] 切断を検知 (%s)。再接続します\n", wifiStatusText(WiFi.status()));
      WiFi.reconnect();
      if (REDUCE_TX_POWER) WiFi.setTxPower(WIFI_POWER_8_5dBm);
    }
  }
#endif

  // LED: 停止中は消灯、飛行中は点灯、リンク断は点滅
  bool linkOk = now - lastPacketMs < LINK_TIMEOUT_MS;
  setLed(state != DISARMED && (linkOk || (now / 200) % 2));

  delay(1);  // シングルコアの C3 で通信処理に時間を譲る
}
