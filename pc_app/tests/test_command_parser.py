import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from command_parser import Command, normalize, parse, parse_alternatives  # noqa: E402


def move(direction, ms=1000, power=35):
    return Command("move", direction, ms, power)


class NormalizeTest(unittest.TestCase):
    def test_kanji_numbers(self):
        self.assertEqual(normalize("三秒"), "3秒")
        self.assertEqual(normalize("十二"), "12")
        self.assertEqual(normalize("二十"), "20")

    def test_fullwidth_and_spaces(self):
        self.assertEqual(normalize("前 に ２ 秒"), "前に2秒")


class ParseTest(unittest.TestCase):
    def check(self, text, expected):
        self.assertEqual(parse(text), expected, text)

    def test_basic_actions(self):
        self.check("離陸", Command("takeoff"))
        self.check("テイクオフ", Command("takeoff"))
        self.check("着陸して", Command("land"))
        self.check("降りて", Command("land"))
        self.check("止まれ", Command("hover"))
        self.check("ストップ", Command("hover"))
        self.check("ホバリング", Command("hover"))

    def test_emergency_has_priority(self):
        self.check("緊急停止", Command("estop"))
        self.check("非常停止して", Command("estop"))
        # 音声認識がひらがなで返したとき (画面の例も ひらがな)
        self.check("きんきゅう ていし", Command("estop"))
        self.check("ひじょうていし", Command("estop"))
        self.check("ていし", Command("hover"))

    def test_hiragana_seconds(self):
        self.check("ゆっくり まえに 3びょう", move("forward", 3000, 20))
        self.check("みぎに 1びょうはん", move("right", 1500))

    def test_directions(self):
        self.check("前に進んで", move("forward"))
        self.check("後ろ", move("back"))
        self.check("下がって", move("back"))
        self.check("右", move("right"))
        self.check("左に移動", move("left"))
        self.check("上昇", move("up"))
        self.check("上がって", move("up"))
        self.check("下降", move("down"))
        self.check("高度を下げて", move("down"))

    def test_rotation_before_lateral(self):
        self.check("右に回転", move("yaw_right"))
        self.check("左に回って", move("yaw_left"))
        self.check("左を向いて", move("yaw_left"))
        self.check("時計回り", move("yaw_right"))
        self.check("反時計回り", move("yaw_left"))

    def test_duration_and_power(self):
        self.check("前に2秒", move("forward", 2000))
        self.check("前に 三 秒", move("forward", 3000))
        self.check("右に1秒半", move("right", 1500))
        self.check("後ろに0.5秒", move("back", 500))
        self.check("少し左", move("left", 500))
        self.check("たくさん上昇", move("up", 2000))
        self.check("前に十秒", move("forward", 5000))  # 上限 5秒
        self.check("ゆっくり前", move("forward", power=20))
        self.check("速く右に回転", move("yaw_right", power=60))

    def test_no_command(self):
        self.assertIsNone(parse(""))
        self.assertIsNone(parse("こんにちは"))
        self.assertIsNone(parse("今日はいい天気"))

    def test_alternatives(self):
        self.assertEqual(parse_alternatives(["こんにちは", "離陸"]), ("離陸", Command("takeoff")))
        self.assertIsNone(parse_alternatives(["あいうえお"]))

    def test_wire_format(self):
        self.assertEqual(Command("takeoff").to_wire(), "TAKEOFF")
        self.assertEqual(move("forward", 2000, 35).to_wire(), "MOVE forward 2000 35")


if __name__ == "__main__":
    unittest.main()
