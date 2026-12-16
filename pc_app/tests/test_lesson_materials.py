"""授業用資料 (lesson/) がプログラムと食い違っていないかを確かめる。

失敗したら、プログラムの値か規則が変わったということ。
lesson/teacher_guide.md・lesson/worksheet.html・lesson/data/voice_phrases.csv を直すこと。
"""
import csv
import json
import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "pc_app"))

import command_parser  # noqa: E402

LESSON = ROOT / "lesson"
CSV_PATH = LESSON / "data" / "voice_phrases.csv"
GUIDE = LESSON / "teacher_guide.md"
WORKSHEET = LESSON / "worksheet.html"
FIRMWARE = ROOT / "esp32" / "drone_voice_esp32c3" / "drone_voice_esp32c3.ino"
APP_JS = ROOT / "pc_app" / "static" / "app.js"
PARSER_JS = ROOT / "pc_app" / "static" / "command_parser.js"
DRONE_LINK = ROOT / "pc_app" / "drone_link.py"


def phrases():
    with CSV_PATH.open(encoding="utf-8-sig", newline="") as f:
        return list(csv.DictReader(f))


def firmware_consts():
    text = FIRMWARE.read_text(encoding="utf-8")
    consts = {}
    for name, value in re.findall(r"^const\s+[\w\s\*]+?\s(\w+)(?:\[\d*\])?\s*=\s*([^;]+);", text, re.M):
        consts[name] = value.strip()
    return consts


def num(s):
    return float(s.rstrip("fF"))


class PhraseAnswersTest(unittest.TestCase):
    """ことばクイズの答え (CSV) が、解析プログラムの結果と同じか。"""

    def test_python_parser(self):
        for row in phrases():
            cmd = command_parser.parse(row["phrase"])
            got = cmd.to_wire() if cmd else "NONE"
            self.assertEqual(got, row["expected"], f'{row["id"]} 「{row["phrase"]}」')

    @unittest.skipUnless(shutil.which("node"), "node がないのでブラウザ版は確かめない")
    def test_browser_parser(self):
        script = (
            "const P = require(process.argv[1]);"
            "const rows = JSON.parse(require('fs').readFileSync(0, 'utf8'));"
            "console.log(JSON.stringify(rows.map(t => { const c = P.parse(t); return c ? P.toWire(c) : 'NONE'; })));"
        )
        rows = phrases()
        out = subprocess.run(
            ["node", "-e", script, str(PARSER_JS)],
            input=json.dumps([r["phrase"] for r in rows]),
            capture_output=True, text=True, encoding="utf-8", check=True,
        ).stdout
        for row, got in zip(rows, json.loads(out)):
            self.assertEqual(got, row["expected"], f'{row["id"]} 「{row["phrase"]}」 (ブラウザ版)')


class AppHintsTest(unittest.TestCase):
    """操作画面に「こんなふうに いってみよう」と出している言葉が、ちゃんと命令になるか。"""

    def test_hint_phrases_are_understood(self):
        hints = []
        for page in sorted((ROOT / "pc_app" / "static").glob("*.html")):
            html = page.read_text(encoding="utf-8")
            # 例の一覧は <b>「…」</b>、吹き出しは「…」って / 「…」と
            parts = re.findall(r"<b>((?:「[^」<]+」)+)</b>", html)
            parts += re.findall(r"(「[^」<]+」)(?:って|と言)", html)
            for part in parts:
                hints += [(page.name, t) for t in re.findall(r"「([^」]+)」", part)]
        self.assertTrue(hints, "画面に例の言葉が見つからない")
        for page, text in hints:
            self.assertIsNotNone(command_parser.parse(text), f"{page} の例「{text}」が命令にならない")


class WorksheetAndGuideTest(unittest.TestCase):
    """ワークシート・手引きの答えの表が CSV と同じか。"""

    def test_worksheet_has_quiz_phrases(self):
        html = WORKSHEET.read_text(encoding="utf-8")
        quiz = [r for r in phrases() if r["worksheet"] == "1"]
        cells = re.findall(r'<td class="w">([^<]+)</td>', html)
        self.assertEqual(cells, [r["phrase"] for r in quiz], "ワークシート 2 ページの言葉と順番")

    def test_guide_answer_table(self):
        guide = GUIDE.read_text(encoding="utf-8")
        rows = {}
        for n, phrase, wire in re.findall(r"^\| (\d+) \| ([^|]+?) \| (`[^`]+`|\(なし\)) \|", guide, re.M):
            rows[int(n)] = (phrase, wire.strip("`") if wire != "(なし)" else "NONE")
        quiz = [r for r in phrases() if r["worksheet"] == "1"]
        self.assertEqual(len(rows), len(quiz), "手引きの答えの表の行数")
        for i, r in enumerate(quiz, 1):
            self.assertEqual(rows[i], (r["phrase"], r["expected"]), f"手引きの答え #{i}")


