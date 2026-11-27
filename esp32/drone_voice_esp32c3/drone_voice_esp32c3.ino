/*
 * Drone Voice - ESP32-C3 ファームウェア
 *
 * PC アプリから Bluetooth (BLE) または WiFi (UDP) でコマンドを受け取り、
 * フライトコントローラ (Betaflight / iNav) に MSP_SET_RAW_RC で RC チャンネル値を送る。
 *
 *   PC のブラウザ --(Bluetooth LE)--> ESP32-C3 --(UART1/MSP)--> フライトコントローラ
 *   PC アプリ     --(WiFi/UDP)------> ESP32-C3 --(UART1/MSP)--> フライトコントローラ
 *
 * 通信方式は下の USE_BLE で切り替える。どちらもコマンドの文字列は同じ。
 * BLE は Nordic UART Service と同じ UUID を使う
 *   (RX = 書き込み: PC → ESP32、TX = 通知: ESP32 → PC)。
 *
 * 配線 (既定):
 *   ESP32-C3 GPIO5 (TX) -> FC の UART RX
 *   ESP32-C3 GPIO4 (RX) <- FC の UART TX
 *   GND 共通
 *   ※ GPIO2 / 8 / 9 は起動モード決定ピン、GPIO18 / 19 は USB なので使わない
 *
 * Arduino IDE の設定:
 *   - ボード: "ESP32C3 Dev Module" (ESP32-C3 Super Mini もこれで OK)
 *   - USB CDC On Boot: "Enabled"  (USB 経由でシリアルモニタを見るため)
 *
 * FC 側設定 (Betaflight Configurator):
 *   - Ports: 接続した UART の "Configuration/MSP" を ON
 *   - Receiver: Receiver Mode = "MSP RX input"、チャンネルマップ AETR1234
 *   - Modes: ARM = AUX1 (1700-2100)、(可能なら) 高度維持 = AUX2 (1700-2100)
 *
 * 必ずプロペラを外して動作確認してから飛行させること。
 * Arduino-ESP32 コア 2.x / 3.x で動作 (追加ライブラリ不要)。
 */

// ===================== 通信方式 =====================
// 1 = Bluetooth (BLE): PC のブラウザ (Chrome / Edge) と直接つながる。WiFi もテザリングも不要
// 0 = WiFi (UDP): 下の WiFi 設定で同じネットワークにつなぐ
#define USE_BLE 1

#if USE_BLE
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#else
#include <WiFi.h>
#include <WiFiUdp.h>
#endif

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#warning "このスケッチは ESP32-C3 用です。ボード設定を確認してください。"
#endif

// ===================== 設定 =====================

// Bluetooth の名前。ブラウザの「つなぐ」画面にこの名前が出る。
// 教室で何台も使うときは "DroneVoice-1", "DroneVoice-2" … のように番号を変える
// (「DroneVoice」で始まる名前にすること)。
const char* BLE_NAME = "DroneVoice-1";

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

// true: FC には送らず、RC 値をシリアルモニタに表示するだけ (机上テスト用)
const bool SIMULATION = false;

// FC 接続用 UART (C3 は UART0 / UART1 の 2 つだけ。UART0 は書き込み・ログ用なので UART1 を使う)
HardwareSerial FcSerial(1);
const int FC_RX_PIN = 4;
const int FC_TX_PIN = 5;
const uint32_t FC_BAUD = 115200;

// 状態表示 LED (ESP32-C3 Super Mini: GPIO8、LOW で点灯)。使わない場合は -1
// ※ ESP32-C3-DevKitM-1 の GPIO8 はフルカラー LED なのでこの方法では点灯しない
const int LED_PIN = 8;
const bool LED_ACTIVE_LOW = true;

// RC 値 (マイクロ秒)
const uint16_t RC_MIN = 1000;
const uint16_t RC_MID = 1500;
const uint16_t RC_MAX = 2000;
const uint16_t AUX_LOW = 1000;
const uint16_t AUX_HIGH = 2000;

