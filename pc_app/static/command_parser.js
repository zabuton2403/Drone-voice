// 日本語の音声認識テキストをドローンコマンドに変換するパーサ (ブラウザ版)。
// pc_app/command_parser.py と同じ規則。片方を変えたらもう片方も変えること。
// サーバ (server.py) なしで公開するとき (GitHub Pages など) に使う。
"use strict";

const CommandParser = (() => {
  const DEFAULT_DURATION_S = 1.0;
  const SHORT_DURATION_S = 0.5;
  const LONG_DURATION_S = 2.0;
  const MAX_DURATION_S = 5.0;

  const POWER_SLOW = 20;
  const POWER_NORMAL = 35;
  const POWER_FAST = 60;

  const DIRECTION_LABELS = {
    forward: "前進", back: "後退", left: "左移動", right: "右移動",
    up: "上昇", down: "下降", yaw_left: "左回転", yaw_right: "右回転",
  };
  const DIRECTIONS = Object.keys(DIRECTION_LABELS);
  const ACTION_LABELS = {
    takeoff: "離陸", land: "着陸", hover: "ホバリング(停止)", estop: "緊急停止(モーター停止)",
  };

  function command(action, direction = null, duration_ms = 0, power = 0) {
    return { action, direction, duration_ms, power };
  }

  function toWire(c) {
    return c.action === "move" ? `MOVE ${c.direction} ${c.duration_ms} ${c.power}` : c.action.toUpperCase();
  }

  function describe(c) {
    if (c.action === "move") {
      return `${DIRECTION_LABELS[c.direction]} ${(c.duration_ms / 1000).toFixed(1)}秒 出力${c.power}%`;
    }
    return ACTION_LABELS[c.action];
  }

  // --- 正規化 ---------------------------------------------------------------

  const KANJI_DIGITS = { "〇": 0, "零": 0, "一": 1, "二": 2, "三": 3, "四": 4, "五": 5,
    "六": 6, "七": 7, "八": 8, "九": 9 };

  // '三' -> 3, '十二' -> 12, '二十' -> 20 (99まで)
  function kanjiToInt(s) {
    const i = s.indexOf("十");
    if (i >= 0) {
      const tens = s.slice(0, i);
      const ones = s.slice(i + 1).replace(/十/g, "");
      return (tens ? KANJI_DIGITS[tens[tens.length - 1]] : 1) * 10 + (ones ? KANJI_DIGITS[ones[0]] : 0);
    }
    let value = 0;
    for (const ch of s) value = value * 10 + KANJI_DIGITS[ch];
    return value;
  }

  function normalize(text) {
    // 全角英数→半角、空白除去、漢数字→算用数字
    return text.normalize("NFKC").replace(/\s+/g, "")
      .replace(/[〇零一二三四五六七八九十]+/g, (m) => String(kanjiToInt(m)));
  }

  // --- パターン (上から順に判定。誤検出しやすいものほど先に置く) -------------

  const ESTOP = /緊急|非常|きんきゅう|ひじょう|エマージェンシー|キル|モーター停止/;
  const LAND = /着陸|着地|ランディング|降りて|降りろ|おりて|おりろ|降下して/;
  const HOVER = /止ま|止め|とま|とめ|ストップ|停止|ていし|待て|まて|ホバリング|ステイ/;
  const TAKEOFF = /離陸|テイクオフ|飛んで|飛べ|とんで|浮上/;

  // 回転は左右移動より先に判定する。反時計は時計より先。
  const DIR_PATTERNS = [
    ["yaw_left", /反時計|左.*(回|旋|向|ターン)|ひだり.*(回|まわ|むい)/],
    ["yaw_right", /時計回|右.*(回|旋|向|ターン)|みぎ.*(回|まわ|むい)/],
    ["back", /後|うしろ|バック|下が|さが/],
    ["up", /上|あが|あげ|アップ/],
    ["down", /下|ダウン/],
    ["forward", /前|まえ|進|すすめ|すすんで/],
    ["left", /左|ひだり/],
    ["right", /右|みぎ/],
  ];

  const SECONDS = /(\d+(?:\.\d+)?)(?:秒|びょう)(半|はん)?/;
  const SLOW = /ゆっくり|そっと|弱/;
  const FAST = /速く|早く|はやく|全速|強|一気/;
  const SHORT = /少し|すこし|ちょっと|ちょい/;
  const LONG = /たくさん|大きく|もっと|いっぱい/;

  // 認識テキストからコマンドを返す。該当しなければ null。
  function parse(text) {
    const t = normalize(text);
    if (!t) return null;

    if (ESTOP.test(t)) return command("estop");
    if (LAND.test(t)) return command("land");
    if (HOVER.test(t)) return command("hover");
    if (TAKEOFF.test(t)) return command("takeoff");

    const hit = DIR_PATTERNS.find(([, p]) => p.test(t));
    if (!hit) return null;
    const direction = hit[0];

    let duration;
    const m = SECONDS.exec(t);
    if (m) duration = parseFloat(m[1]) + (m[2] ? 0.5 : 0);
    else if (SHORT.test(t)) duration = SHORT_DURATION_S;
    else if (LONG.test(t)) duration = LONG_DURATION_S;
    else duration = DEFAULT_DURATION_S;
    duration = Math.max(0.1, Math.min(duration, MAX_DURATION_S));

    const power = SLOW.test(t) ? POWER_SLOW : FAST.test(t) ? POWER_FAST : POWER_NORMAL;
    return command("move", direction, Math.trunc(duration * 1000), power);
  }

  // 音声認識の候補リストから、最初に解釈できたものを [text, cmd] で返す。
  function parseAlternatives(texts) {
    for (const text of texts) {
      const cmd = parse(text);
      if (cmd) return [text, cmd];
    }
    return null;
  }

  // ボタンからの指示 (server.py の command_from_json と同じ)
  function fromJson(body) {
    const a = body.action;
    if (["takeoff", "land", "hover", "estop"].includes(a)) return command(a);
    if (a === "move") {
      if (!DIRECTIONS.includes(body.direction)) throw new Error(`不正な方向: ${body.direction}`);
      const duration = Math.max(100, Math.min(Math.trunc(body.duration_ms ?? DEFAULT_DURATION_S * 1000), MAX_DURATION_S * 1000));
      const power = Math.max(0, Math.min(Math.trunc(body.power ?? POWER_NORMAL), 100));
      return command("move", body.direction, duration, power);
    }
    throw new Error(`不正なアクション: ${a}`);
  }

  return { normalize, parse, parseAlternatives, fromJson, toWire, describe };
})();

if (typeof module !== "undefined") module.exports = CommandParser;
