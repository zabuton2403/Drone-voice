"use strict";

// 4 つのレベルの画面 (beginner / intermediate / advanced / expert.html) で共通に使う。
// <body data-level="1〜4"> でレベルを決める。1 = 初級 (ひらがな)、2〜4 = 漢字まじり。
// レベルによって画面にない部品 (速さの選択、指令値のグラフなど) は、あるときだけ使う。

const $ = (id) => document.getElementById(id);
const LEVEL = Number(document.body.dataset.level || 1);
const KID = LEVEL === 1;
// 初級はひらがな、それ以外は漢字まじり
const L = (kid, std) => (KID ? kid : std);

function setText(id, text) {
  const el = $(id);
  if (el) el.textContent = text;
}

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
    showResult(L("アプリと つながらないよ。おとなの ひとに きいてね", "アプリ (server.py) とつながりません"), true);
    return null;
  }
}

// AI に渡す「いまの状態」用に、最後の表示を覚えておく
const recent = { result: "", heard: "", nak: "" };

function showResult(text, none = false, note = "") {
  const el = $("result");
  recent.result = text + (note ? ` ${note}` : "");
  if (!el) return;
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

// --- コマンドを ことばに ---------------------------------------------------

const MOVE_WORDS = {
  forward: [["まえに", "すすむよ"], ["前に", "進みます"]],
  back: [["うしろに", "さがるよ"], ["後ろに", "下がります"]],
  left: [["ひだりに", "うごくよ"], ["左に", "動きます"]],
  right: [["みぎに", "うごくよ"], ["右に", "動きます"]],
  up: [["うえに", "あがるよ"], ["上に", "上がります"]],
  down: [["したに", "さがるよ"], ["下に", "下がります"]],
  yaw_left: [["ひだりに", "まわるよ"], ["左に", "回ります"]],
  yaw_right: [["みぎに", "まわるよ"], ["右に", "回ります"]],
};
const ACTION_WORDS = {
  takeoff: [L("わかった！ とぶよ 🛫", "離陸します 🛫")],
  land: [L("わかった！ おりるよ 🛬", "着陸します 🛬")],
  hover: [L("わかった！ その ばで とまるよ ✋", "その場でホバリングします ✋")],
  estop: [L("きんきゅう ていし！ プロペラを とめたよ 🛑", "緊急停止！ モーターを止めました 🛑")],
};

function friendlyText(r) {
  const c = r.cmd;
  if (!c) return r.command;
  if (c.action !== "move") return (ACTION_WORDS[c.action] || [r.command])[0];
  const [where, verb] = MOVE_WORDS[c.direction][KID ? 0 : 1];
  const sec = Math.round(c.duration_ms / 100) / 10;
  if (KID) {
    const speed = c.power <= 20 ? "ゆっくり " : c.power >= 60 ? "はやく " : "";
    return `わかった！ ${speed}${where} ${sec}びょう ${verb}`;
  }
  const speed = c.power <= 20 ? "ゆっくり" : c.power >= 60 ? "速く" : "";
  const detail = LEVEL >= 3 ? ` (出力 ${c.power}%)` : "";
  return `${speed}${where} ${sec}秒 ${verb}${detail}`;
}

function report(r) {
  const note = r.sent ? "" : L("（ドローンと つながって いないので とどかなかったよ）", "(ドローンとつながっていないので届いていません)");
  showResult(friendlyText(r), false, note);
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
    showResult(L("ごめんね、わからなかったよ。もう いちど いってね", "コマンドとして聞き取れませんでした。もう一度話してください"), true);
    return;
  }
  if (viaBle) r.sent = await bleSend(r.wire);
  report(r);
}

async function sendCmd(body) {
  // 緊急停止はサーバを通さずに、すぐ送る
  if (body.action === "estop" && bleReady()) {
    const sent = await bleSend("ESTOP");
    report({ cmd: { action: "estop" }, sent, wire: "ESTOP" });
    return;
  }
  const viaBle = standalone || bleReady();
  const r = await analyze("/api/cmd", { ...body, dry_run: viaBle });
  if (!r) return;
  if (r.error) {
    showResult(r.error, true);
    return;
  }
  if (!r.command) return;
  if (viaBle) r.sent = await bleSend(r.wire);
  report(r);
}