// スロットル (機体ごとに要調整!)
// 高度維持モードを使う場合は HOVER_THROTTLE = 1500 (中央 = 高度維持)。
// 高度維持なしの場合は、その機体がホバリングするスロットル値を実測して設定する。
const bool USE_ALT_HOLD = true;          // AUX2 で高度維持モードを有効にする
const uint16_t THROTTLE_IDLE = 1100;     // アーム後のアイドル
const uint16_t TAKEOFF_THROTTLE = 1650;  // 上昇中
const uint16_t HOVER_THROTTLE = 1500;    // ホバリング
const uint16_t LAND_THROTTLE = 1380;     // ゆっくり下降

const uint32_t ARM_DELAY_MS = 1500;       // アームしてからスロットルを上げるまで
const uint32_t TAKEOFF_RAMP_MS = 1000;    // アイドル -> 上昇スロットルまでの時間
const uint32_t TAKEOFF_CLIMB_MS = 1500;   // 上昇スロットルを維持する時間
const uint32_t LAND_DESCEND_MS = 5000;    // 下降時間 (高度に合わせて調整)
const uint32_t LAND_SETTLE_MS = 1000;     // 接地後アイドルで待つ時間

const uint16_t MAX_DEFLECTION = 250;      // 出力 100% のときのスティック量 (±µs)
const int MAX_POWER_PERCENT = 70;         // PC から来る出力の上限
const uint32_t MAX_MOVE_MS = 5000;

const uint32_t LINK_TIMEOUT_MS = 1500;    // ハートビート途絶でフェイルセーフ着陸
const uint32_t RC_INTERVAL_MS = 20;       // 50Hz
const uint32_t STATE_INTERVAL_MS = 250;

// ================================================

enum State { DISARMED, ARMING, TAKING_OFF, HOVERING, MOVING, LANDING };
const char* STATE_NAMES[] = {"DISARMED", "ARMING", "TAKING_OFF", "HOVERING", "MOVING", "LANDING"};

// チャンネル順 AETR: roll, pitch, throttle, yaw, aux1(ARM), aux2(ALT HOLD), aux3, aux4
enum { CH_ROLL, CH_PITCH, CH_THROTTLE, CH_YAW, CH_AUX1, CH_AUX2, CH_AUX3, CH_AUX4, NUM_CH };

#if USE_BLE
// Nordic UART Service
#define NUS_SERVICE_UUID "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define NUS_RX_UUID      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  // PC → ESP32 (書き込み)
#define NUS_TX_UUID      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  // ESP32 → PC (通知)
const int BLE_LINE_MAX = 128;
BLECharacteristic* bleTx = nullptr;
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
uint32_t lastRcMs = 0;
uint32_t lastStateMs = 0;
uint16_t rc[NUM_CH];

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

bool isFlying() {
  return state == TAKING_OFF || state == HOVERING || state == MOVING;
}

// --- PC への応答 -------------------------------------------------------------

