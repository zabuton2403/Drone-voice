"""日本語の音声認識テキストをドローンコマンドに変換するパーサ。

例:
    "離陸"            -> TAKEOFF
    "前に2秒進んで"    -> MOVE forward 2000ms
    "ゆっくり右に回転"  -> MOVE yaw_right (低出力)
    "緊急停止"         -> ESTOP
"""
from __future__ import annotations

import re
import unicodedata
from dataclasses import dataclass

# 移動の既定値・上限
DEFAULT_DURATION_S = 1.0
SHORT_DURATION_S = 0.5
LONG_DURATION_S = 2.0
MAX_DURATION_S = 5.0

POWER_SLOW = 20
POWER_NORMAL = 35
POWER_FAST = 60

DIRECTIONS = ("forward", "back", "left", "right", "up", "down", "yaw_left", "yaw_right")

DIRECTION_LABELS = {
    "forward": "前進",
    "back": "後退",
    "left": "左移動",
    "right": "右移動",
    "up": "上昇",
    "down": "下降",
    "yaw_left": "左回転",
    "yaw_right": "右回転",
}


@dataclass(frozen=True)
class Command:
    action: str  # "takeoff" | "land" | "hover" | "estop" | "move"
    direction: str | None = None
    duration_ms: int = 0
    power: int = 0

    def to_wire(self) -> str:
        """ESP32 に送る文字列 (シーケンス番号は含まない)。"""
        if self.action == "move":
            return f"MOVE {self.direction} {self.duration_ms} {self.power}"
        return self.action.upper()

    def describe(self) -> str:
        if self.action == "move":
            return (f"{DIRECTION_LABELS[self.direction]} "
                    f"{self.duration_ms / 1000:.1f}秒 出力{self.power}%")
        return {
            "takeoff": "離陸",
            "land": "着陸",
            "hover": "ホバリング(停止)",
            "estop": "緊急停止(モーター停止)",
        }[self.action]


# --- 正規化 ---------------------------------------------------------------

_KANJI_DIGITS = {"〇": 0, "零": 0, "一": 1, "二": 2, "三": 3, "四": 4, "五": 5,
                 "六": 6, "七": 7, "八": 8, "九": 9}


def _kanji_to_int(s: str) -> int:
    """'三' -> 3, '十二' -> 12, '二十' -> 20 (99まで)。"""
    if "十" in s:
        tens, _, ones = s.partition("十")
        return (_KANJI_DIGITS[tens] if tens else 1) * 10 + (_KANJI_DIGITS[ones] if ones else 0)
    value = 0
    for ch in s:
        value = value * 10 + _KANJI_DIGITS[ch]
    return value


def normalize(text: str) -> str:
    # 全角英数→半角、空白除去、漢数字→算用数字
    text = unicodedata.normalize("NFKC", text)
    text = re.sub(r"\s+", "", text)
    return re.sub(r"[〇零一二三四五六七八九十]+",
                  lambda m: str(_kanji_to_int(m.group())), text)


# --- パターン (上から順に判定。誤検出しやすいものほど先に置く) -------------

_ESTOP = re.compile(r"緊急|非常|きんきゅう|ひじょう|エマージェンシー|キル|モーター停止")
_LAND = re.compile(r"着陸|着地|ランディング|降りて|降りろ|おりて|おりろ|降下して")
_HOVER = re.compile(r"止ま|止め|とま|とめ|ストップ|停止|ていし|待て|まて|ホバリング|ステイ")
_TAKEOFF = re.compile(r"離陸|テイクオフ|飛んで|飛べ|とんで|浮上")

# 回転は左右移動より先に判定する。反時計は時計より先。
_DIR_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("yaw_left", re.compile(r"反時計|左.*(回|旋|向|ターン)|ひだり.*(回|まわ|むい)")),
    ("yaw_right", re.compile(r"時計回|右.*(回|旋|向|ターン)|みぎ.*(回|まわ|むい)")),
    ("back", re.compile(r"後|うしろ|バック|下が|さが")),
    ("up", re.compile(r"上|あが|あげ|アップ")),
    ("down", re.compile(r"下|ダウン")),
    ("forward", re.compile(r"前|まえ|進|すすめ|すすんで")),
    ("left", re.compile(r"左|ひだり")),
    ("right", re.compile(r"右|みぎ")),
]

_SECONDS = re.compile(r"(\d+(?:\.\d+)?)(?:秒|びょう)(半|はん)?")
_SLOW = re.compile(r"ゆっくり|そっと|弱")
_FAST = re.compile(r"速く|早く|はやく|全速|強|一気")
_SHORT = re.compile(r"少し|すこし|ちょっと|ちょい")
_LONG = re.compile(r"たくさん|大きく|もっと|いっぱい")


def parse(text: str) -> Command | None:
    """認識テキストからコマンドを返す。該当しなければ None。"""
    t = normalize(text)
    if not t:
        return None

    if _ESTOP.search(t):
        return Command("estop")
    if _LAND.search(t):
        return Command("land")
    if _HOVER.search(t):
        return Command("hover")
    if _TAKEOFF.search(t):
        return Command("takeoff")

    direction = next((d for d, p in _DIR_PATTERNS if p.search(t)), None)
    if direction is None:
        return None

    m = _SECONDS.search(t)
    if m:
        duration = float(m.group(1)) + (0.5 if m.group(2) else 0.0)
    elif _SHORT.search(t):
        duration = SHORT_DURATION_S
    elif _LONG.search(t):
        duration = LONG_DURATION_S
    else:
        duration = DEFAULT_DURATION_S
    duration = max(0.1, min(duration, MAX_DURATION_S))

    if _SLOW.search(t):
        power = POWER_SLOW
    elif _FAST.search(t):
        power = POWER_FAST
    else:
        power = POWER_NORMAL

    return Command("move", direction, int(duration * 1000), power)


def parse_alternatives(texts: list[str]) -> tuple[str, Command] | None:
    """音声認識の候補リストから、最初に解釈できたものを返す。"""
    for text in texts:
        cmd = parse(text)
        if cmd is not None:
            return text, cmd
    return None