// 中級以上: ボタンで動かすときの「時間」と「強さ」を画面で選べる
function moveOptions() {
  const opts = {};
  const dur = $("duration");
  const pow = $("power");
  if (dur) opts.duration_ms = Math.round(Number(dur.value) * 1000);
  if (pow) opts.power = Number(pow.value);
  return opts;
}

// --- ログ ------------------------------------------------------------------

const logLines = [];

function pushLog(line) {
  logLines.push(line);
  if (logLines.length > 200) logLines.shift();
  const log = $("log");
  if (!log) return;
  log.textContent += line + "\n";
  log.scrollTop = log.scrollHeight;
}

function addLog(text) {
  const time = new Date().toTimeString().slice(0, 8);
  pushLog(`${time} ${text}`);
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

// [初級, 中級以上]
const NAK_TEXT = {
  already_flying: ["もう とんで いるよ", "もう飛んでいます"],
  not_flying: ["まだ とんで いないよ", "まだ飛んでいません"],
  not_hovering: ["まだ とんで いないよ。さきに「とんで」って いってね", "浮いているときだけ動かせます。先に離陸してください"],
  no_imu: ["ドローンの センサーが みつからないよ。おとなの ひとに みてもらってね", "傾きを測るセンサー (IMU) が見つからないため、離陸できませんでした"],
  tilted: ["ドローンが かたむいて いるよ。たいらな ところに おいてね", "機体が傾いているため、離陸を中止しました"],
  imu_read: ["ドローンの センサーが よめないよ。おとなの ひとに みてもらってね", "傾きを測るセンサー (IMU) の値が読めないため、離陸を中止しました"],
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

// 書き込みの確認あり / なしを選んで送る。
// writeValueWithResponse / WithoutResponse は Chrome・Edge 85 から。それより古いブラウザには
// writeValue しかないので、そちらで送る (確認のあり / なしはブラウザが決める。ESP32 はどちらも受け取る)
function bleWriteRaw(rx, data, withResponse) {
  if (withResponse || !rx.properties.writeWithoutResponse) {
    if (rx.writeValueWithResponse) return rx.writeValueWithResponse(data);
  } else if (rx.writeValueWithoutResponse) {
    return rx.writeValueWithoutResponse(data);
  }
  return rx.writeValue(data);
}

// GATT の操作は同時に 1 つしかできないので、順番待ちの列に並べる
function bleWrite(text, withResponse) {
  const data = new TextEncoder().encode(text);
  const rx = ble.rx;
  ble.pending++;
  const p = ble.queue.then(() => bleWriteRaw(rx, data, withResponse));
  ble.queue = p.catch(() => {}).finally(() => { ble.pending--; });
  return p;
}

async function bleSend(wire) {
  if (!bleReady() || !wire) return false;
  ble.seq++;
  try {
    // 書き込みの確認を待つので、届いたかどうかがわかる
    await bleWrite(`${ble.seq} ${wire}`, true);
    addLog(`→ ${ble.seq} ${wire} (Bluetooth)`);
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
    recent.nak = `${cmd} ${reason}`;
    addLog(`← ${cmd} 拒否: ${NAK_REASONS[reason] || reason}`);
    const t = NAK_TEXT[reason];
    showResult(t ? t[KID ? 0 : 1] : L("ドローンが できなかったみたい", `ドローンが断りました (${reason})`), true);
  } else if (kind === "ACK") {
    if (LEVEL >= 4) addLog(`← ${msg.trim()}`);
  } else {
    addLog(`← ${msg}`);
  }
}

function onBleDisconnected() {
  const wasConnected = ble.connected;
  clearInterval(ble.hbTimer);
  Object.assign(ble, { connected: false, rx: null, hbTimer: null, state: "UNKNOWN", info: "" });
  if (wasConnected) {
    addLog("Bluetooth 切断 (飛行中なら ESP32 が自動着陸します)");
    showResult(L("ドローンとの つながりが きれたよ。とんで いたら じどうで おりるよ",
      "ドローンとの接続が切れました。飛んでいたら自動で着陸します"), true);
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
    if (e.name !== "NotFoundError") showResult(L("Bluetooth が つかえないよ", "Bluetooth が使えません"), true, e.message);
    return; // NotFoundError = えらぶ画面で キャンセルした
  }
  showResult(L(`${device.name || "ドローン"} に つないで いるよ…`, `${device.name || "ドローン"} に接続中…`), true);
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
    showResult(L(`${device.name || "ドローン"} と つながったよ！`, `${device.name || "ドローン"} と接続しました`));
  } catch (e) {
    addLog(`Bluetooth 接続エラー: ${e.message}`);
    showResult(L("つなげなかったよ。ドローンの でんげんを たしかめて、もう いちど おしてね",
      "接続できませんでした。ドローンの電源を確かめて、もう一度押してください"), true);
    if (device.gatt.connected) device.gatt.disconnect();
  }
}

if (navigator.bluetooth) {
  $("bt")?.addEventListener("click", bleConnect);
  $("btOff")?.addEventListener("click", () => ble.device && ble.device.gatt.disconnect());
}

// --- ボタン / キーボード ---------------------------------------------------

$("estop")?.addEventListener("click", () => sendCmd({ action: "estop" }));
document.querySelectorAll("[data-action]").forEach((b) =>
  b.addEventListener("click", () => sendCmd({ action: b.dataset.action })));
document.querySelectorAll("[data-move]").forEach((b) =>
  b.addEventListener("click", () => sendCmd({ action: "move", direction: b.dataset.move, ...moveOptions() })));

// 選択の今の値を横に表示する (中級以上)
for (const id of ["duration", "power"]) {
  const el = $(id);
  if (!el) continue;
  const show = () => setText(`${id}Value`, id === "duration" ? `${el.value} 秒` : `${el.value} %`);
  el.addEventListener("input", show);
  show();
}

document.addEventListener("keydown", (e) => {
  if (["INPUT", "TEXTAREA", "SELECT"].includes(e.target.tagName)) return;
  if (e.code === "Space" || e.code === "Escape") {
    e.preventDefault();
    sendCmd({ action: "estop" });
    $("estop")?.classList.add("pressed");
    setTimeout(() => $("estop")?.classList.remove("pressed"), 150);
  }
});

function showHeard(text, interim = false) {
  recent.heard = text;
  const el = $("heard");
  if (!el) return;
  el.textContent = `「${text}」`;
  el.classList.toggle("interim", interim);
}

$("textForm")?.addEventListener("submit", (e) => {
  e.preventDefault();
  const text = $("textInput").value.trim();
  if (!text) return;
  showHeard(text);
  sendVoice([text]);
  $("textInput").value = "";
});

// 超上級: 通信プロトコルの形でコマンドを打つ (例: MOVE forward 1500 40)
// 送る前に同じ検査 (時間 5 秒・出力の上限など) を通すので、決まった形のコマンドだけ送れる
$("rawForm")?.addEventListener("submit", (e) => {
  e.preventDefault();
  const input = $("rawInput");
  const parts = input.value.trim().split(/\s+/);
  const kind = (parts[0] || "").toUpperCase();
  let body;
  if (["TAKEOFF", "LAND", "HOVER", "ESTOP"].includes(kind)) {
    body = { action: kind.toLowerCase() };
  } else if (kind === "MOVE" && parts.length === 4) {
    body = { action: "move", direction: parts[1], duration_ms: Number(parts[2]), power: Number(parts[3]) };
  } else {
    addLog(`形式エラー: 「${input.value}」 (TAKEOFF / LAND / HOVER / ESTOP / MOVE <方向> <ミリ秒> <出力%>)`);
    return;
  }
  addLog(`> ${input.value.trim()}`);
  sendCmd(body);
  input.value = "";
});

// --- 音声認識 (Web Speech API) ---------------------------------------------

// 認識途中でもこれらが聞こえたら確定を待たずに即送信する (止める系は遅延を最小に)
const URGENT = /緊急|非常|きんきゅう|ひじょう|エマージェンシー|ストップ|止ま|とま|停止|ていし/;

const Recognition = window.SpeechRecognition || window.webkitSpeechRecognition;
let recog = null;
let listening = false;
const handledResults = new Set();

const MIC_IDLE = L("おして はなしてね", "押して話す");
const MIC_ON = L("きいて いるよ…（おすと おわる）", "聞き取り中…（押すと終了）");

function setMic(on) {
  listening = on;
  $("mic")?.classList.toggle("on", on);
  setText("micLabel", on ? MIC_ON : MIC_IDLE);
}

function stopMic() {
  if (!listening) return;
  setMic(false);
  recog?.stop();
}

if (!Recognition) {
  if ($("mic")) $("mic").disabled = true;
  setText("micLabel", L("この ブラウザでは こえが つかえないよ（Chrome か Edge で ひらいてね）",
    "このブラウザでは音声認識が使えません (Chrome か Edge で開いてください)"));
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
      "not-allowed": L("マイクが つかえないよ。マイクを「許可」してね", "マイクが使えません。マイクを「許可」してください"),
      "network": L("インターネットに つながって いないよ", "インターネットにつながっていません (音声認識に必要)"),
      "audio-capture": L("マイクが みつからないよ", "マイクが見つかりません"),
    };
    if (ev.error === "no-speech" || ev.error === "aborted") return;
    showResult(messages[ev.error] || L("こえが うまく きけなかったよ", "うまく聞き取れませんでした"), true, `(${ev.error})`);
    addLog(`音声認識エラー: ${ev.error}`);
    if (ev.error === "not-allowed" || ev.error === "audio-capture") setMic(false);
  };

  // continuous でも一定時間で終了するので、認識中なら自動で再開する
  recog.onend = () => {
    handledResults.clear();
    if (listening) {
      try { recog.start(); } catch (_) { /* 既に開始済み */ }
    }
  };

  $("mic")?.addEventListener("click", () => {
    if (listening) {
      stopMic();
    } else {
      window.dispatchEvent(new Event("drone-mic-start")); // AI 相談のマイクを止めてもらう
      setMic(true);
      try { recog.start(); } catch (_) { /* 既に開始済み */ }
    }
  });
}