#if USE_BLE
void reply(const char* msg) {
  if (!bleConnected || !bleTx) return;
  bleTx->setValue((uint8_t*)msg, strlen(msg));
  bleTx->notify();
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
    setState(DISARMED);
    Serial.println("[ESTOP] モーター停止");
    return NULL;
  }
  if (strcmp(cmd, "TAKEOFF") == 0) {
    if (state != DISARMED) return "already_flying";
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
  rc[CH_AUX2] = AUX_LOW;
  rc[CH_AUX3] = AUX_LOW;
  rc[CH_AUX4] = AUX_LOW;

  switch (state) {
    case DISARMED:
      break;

    case ARMING:
      rc[CH_AUX1] = AUX_HIGH;
      if (t >= ARM_DELAY_MS) setState(TAKING_OFF);
      break;

    case TAKING_OFF:
      rc[CH_AUX1] = AUX_HIGH;
      if (t < TAKEOFF_RAMP_MS) {
        rc[CH_THROTTLE] = THROTTLE_IDLE + (int32_t)(TAKEOFF_THROTTLE - THROTTLE_IDLE) * t / TAKEOFF_RAMP_MS;
      } else {
        rc[CH_THROTTLE] = TAKEOFF_THROTTLE;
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
      rc[CH_AUX2] = USE_ALT_HOLD ? AUX_HIGH : AUX_LOW;
      rc[CH_THROTTLE] = HOVER_THROTTLE + (state == MOVING ? moveThrottle : 0);
      break;

    case LANDING:
      rc[CH_AUX1] = AUX_HIGH;
      rc[CH_AUX2] = USE_ALT_HOLD ? AUX_HIGH : AUX_LOW;
      if (t < LAND_DESCEND_MS) {
        rc[CH_THROTTLE] = LAND_THROTTLE;
      } else if (t < LAND_DESCEND_MS + LAND_SETTLE_MS) {
        rc[CH_AUX2] = AUX_LOW;
        rc[CH_THROTTLE] = RC_MIN;
      } else {
        setState(DISARMED);
        rc[CH_AUX1] = AUX_LOW;
        rc[CH_AUX2] = AUX_LOW;
        rc[CH_THROTTLE] = RC_MIN;
      }
      break;
  }

  for (int i = 0; i < NUM_CH; i++) rc[i] = constrain(rc[i], RC_MIN, RC_MAX);
}

// --- MSP 送信 ---------------------------------------------------------------

const uint8_t MSP_SET_RAW_RC = 200;

void sendMspRawRc() {
  uint8_t frame[6 + NUM_CH * 2];
  uint8_t size = NUM_CH * 2;
  frame[0] = '$';
  frame[1] = 'M';
  frame[2] = '<';
  frame[3] = size;
  frame[4] = MSP_SET_RAW_RC;
  uint8_t checksum = size ^ MSP_SET_RAW_RC;
  for (int i = 0; i < NUM_CH; i++) {
    uint8_t lo = rc[i] & 0xFF;
    uint8_t hi = rc[i] >> 8;
    frame[5 + i * 2] = lo;
    frame[6 + i * 2] = hi;
    checksum ^= lo ^ hi;
  }
  frame[5 + size] = checksum;
  FcSerial.write(frame, sizeof(frame));
}

// --- セットアップ / ループ ---------------------------------------------------

#if USE_BLE

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer*) override {
    bleConnected = true;
    Serial.println("[BLE] 接続されました");
  }
  void onDisconnect(BLEServer*) override {
    bleConnected = false;
    bleRestartAdvertising = true;  // loop() で広告を再開し、もう一度つなげるようにする
    Serial.println("[BLE] 切断されました (飛行中なら 1.5 秒後に自動着陸)");
  }
};

class RxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    // コア 2.x は std::string、3.x は String を返すが、どちらも c_str() が使える
    char buf[BLE_LINE_MAX];
    strncpy(buf, c->getValue().c_str(), BLE_LINE_MAX - 1);
    buf[BLE_LINE_MAX - 1] = '\0';
    xQueueSend(bleRxQueue, buf, 0);  // いっぱいなら捨てる (HB はすぐ次が来る)
  }
};

void setupBle() {
  bleRxQueue = xQueueCreate(16, BLE_LINE_MAX);
  BLEDevice::init(BLE_NAME);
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
  Serial.printf("Bluetooth 待機中: 名前=%s\n", BLE_NAME);
}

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

void setup() {
  Serial.begin(115200);
  delay(1000);  // USB CDC の接続待ち (起動直後のログを取りこぼさないように)
  if (LED_PIN >= 0) pinMode(LED_PIN, OUTPUT);
  setLed(false);
  FcSerial.begin(FC_BAUD, SERIAL_8N1, FC_RX_PIN, FC_TX_PIN);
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

  uint32_t now = millis();
  if (now - lastRcMs >= RC_INTERVAL_MS) {
    lastRcMs = now;
    updateRc();
    if (!SIMULATION) sendMspRawRc();
    // FC からの MSP 応答は使わないので読み捨てる
    while (FcSerial.available()) FcSerial.read();
  }

  if (now - lastStateMs >= STATE_INTERVAL_MS) {
    lastStateMs = now;
    char out[96];
    snprintf(out, sizeof(out), "STATE %s thr=%u roll=%u pitch=%u yaw=%u arm=%u",
             STATE_NAMES[state], rc[CH_THROTTLE], rc[CH_ROLL], rc[CH_PITCH], rc[CH_YAW],
             rc[CH_AUX1] > RC_MID ? 1 : 0);
    reply(out);
    if (SIMULATION && state != DISARMED) Serial.println(out);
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
    BLEDevice::startAdvertising();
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

  delay(1);  // シングルコアの C3 で WiFi 処理に時間を譲る
}
