"use strict";

const $ = (id) => document.getElementById(id);

// true: server.py なしで開かれた (GitHub Pages などの公開版)。
//   日本語の解析はブラウザ内 (command_parser.js)、ドローンへは Bluetooth だけで送る。
//   見ている人それぞれが、自分の近くのドローンにだけつながる。
let standalone = false;

async function post(path, body) {
  try {
    const res = await fetch(path, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
    return await res.json();
  } catch (e) {
    showResult("アプリと つながらないよ。おとなの ひとに きいてね", true);
    return null;
  }
}

function showResult(text, none = false, note = "") {
  const el = $("result");
  el.textContent = text;
  if (note) {
    const small = document.createElement("small");
    small.textContent = note;
    el.appendChild(small);
  }
  el.classList.toggle("none", none);
  el.classList.remove("flash");
  void el.offsetWidth; // アニメーションをやり直す
  el.classList.add("flash");
}

// --- コマンドを こどもむけの ことばに -------------------------------------

const MOVE_WORDS = {
  forward: ["まえに", "すすむよ"],
  back: ["うしろに", "さがるよ"],
  left: ["ひだりに", "うごくよ"],
  right: ["みぎに", "うごくよ"],
  up: ["うえに", "あがるよ"],
  down: ["したに", "さがるよ"],
  yaw_left: ["ひだりに", "まわるよ"],
  yaw_right: ["みぎに", "まわるよ"],
};
const ACTION_WORDS = {
  takeoff: "わかった！ とぶよ 🛫",
  land: "わかった！ おりるよ 🛬",
  hover: "わかった！ その ばで とまるよ ✋",
  estop: "きんきゅう ていし！ プロペラを とめたよ 🛑",
};

function kidText(r) {
  const c = r.cmd;
  if (!c) return r.command;
  if (c.action !== "move") return ACTION_WORDS[c.action] || r.command;
  const [where, verb] = MOVE_WORDS[c.direction];
  const sec = Math.round(c.duration_ms / 100) / 10;
  const speed = c.power <= 20 ? "ゆっくり " : c.power >= 60 ? "はやく " : "";
  return `わかった！ ${speed}${where} ${sec}びょう ${verb}`;
}

function report(r) {
  showResult(kidText(r), false, r.sent ? "" : "（ドローンと つながって いないので とどかなかったよ）");
}

// Bluetooth でつながっているときは、サーバには日本語の解析だけを頼み (dry_run)、
// ESP32 へはブラウザから直接送る
// server.py なしで (GitHub Pages などで) 公開したときは、解析もブラウザの中で行う
function localApi(path, body) {
  try {
    let cmd;
    if (path === "/api/voice") {
      const texts = (body.alternatives || []).filter((t) => typeof t === "string");
      const hit = CommandParser.parseAlternatives(texts);
      if (!hit) {
        addLog(`🎤 「${texts[0] ?? ""}」→ コマンドなし`);
        return { matched: false };
      }
      cmd = hit[1];
      addLog(`🎤 「${hit[0]}」→ ${CommandParser.describe(cmd)}`);
    } else {
      cmd = CommandParser.fromJson(body);
    }
    return { matched: true, command: CommandParser.describe(cmd), sent: false,
             cmd, wire: CommandParser.toWire(cmd) };
  } catch (e) {
    return { error: e.message };
  }
}

function analyze(path, body) {
  return standalone ? localApi(path, body) : post(path, body);
}

async function sendVoice(alternatives) {
  const viaBle = standalone || bleReady();
  const r = await analyze("/api/voice", { alternatives, dry_run: viaBle });
  if (!r) return;
  if (!r.matched) {
    showResult("ごめんね、わからなかったよ。もう いちど いってね", true);
    return;
  }
  if (viaBle) r.sent = await bleSend(r.wire);
  report(r);
}

async function sendCmd(body) {
  // 緊急停止はサーバを通さずに、すぐ送る
  if (body.action === "estop" && bleReady()) {
    const sent = await bleSend("ESTOP");
    report({ cmd: { action: "estop" }, sent });
    return;
  }
  const viaBle = standalone || bleReady();
  const r = await analyze("/api/cmd", { ...body, dry_run: viaBle });
  if (!r || !r.command) return;
  if (viaBle) r.sent = await bleSend(r.wire);
  report(r);
}

// --- ログ (おとなむけ) -----------------------------------------------------

function addLog(text) {
  const log = $("log");
  const time = new Date().toTimeString().slice(0, 8);
  log.textContent += `${time} ${text}\n`;
  log.scrollTop = log.scrollHeight;
}

// --- Bluetooth (Web Bluetooth) ---------------------------------------------
// ESP32 のファームウェアで USE_BLE 1 にしたとき用。Nordic UART Service と同じ UUID。
// 送る文字列は WiFi (UDP) と同じ: "<seq> <COMMAND> [args]"
// 0.2 秒ごとに "0 HB" を送り、途絶えると ESP32 が自動着陸する (タブを閉じた・切断した等)。

const NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
const NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"; // ブラウザ → ESP32
const NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"; // ESP32 → ブラウザ
const BLE_HEARTBEAT_MS = 200;
const BLE_LINK_TIMEOUT_MS = 2000;

const ble = {
  device: null, rx: null, connected: false, seq: 0,
  lastRx: 0, state: "UNKNOWN", info: "", hbTimer: null,
  queue: Promise.resolve(), pending: 0,
};

const NAK_KID = {
  already_flying: "もう とんで いるよ",
  not_flying: "まだ とんで いないよ",
  not_hovering: "まだ とんで いないよ。さきに「とんで」って いってね",
  no_imu: "ドローンの センサーが みつからないよ。おとなの ひとに みてもらってね",
  tilted: "ドローンが かたむいて いるよ。たいらな ところに おいてね",
  imu_read: "ドローンの センサーが よめないよ。おとなの ひとに みてもらってね",
};
const NAK_REASONS = {
  already_flying: "すでに飛行中です", not_flying: "飛行していません",
  not_hovering: "ホバリング中のみ移動できます", bad_args: "引数が不正です",
  bad_direction: "方向が不正です", unknown_command: "未知のコマンドです",
  no_imu: "IMU が見つからないため離陸できません (配線を確認)",
  tilted: "傾きすぎのため離陸を中止しました (水平に置く。IMU が裏返しならシリアルで FLIP 1)",
  imu_read: "IMU の値が読めないため離陸を中止しました (配線を確認)",
};

function bleReady() {
  return ble.connected && ble.rx !== null;
}

// GATT の操作は同時に 1 つしかできないので、順番待ちの列に並べる
function bleWrite(text, withResponse) {
  const data = new TextEncoder().encode(text);
  const rx = ble.rx;
  ble.pending++;
  const p = ble.queue.then(() =>
    withResponse || !rx.properties.writeWithoutResponse
      ? rx.writeValueWithResponse(data)
      : rx.writeValueWithoutResponse(data));
  ble.queue = p.catch(() => {}).finally(() => { ble.pending--; });
  return p;
}

async function bleSend(wire) {
  if (!bleReady() || !wire) return false;
  ble.seq++;
  try {
    // 書き込みの確認を待つので、届いたかどうかがわかる
    await bleWrite(`${ble.seq} ${wire}`, true);
    addLog(`→ ${wire} (Bluetooth)`);
    return true;
  } catch (e) {
    addLog(`Bluetooth 送信エラー: ${e.message}`);
    return false;
  }
}

function bleHeartbeat() {
  // 前の送信が詰まっているときは重ねない (次の 0.2 秒後に送る)
  if (!bleReady() || ble.pending > 0) return;
  bleWrite("0 HB", false).catch(() => {});
}

function onBleMessage(msg) {
  ble.lastRx = performance.now();
  const [kind, ...rest] = msg.trim().split(" ");
  if (kind === "STATE") {
    const [state, ...info] = rest;
    if (state !== ble.state) addLog(`状態: ${ble.state} → ${state}`);
    ble.state = state;
    ble.info = info.join(" ");
  } else if (kind === "NAK") {
    const [, cmd, reason] = rest;
    addLog(`← ${cmd} 拒否: ${NAK_REASONS[reason] || reason}`);
    showResult(NAK_KID[reason] || "ドローンが できなかったみたい", true);
  } else if (kind !== "ACK") {
    addLog(`← ${msg}`);
  }
}

function onBleDisconnected() {
  const wasConnected = ble.connected;
  clearInterval(ble.hbTimer);
  Object.assign(ble, { connected: false, rx: null, hbTimer: null, state: "UNKNOWN", info: "" });
  if (wasConnected) {
    addLog("Bluetooth 切断 (飛行中なら ESP32 が自動着陸します)");
    showResult("ドローンとの つながりが きれたよ。とんで いたら じどうで おりるよ", true);
  }
}

async function bleConnect() {
  let device;
  try {
    device = await navigator.bluetooth.requestDevice({
      filters: [{ namePrefix: "DroneVoice" }, { services: [NUS_SERVICE] }],
      optionalServices: [NUS_SERVICE],
    });
  } catch (e) {
    if (e.name !== "NotFoundError") showResult("Bluetooth が つかえないよ", true, e.message);
    return; // NotFoundError = えらぶ画面で キャンセルした
  }
  showResult(`${device.name || "ドローン"} に つないで いるよ…`, true);
  try {
    device.addEventListener("gattserverdisconnected", onBleDisconnected);
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(NUS_SERVICE);
    const rx = await service.getCharacteristic(NUS_RX);
    const tx = await service.getCharacteristic(NUS_TX);
    tx.addEventListener("characteristicvaluechanged",
      (e) => onBleMessage(new TextDecoder().decode(e.target.value)));
    await tx.startNotifications();
    Object.assign(ble, { device, rx, connected: true, lastRx: performance.now(), queue: Promise.resolve(), pending: 0 });
    ble.hbTimer = setInterval(bleHeartbeat, BLE_HEARTBEAT_MS);
    addLog(`Bluetooth 接続: ${device.name}`);
    showResult(`${device.name || "ドローン"} と つながったよ！`);
  } catch (e) {
    addLog(`Bluetooth 接続エラー: ${e.message}`);
    showResult("つなげなかったよ。ドローンの でんげんを たしかめて、もう いちど おしてね", true);
    if (device.gatt.connected) device.gatt.disconnect();
  }
}

if (navigator.bluetooth) {
  $("bt").addEventListener("click", bleConnect);
  $("btOff").addEventListener("click", () => ble.device && ble.device.gatt.disconnect());
}

// --- ボタン / キーボード ---------------------------------------------------

$("estop").addEventListener("click", () => sendCmd({ action: "estop" }));
document.querySelectorAll("[data-action]").forEach((b) =>
  b.addEventListener("click", () => sendCmd({ action: b.dataset.action })));
document.querySelectorAll("[data-move]").forEach((b) =>
  b.addEventListener("click", () => sendCmd({ action: "move", direction: b.dataset.move })));

document.addEventListener("keydown", (e) => {
  if (e.target.tagName === "INPUT") return;
  if (e.code === "Space" || e.code === "Escape") {
    e.preventDefault();
    sendCmd({ action: "estop" });
    $("estop").classList.add("pressed");
    setTimeout(() => $("estop").classList.remove("pressed"), 150);
  }
});

function showHeard(text, interim = false) {
  $("heard").textContent = `「${text}」`;
  $("heard").classList.toggle("interim", interim);
}

$("textForm").addEventListener("submit", (e) => {
  e.preventDefault();
  const text = $("textInput").value.trim();
  if (!text) return;
  showHeard(text);
  sendVoice([text]);
  $("textInput").value = "";
});

// --- 音声認識 (Web Speech API) ---------------------------------------------

// 認識途中でもこれらが聞こえたら確定を待たずに即送信する (止める系は遅延を最小に)
const URGENT = /緊急|非常|エマージェンシー|ストップ|止ま|とま|停止/;

const Recognition = window.SpeechRecognition || window.webkitSpeechRecognition;
let recog = null;
let listening = false;
const handledResults = new Set();

function setMic(on) {
  listening = on;
  $("mic").classList.toggle("on", on);
  $("micLabel").textContent = on ? "きいて いるよ…（おすと おわる）" : "おして はなしてね";
}

if (!Recognition) {
  $("mic").disabled = true;
  $("micLabel").textContent = "この ブラウザでは こえが つかえないよ（Chrome か Edge で ひらいてね）";
} else {
  recog = new Recognition();
  recog.lang = "ja-JP";
  recog.continuous = true;
  recog.interimResults = true;
  recog.maxAlternatives = 3;

  recog.onresult = (ev) => {
    for (let i = ev.resultIndex; i < ev.results.length; i++) {
      const res = ev.results[i];
      const text = res[0].transcript;
      showHeard(text, !res.isFinal);

      if (handledResults.has(i)) {
        if (res.isFinal) handledResults.delete(i);
        continue;
      }
      if (!res.isFinal && URGENT.test(text)) {
        handledResults.add(i);
        sendVoice([text]);
      } else if (res.isFinal && text.trim()) {
        sendVoice(Array.from(res, (alt) => alt.transcript));
      }
    }
  };

  recog.onerror = (ev) => {
    const messages = {
      "not-allowed": "マイクが つかえないよ。マイクを「許可」してね",
      "network": "インターネットに つながって いないよ",
      "audio-capture": "マイクが みつからないよ",
    };
    if (ev.error === "no-speech" || ev.error === "aborted") return;
    showResult(messages[ev.error] || "こえが うまく きけなかったよ", true, `(${ev.error})`);
    if (ev.error === "not-allowed" || ev.error === "audio-capture") setMic(false);
  };

  // continuous でも一定時間で終了するので、認識中なら自動で再開する
  recog.onend = () => {
    handledResults.clear();
    if (listening) {
      try { recog.start(); } catch (_) { /* 既に開始済み */ }
    }
  };

  $("mic").addEventListener("click", () => {
    if (listening) {
      setMic(false);
      recog.stop();
    } else {
      setMic(true);
      try { recog.start(); } catch (_) { /* 既に開始済み */ }
    }
  });
}

// --- 状態ポーリング --------------------------------------------------------
// このポーリングが止まると (タブを閉じた等) サーバはハートビートを止め、ESP32 は自動着陸する

// [こどもむけの ことば, ドローンの絵のクラス]
const STATES = {
  NO_LINK:    ["ドローンを さがして いるよ…", "off"],
  UNKNOWN:    ["ドローンを さがして いるよ…", "off"],
  DISARMED:   ["じめんで おやすみ ちゅう 💤", "sleep"],
  ARMING:     ["じゅんび ちゅう… プロペラが まわるよ", "spin"],
  TAKING_OFF: ["とびあがって いるよ！", "spin up"],
  HOVERING:   ["そらに うかんで いるよ ☁️", "spin up hovering"],
  MOVING:     ["うごいて いるよ！", "spin up moving"],
  LANDING:    ["おりて いるよ…", "spin landing"],
};
const STATE_RAW = {
  NO_LINK: "リンクなし", UNKNOWN: "-", DISARMED: "停止中", ARMING: "アーム中",
  TAKING_OFF: "離陸中", HOVERING: "ホバリング", MOVING: "移動中", LANDING: "着陸中",
};
let lastLog = 0;

function setLink(ok, text, detail) {
  $("link").textContent = text;
  $("link").className = "badge " + (ok ? "good" : "bad");
  $("linkDetail").textContent = detail;
}

function showDrone(state, info) {
  const [label, cls] = STATES[state] || [state, ""];
  $("state").textContent = label;
  $("sky").className = "sky " + cls;
  $("stateRaw").textContent = STATE_RAW[state] || state;
  $("info").textContent = info;
}

// Bluetooth と WiFi のどちらかでつながっていれば、つなぐボタンは隠す
function showBtButtons(linked) {
  $("bt").hidden = !navigator.bluetooth || linked;
  $("btOff").hidden = !ble.connected;
}

function showBleLink(bleAlive) {
  setLink(bleAlive, bleAlive ? "✅ つながって いるよ" : "🔌 へんじが ないよ",
    `Bluetooth ${ble.device.name || ""}${bleAlive ? "" : " (応答なし)"}`);
  showDrone(bleAlive ? ble.state : "NO_LINK", bleAlive ? ble.info : "");
}

function pollStandalone(bleAlive) {
  if (ble.connected) {
    showBleLink(bleAlive);
  } else if (navigator.bluetooth) {
    setLink(false, "🔌 つながって いないよ", "Bluetooth 未接続");
    showDrone("NO_LINK", "");
    $("state").textContent = "「Bluetooth で つなぐ」を おしてね";
  } else {
    setLink(false, "🎮 れんしゅう モード", "この端末/ブラウザは Bluetooth 非対応");
    showDrone("NO_LINK", "");
    $("state").textContent = "れんしゅう モード（こえは きくけど ドローンには とどかないよ）";
  }
  showBtButtons(ble.connected);
}

async function poll() {
  const bleAlive = ble.connected && performance.now() - ble.lastRx < BLE_LINK_TIMEOUT_MS;
  if (standalone) {
    pollStandalone(bleAlive);
    return;
  }
  try {
    const s = await (await fetch(`/api/status?log=${lastLog}`)).json();
    if (ble.connected) {
      showBleLink(bleAlive);
    } else {
      if (s.connected) setLink(true, "✅ つながって いるよ", `WiFi ${s.esp_ip}`);
      else setLink(false, "🔌 つながって いないよ", s.esp_ip ? "WiFi 応答なし" : "WiFi で ESP32 探索中… / Bluetooth 未接続");
      showDrone(s.state, s.connected ? s.info : "");
    }
    showBtButtons(ble.connected || s.connected);

    if (s.logs.length) {
      const log = $("log");
      for (const line of s.logs) {
        const [id, text] = line.split("\t");
        lastLog = Number(id);
        log.textContent += text + "\n";
      }
      log.scrollTop = log.scrollHeight;
    }
  } catch (_) {
    setLink(false, "⚠️ アプリが とまって いるよ", "サーバ停止");
    $("state").textContent = "おとなの ひとに きいてね";
    $("sky").className = "sky off";
  }
}
// server.py が応答するかで、ローカル版か公開版かを決める
(async () => {
  try {
    const s = await (await fetch("/api/status?log=0")).json();
    standalone = typeof s.connected !== "boolean";
  } catch (_) {
    standalone = true;
  }
  if (standalone) addLog("公開版: 解析はブラウザ内、ドローンへは Bluetooth で送ります");
  setInterval(poll, 300);
  poll();
})();