// --- 状態ポーリング --------------------------------------------------------
// このポーリングが止まると (タブを閉じた等) サーバはハートビートを止め、ESP32 は自動着陸する

// [初級のことば, 中級以上のことば, ドローンの絵のクラス]
const STATES = {
  NO_LINK:    ["ドローンを さがして いるよ…", "ドローンを探しています…", "off"],
  UNKNOWN:    ["ドローンを さがして いるよ…", "ドローンを探しています…", "off"],
  DISARMED:   ["じめんで おやすみ ちゅう 💤", "地面で停止中 💤", "sleep"],
  ARMING:     ["じゅんび ちゅう… プロペラが まわるよ", "準備中 (アーム)… プロペラが回ります", "spin"],
  TAKING_OFF: ["とびあがって いるよ！", "離陸中", "spin up"],
  HOVERING:   ["そらに うかんで いるよ ☁️", "ホバリング中 ☁️", "spin up hovering"],
  MOVING:     ["うごいて いるよ！", "移動中", "spin up moving"],
  LANDING:    ["おりて いるよ…", "着陸中…", "spin landing"],
};
const STATE_RAW = {
  NO_LINK: "リンクなし", UNKNOWN: "-", DISARMED: "停止中", ARMING: "アーム中",
  TAKING_OFF: "離陸中", HOVERING: "ホバリング", MOVING: "移動中", LANDING: "着陸中",
};
let lastLog = 0;
const view = { linkOk: false, linkDetail: "-", state: "NO_LINK", info: "" };

