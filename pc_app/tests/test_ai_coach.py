"""AI コーチ (ai_coach.py) のテスト。Claude の API は呼ばず、偽のクライアントで確かめる。"""
import os
import sys
import types
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

import ai_coach  # noqa: E402


class _Block:
    def __init__(self, **kw):
        self.__dict__.update(kw)

    def model_dump(self, mode=None, by_alias=False, exclude_none=False):
        return dict(self.__dict__)


class _FakeClient:
    """受け取った引数を覚えて、決まった返事を返す。"""

    def __init__(self, stop_reason="end_turn", text="プロペラは 4 つとも回っている?"):
        self.calls = []
        self.stop_reason = stop_reason
        self.text = text
        self.beta = types.SimpleNamespace(messages=types.SimpleNamespace(create=self._create))

    def _create(self, **kw):
        self.calls.append(kw)
        content = [_Block(type="thinking", thinking="", signature="sig")]
        if self.text:
            content.append(_Block(type="text", text=self.text))
        return types.SimpleNamespace(content=content, stop_reason=self.stop_reason)


def _fake_anthropic_module():
    m = types.ModuleType("anthropic")
    for name in ("APIError", "APIStatusError", "AuthenticationError", "PermissionDeniedError",
                 "RateLimitError", "BadRequestError", "APIConnectionError"):
        setattr(m, name, type(name, (Exception,), {}))
    return m


def user(text):
    return {"role": "user", "content": [{"type": "text", "text": text}]}


class ValidateTest(unittest.TestCase):
    def test_ok(self):
        ai_coach._validate(1, [user("とばない")])
        ai_coach._validate(4, [user("a"), {"role": "assistant", "content": []}, user("b")])

    def test_bad_level(self):
        with self.assertRaises(ai_coach.CoachError):
            ai_coach._validate(5, [user("a")])

    def test_must_alternate_and_start_with_user(self):
        for msgs in ([], [{"role": "assistant", "content": "x"}], [user("a"), user("b")]):
            with self.assertRaises(ai_coach.CoachError):
                ai_coach._validate(1, msgs)

    def test_too_long(self):
        msgs = [user("a"), {"role": "assistant", "content": "b"}] * 41 + [user("c")]
        with self.assertRaises(ai_coach.CoachError):
            ai_coach._validate(1, msgs)
        with self.assertRaises(ai_coach.CoachError):
            ai_coach._validate(1, [user("あ" * 6000)])


class PromptTest(unittest.TestCase):
    def test_each_level_has_its_own_style_and_shared_rules(self):
        texts = {lv: ai_coach.system_prompt(lv)[0]["text"] for lv in ai_coach.LEVELS}
        self.assertEqual(len(set(texts.values())), 4)
        for t in texts.values():
            self.assertIn("答えを教えないための約束", t)
            self.assertIn("安全がいちばん", t)
            self.assertIn("no_imu", t)

    def test_prompt_is_stable_for_caching(self):
        self.assertEqual(ai_coach.system_prompt(2), ai_coach.system_prompt(2))


class ChatTest(unittest.TestCase):
    def setUp(self):
        self._saved = (ai_coach._client, sys.modules.get("anthropic"))
        sys.modules["anthropic"] = _fake_anthropic_module()

    def tearDown(self):
        ai_coach._client = self._saved[0]
        if self._saved[1] is None:
            sys.modules.pop("anthropic", None)
        else:
            sys.modules["anthropic"] = self._saved[1]

    def test_reply_and_history_blocks(self):
        ai_coach._client = fake = _FakeClient()
        out = ai_coach.chat(3, [user("離陸しない")])
        self.assertEqual(out["reply"], "プロペラは 4 つとも回っている?")
        # thinking ブロックも含めて返し、次の質問でそのまま送り返してもらう
        self.assertEqual(out["assistant_content"][0]["type"], "thinking")
        call = fake.calls[0]
        self.assertEqual(call["model"], ai_coach.MODEL)
        self.assertEqual(call["system"], ai_coach.system_prompt(3))
        self.assertEqual(call["messages"], [user("離陸しない")])

    def test_refusal_and_empty(self):
        ai_coach._client = _FakeClient(stop_reason="refusal", text="")
        self.assertIn("せんせい", ai_coach.chat(1, [user("x")])["reply"])
        ai_coach._client = _FakeClient(text="")
        self.assertTrue(ai_coach.chat(1, [user("x")])["reply"])


if __name__ == "__main__":
    unittest.main()