class NumbersTest(unittest.TestCase):
    """手引き「4.4」「5.4」「7.1」「7.2」の数値がプログラムの値と同じか。"""

    @classmethod
    def setUpClass(cls):
        cls.fw = firmware_consts()

    def fw_num(self, name):
        self.assertIn(name, self.fw, f"ファームウェアに {name} がない")
        return num(self.fw[name])

    def test_firmware_values(self):
        expected = {
            "CONTROL_INTERVAL_US": 4000,   # 1 秒に 250 回
            "LINK_TIMEOUT_MS": 1500,       # 1.5 秒途切れたら自動着陸
            "MAX_MOVE_MS": 5000,           # 移動は最大 5 秒
            "MAX_POWER_PERCENT": 70,
            "MAX_DEFLECTION": 250,
            "MAX_ANGLE_DEG": 30,
            "MAX_YAW_RATE": 180,
            "LEVEL_MAX_DEG": 45,           # 45 度より傾いて置くと離陸しない
            "CRASH_ANGLE_DEG": 60,         # 60 度でモーター停止
            "HOVER_PERCENT_DEFAULT": 50,
            "TAKEOFF_EXTRA": 150,          # +15%
            "LAND_LESS": 120,              # -12%
            "ARM_DELAY_MS": 1500,
            "TAKEOFF_RAMP_MS": 1000,
            "TAKEOFF_CLIMB_MS": 1500,
            "LAND_DESCEND_MS": 5000,
            "LAND_SETTLE_MS": 1000,
            "MOTOR_TEST_MAX_PERCENT": 30,
            "MOTOR_TEST_MS": 2000,
        }
        for name, value in expected.items():
            self.assertEqual(self.fw_num(name), value, name)

    def test_propeller_directions(self):
        # 手引き 3.4: M1・M3 が時計回り、M2・M4 が反時計回り
        self.assertEqual(self.fw["MOTOR_CW"].replace(" ", ""), "{true,false,true,false}")

    def test_parser_values(self):
        p = command_parser
        self.assertEqual((p.DEFAULT_DURATION_S, p.SHORT_DURATION_S, p.LONG_DURATION_S, p.MAX_DURATION_S),
                         (1.0, 0.5, 2.0, 5.0))
        self.assertEqual((p.POWER_SLOW, p.POWER_NORMAL, p.POWER_FAST), (20, 35, 60))

    def test_heartbeat(self):
        self.assertRegex(APP_JS.read_text(encoding="utf-8"), r"const BLE_HEARTBEAT_MS = 200;")
        self.assertRegex(DRONE_LINK.read_text(encoding="utf-8"), r"HEARTBEAT_INTERVAL_S = 0\.2\b")

    def test_takeoff_and_landing_times(self):
        takeoff = self.fw_num("ARM_DELAY_MS") + self.fw_num("TAKEOFF_RAMP_MS") + self.fw_num("TAKEOFF_CLIMB_MS")
        self.assertEqual(takeoff, 4000)  # 「約 4 秒でホバリング」

    def deflection(self, power):
        # ファームウェアと同じ整数の計算: (int32_t)MAX_DEFLECTION * power / 100
        return int(self.fw_num("MAX_DEFLECTION")) * power // 100

    def yaw_rate(self, power):
        return self.deflection(power) / 500 * self.fw_num("MAX_YAW_RATE")

    def tilt(self, power):
        return self.deflection(power) / 500 * self.fw_num("MAX_ANGLE_DEG")

    def test_turn_rates(self):
        p = command_parser
        self.assertEqual(round(self.yaw_rate(p.POWER_NORMAL)), 31)   # 約 31 度/秒
        self.assertEqual(round(self.yaw_rate(p.POWER_SLOW)), 18)     # 約 18 度/秒
        self.assertEqual(round(self.yaw_rate(p.POWER_FAST)), 54)     # 約 54 度/秒
        self.assertEqual(round(90 / round(self.yaw_rate(p.POWER_NORMAL))), 3)  # 90 度は約 3 秒
        self.assertEqual(round(self.yaw_rate(p.POWER_NORMAL) * 3), 94)        # 3 秒で約 94 度
        self.assertEqual(round(90 / self.yaw_rate(p.POWER_SLOW)), 5)
        self.assertAlmostEqual(90 / self.yaw_rate(p.POWER_FAST), 1.7, places=1)

    def test_tilt_angles(self):
        p = command_parser
        self.assertEqual(round(self.tilt(p.POWER_NORMAL)), 5)                     # 35% で約 5 度
        self.assertEqual(round(self.tilt(int(self.fw_num("MAX_POWER_PERCENT")))), 10)  # 70% で約 10 度
        self.assertAlmostEqual(self.deflection(p.POWER_NORMAL) / 10, 8.7)         # 上下は約 +8.7%


if __name__ == "__main__":
    unittest.main()