function setLink(ok, kidText, stdText, detail) {
  const el = $("link");
  if (el) {
    el.textContent = L(kidText, stdText);
    el.className = "badge " + (ok ? "good" : "bad");
  }
  setText("linkDetail", detail);
  view.linkOk = ok;
  view.linkDetail = detail;
}

function showDrone(state, info) {
  const [kid, std, cls] = STATES[state] || [state, state, ""];
  setText("state", L(kid, std));
  const sky = $("sky");
  if (sky) sky.className = "sky " + cls;
  setText("stateRaw", STATE_RAW[state] || state);
  setText("info", info);
  view.state = state;
  view.info = info;
  showTelemetry(info);
}

// --- 指令値 (上級以上) -----------------------------------------------------
// STATE の thr/roll/pitch/yaw は、ESP32 が自分に出している指令 (RC スティック相当 1000〜2000、中央 1500)。
// 実際の傾きではないことに注意。

const TELEMETRY_KEYS = ["thr", "roll", "pitch", "yaw"];
const telemetryHistory = []; // [{t, thr, roll, pitch, yaw}]

function parseInfo(info) {
  const out = {};
  for (const kv of (info || "").split(" ")) {
    const [k, v] = kv.split("=");
    if (k && v !== undefined && !Number.isNaN(Number(v))) out[k] = Number(v);
  }
  return out;
}

