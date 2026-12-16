"""音声ドローン操作アプリ (PC 側)。

WiFi:      ブラウザ (Web Speech API で音声認識) ⇄ このサーバ ⇄ UDP ⇄ ESP32 ⇄ フライトコントローラ
Bluetooth: ブラウザ ⇄ (Web Bluetooth) ⇄ ESP32 ⇄ フライトコントローラ
           (このサーバは日本語の解析だけを行う。ESP32 への送信はブラウザが直接行う)

使い方:
    python server.py                    # ESP32 を自動探索
    python server.py --esp-ip 192.168.4.1
    python server.py --esp-ip 127.0.0.1 # tools/esp32_emulator.py で試験
"""
from __future__ import annotations

import argparse
import json
import threading
import time
import webbrowser
from dataclasses import asdict
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

import ai_coach
import command_parser
from command_parser import Command
from drone_link import DroneLink

STATIC_DIR = Path(__file__).parent / "static"
CONTENT_TYPES = {".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".svg": "image/svg+xml"}

# ブラウザからのポーリングがこの秒数途絶えたらハートビートを止める
# → ESP32 がリンク断を検知して自動着陸する
BROWSER_TIMEOUT_S = 3.0

link: DroneLink
last_browser_poll = 0.0


def command_from_json(body: dict) -> Command:
    action = body.get("action")
    if action in ("takeoff", "land", "hover", "estop"):
        return Command(action)
    if action == "move":
        direction = body.get("direction")
        if direction not in command_parser.DIRECTIONS:
            raise ValueError(f"不正な方向: {direction}")
        duration = int(body.get("duration_ms", command_parser.DEFAULT_DURATION_S * 1000))
        power = int(body.get("power", command_parser.POWER_NORMAL))
        duration = max(100, min(duration, int(command_parser.MAX_DURATION_S * 1000)))
        power = max(0, min(power, 100))
        return Command("move", direction, duration, power)
    raise ValueError(f"不正なアクション: {action}")


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):  # アクセスログは出さない
        pass

    def _json(self, obj: dict, status: int = 200) -> None:
        data = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _body(self) -> dict:
        length = int(self.headers.get("Content-Length", 0))
        return json.loads(self.rfile.read(length) or b"{}")

    def do_GET(self):
        global last_browser_poll
        url = urlparse(self.path)
        if url.path == "/api/status":
            last_browser_poll = time.monotonic()
            since = int(parse_qs(url.query).get("log", ["0"])[0])
            self._json({
                "connected": link.connected,
                "esp_ip": link.esp_ip,
                "state": link.drone_state if link.connected else "NO_LINK",
                "info": link.drone_info,
                "logs": link.logs_since(since),
            })
            return
        if url.path == "/api/ai/status":
            self._json(ai_coach.status())
            return

        name = "index.html" if url.path == "/" else url.path.lstrip("/")
        path = (STATIC_DIR / name).resolve()
        if path.parent != STATIC_DIR.resolve() or not path.is_file():
            self.send_error(404)
            return
        data = path.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", CONTENT_TYPES.get(path.suffix, "application/octet-stream") + "; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _ai_chat(self) -> None:
        # AI コーチへの相談 (時間がかかるので、ドローンの操作とは別のスレッドで処理される)
        try:
            body = self._body()
            result = ai_coach.chat(int(body.get("level", 1)), body.get("messages"))
        except (ValueError, TypeError, json.JSONDecodeError):
            self._json({"error": "リクエストが不正です"}, 400)
            return
        except ai_coach.CoachError as e:
            self._json({"error": str(e)}, e.status)
            return
        self._json(result)

    def do_POST(self):
        if self.path == "/api/ai/chat":
            self._ai_chat()
            return
        try:
            body = self._body()
            if self.path == "/api/voice":
                texts = [t for t in body.get("alternatives", []) if isinstance(t, str)]
                result = command_parser.parse_alternatives(texts)
                if result is None:
                    link.add_log(f"🎤 「{texts[0] if texts else ''}」→ コマンドなし")
                    self._json({"matched": False})
                    return
                text, cmd = result
                link.add_log(f"🎤 「{text}」→ {cmd.describe()}")
            elif self.path == "/api/cmd":
                cmd = command_from_json(body)
            else:
                self.send_error(404)
                return
        except (ValueError, json.JSONDecodeError) as e:
            self._json({"error": str(e)}, 400)
            return

        # dry_run: 解析だけして送らない (ブラウザが Bluetooth で直接 ESP32 に送るとき)
        if body.get("dry_run"):
            sent = False
        else:
            sent = link.send(cmd.to_wire()) is not None
        self._json({"matched": True, "command": cmd.describe(), "sent": sent,
                    "cmd": asdict(cmd), "wire": cmd.to_wire()})


def browser_watchdog() -> None:
    while True:
        alive = time.monotonic() - last_browser_poll < BROWSER_TIMEOUT_S
        if alive and not link.heartbeat_enabled.is_set():
            link.heartbeat_enabled.set()
        elif not alive and link.heartbeat_enabled.is_set():
            link.heartbeat_enabled.clear()
            link.add_log("ブラウザ応答なし: ハートビート停止 (ESP32 は自動着陸します)")
        time.sleep(0.5)


def main() -> None:
    global link
    ap = argparse.ArgumentParser(description="音声ドローン操作アプリ")
    ap.add_argument("--esp-ip", help="ESP32 の IP (省略時はブロードキャストで自動探索)")
    ap.add_argument("--udp-port", type=int, default=4210)
    ap.add_argument("--http-port", type=int, default=8000)
    ap.add_argument("--no-browser", action="store_true", help="ブラウザを自動で開かない")
    args = ap.parse_args()

    link = DroneLink(args.esp_ip, args.udp_port)
    link.start()
    threading.Thread(target=browser_watchdog, daemon=True).start()

    # 127.0.0.1 のみで待ち受け (同じ LAN の他人から操作されないように)
    # Windows では reuse を許すと同じポートで多重起動でき、古いアプリに繋がってしまうので禁止する
    ThreadingHTTPServer.allow_reuse_address = False
    try:
        server = ThreadingHTTPServer(("127.0.0.1", args.http_port), Handler)
    except OSError:
        print(f"[エラー] ポート {args.http_port} は使用中です。アプリが既に起動していないか確認し、")
        print("        古い黒いウィンドウをすべて閉じてから起動し直してください。")
        link.stop()
        return
    url = f"http://localhost:{args.http_port}/"
    print(f"起動しました: {url}  (Ctrl+C で終了)")
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n終了します。")
    finally:
        link.stop()


if __name__ == "__main__":
    main()