function showTelemetry(info) {
  const box = $("telemetry");
  if (!box) return;
  const v = parseInfo(info);
  for (const k of TELEMETRY_KEYS) {
    const row = box.querySelector(`[data-key="${k}"]`);
    if (!row) continue;
    const val = v[k];
    row.querySelector("output").textContent = val === undefined ? "-" : val;
    const bar = row.querySelector(".fill");
    if (k === "thr") {
      const p = val === undefined ? 0 : Math.max(0, Math.min(1, (val - 1000) / 1000));
      bar.style.left = "0";
      bar.style.width = `${p * 100}%`;
    } else {
      const d = val === undefined ? 0 : Math.max(-1, Math.min(1, (val - 1500) / 500));
      bar.style.left = `${50 + Math.min(d, 0) * 50}%`;
      bar.style.width = `${Math.abs(d) * 50}%`;
    }
  }
  const arm = box.querySelector("[data-key=arm] output");
  if (arm) arm.textContent = v.arm === undefined ? "-" : v.arm ? "ON" : "OFF";

  if (v.thr !== undefined) {
    telemetryHistory.push({ t: performance.now(), ...v });
    while (telemetryHistory.length && performance.now() - telemetryHistory[0].t > 30000) telemetryHistory.shift();
  }
  drawChart();
}

const CHART_COLORS = { thr: "#e0a100", roll: "#2b8be6", pitch: "#16a34a", yaw: "#c2410c" };

function drawChart() {
  const cv = $("chart");
  if (!cv) return;
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth, h = cv.clientHeight;
  if (cv.width !== w * dpr) { cv.width = w * dpr; cv.height = h * dpr; }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  const style = getComputedStyle(document.body);
  g.strokeStyle = style.getPropertyValue("--border");
  g.lineWidth = 1;
  for (const y of [1000, 1500, 2000]) {
    const py = h - ((y - 1000) / 1000) * h;
    g.beginPath(); g.moveTo(0, py); g.lineTo(w, py); g.stroke();
  }
  const now = performance.now();
  for (const k of TELEMETRY_KEYS) {
    g.strokeStyle = CHART_COLORS[k];
    g.lineWidth = 2;
    g.beginPath();
    telemetryHistory.forEach((p, i) => {
      const x = w - ((now - p.t) / 30000) * w;
      const y = h - ((p[k] - 1000) / 1000) * h;
      if (i === 0) g.moveTo(x, y); else g.lineTo(x, y);
    });
    g.stroke();
  }
}

function showLinkStats() {
  if (!$("linkStats")) return;
  const age = ble.connected ? `${Math.round(performance.now() - ble.lastRx)} ms` : "-";
  setText("statSeq", ble.seq);
  setText("statRx", age);
  setText("statPending", ble.pending);
  setText("statMode", standalone ? "公開版 (Bluetooth のみ)" : "server.py");
}

// Bluetooth と WiFi のどちらかでつながっていれば、つなぐボタンは隠す
function showBtButtons(linked) {
  if ($("bt")) $("bt").hidden = !navigator.bluetooth || linked;
  if ($("btOff")) $("btOff").hidden = !ble.connected;
}

function showBleLink(bleAlive) {
  setLink(bleAlive, bleAlive ? "✅ つながって いるよ" : "🔌 へんじが ないよ",
    bleAlive ? "✅ 接続中" : "🔌 応答なし",
    `Bluetooth ${ble.device.name || ""}${bleAlive ? "" : " (応答なし)"}`);
  showDrone(bleAlive ? ble.state : "NO_LINK", bleAlive ? ble.info : "");
}

function pollStandalone(bleAlive) {
  if (ble.connected) {
    showBleLink(bleAlive);
  } else if (navigator.bluetooth) {
    setLink(false, "🔌 つながって いないよ", "🔌 未接続", "Bluetooth 未接続");
    showDrone("NO_LINK", "");
    setText("state", L("「ドローンと つなぐ」を おしてね", "「Bluetooth で接続」を押してください"));
  } else {
    setLink(false, "🎮 れんしゅう モード", "🎮 練習モード", "この端末/ブラウザは Bluetooth 非対応");
    showDrone("NO_LINK", "");
    setText("state", L("れんしゅう モード（こえは きくけど ドローンには とどかないよ）",
      "練習モード (声は聞き取りますが、ドローンには届きません)"));
  }
  showBtButtons(ble.connected);
}

async function poll() {
  const bleAlive = ble.connected && performance.now() - ble.lastRx < BLE_LINK_TIMEOUT_MS;
  showLinkStats();
  if (standalone) {
    pollStandalone(bleAlive);
    return;
  }
  try {
    const s = await (await fetch(`/api/status?log=${lastLog}`)).json();
    if (ble.connected) {
      showBleLink(bleAlive);
    } else {
      if (s.connected) setLink(true, "✅ つながって いるよ", "✅ 接続中", `WiFi ${s.esp_ip}`);
      else setLink(false, "🔌 つながって いないよ", "🔌 未接続", s.esp_ip ? "WiFi 応答なし" : "WiFi で ESP32 探索中… / Bluetooth 未接続");
      showDrone(s.state, s.connected ? s.info : "");
    }
    showBtButtons(ble.connected || s.connected);

    for (const line of s.logs) {
      const [id, text] = line.split("\t");
      lastLog = Number(id);
      if (text.includes("拒否")) recent.nak = text;
      pushLog(text);
    }
  } catch (_) {
    setLink(false, "⚠️ アプリが とまって いるよ", "⚠️ アプリ停止", "サーバ停止");
    setText("state", L("おとなの ひとに きいてね", "server.py が止まっています"));
    if ($("sky")) $("sky").className = "sky off";
  }
}

// --- AI 相談 (coach.js) に渡す「いまの状態」 -------------------------------

window.DroneApp = {
  level: LEVEL,
  stopMic,
  isStandalone: () => standalone,
  snapshot() {
    return {
      接続: `${view.linkOk ? "つながっている" : "つながっていない"} (${view.linkDetail})`,
      ドローンの状態: `${view.state} (${STATE_RAW[view.state] || "-"})`,
      指令値: view.info || "-",
      最後に断られた理由: recent.nak || "なし",
      画面のドローンの返事: recent.result || "-",
      最後に聞こえた言葉: recent.heard || "-",
      ブラウザ: [
        navigator.bluetooth ? "Bluetooth 対応" : "Bluetooth 非対応",
        Recognition ? "音声認識 対応" : "音声認識 非対応",
        standalone ? "公開版 (server.py なし)" : "PC アプリ (server.py)",
      ].join(" / "),
      最近のログ: logLines.slice(-15).join("\n") || "なし",
    };
  },
};

// server.py が応答するかで、ローカル版か公開版かを決める
(async () => {
  try {
    const s = await (await fetch("/api/status?log=0")).json();
    standalone = typeof s.connected !== "boolean";
  } catch (_) {
    standalone = true;
  }
  if (standalone) addLog("公開版: 解析はブラウザ内、ドローンへは Bluetooth で送ります");
  window.dispatchEvent(new Event("drone-app-ready"));
  setInterval(poll, 300);
  poll();
})();
