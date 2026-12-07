"""ESP32 との UDP 通信。

送信: "<seq> <COMMAND> [args...]"   例: "12 MOVE forward 1000 35"
受信: "ACK <seq> <COMMAND>" / "NAK <seq> <理由>" / "STATE <状態> thr=.. ..." / "HELLO <名前>"

ハートビート("HB")を定期送信し、途絶えると ESP32 側で自動着陸する。
"""
from __future__ import annotations

import socket
import threading
import time
from collections import deque

HEARTBEAT_INTERVAL_S = 0.2
DISCOVER_INTERVAL_S = 2.0
LINK_TIMEOUT_S = 2.0

NAK_REASONS = {
    "already_flying": "すでに飛行中です",
    "not_flying": "飛行していません",
    "not_hovering": "ホバリング中のみ移動できます (先に離陸してください)",
    "bad_args": "引数が不正です",
    "bad_direction": "方向が不正です",
    "unknown_command": "未知のコマンドです",
    "no_imu": "IMU が見つからないため離陸できません (配線を確認)",
}


def _local_ipv4_addresses() -> list[str]:
    try:
        infos = socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)
    except OSError:
        return []
    ips = {info[4][0] for info in infos}
    return sorted(ip for ip in ips if not ip.startswith(("127.", "169.254.")))


class DroneLink:
    def __init__(self, esp_ip: str | None, port: int = 4210):
        self.port = port
        self.esp_ip = esp_ip  # None の場合はブロードキャストで探索
        # 自動探索モードでは、リンクが切れたら探索し直す
        # (ESP32 の再起動や WiFi 再接続で IP が変わることがあるため)
        self.auto_discover = esp_ip is None
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        self.sock.bind(("0.0.0.0", 0))
        self.sock.settimeout(0.2)

        self._lock = threading.Lock()
        self._seq = 0
        self._running = False
        self.heartbeat_enabled = threading.Event()

        self.last_rx = 0.0
        self.drone_state = "UNKNOWN"
        self.drone_info = ""
        self.log: deque[str] = deque(maxlen=200)
        self._log_counter = 0

    # --- 公開 API ---------------------------------------------------------

    def start(self) -> None:
        self._running = True
        threading.Thread(target=self._rx_loop, daemon=True).start()
        threading.Thread(target=self._tx_loop, daemon=True).start()

    def stop(self) -> None:
        self._running = False

    @property
    def connected(self) -> bool:
        return time.monotonic() - self.last_rx < LINK_TIMEOUT_S

    def send(self, wire: str) -> int | None:
        """コマンドを送信し、シーケンス番号を返す。ESP32 未発見なら None。"""
        if self.esp_ip is None:
            self.add_log("ESP32 が見つかっていないため送信できません")
            return None
        with self._lock:
            self._seq += 1
            seq = self._seq
        repeat = 3 if wire == "ESTOP" else 1  # 緊急停止はパケットロス対策で多重送信
        for _ in range(repeat):
            self._sendto(f"{seq} {wire}")
        self.add_log(f"→ {wire}")
        return seq

    def add_log(self, line: str) -> None:
        with self._lock:
            self._log_counter += 1
            self.log.append(f"{self._log_counter}\t{time.strftime('%H:%M:%S')} {line}")

    def logs_since(self, n: int) -> list[str]:
        with self._lock:
            return [l for l in self.log if int(l.split("\t", 1)[0]) > n]

    # --- 内部 -------------------------------------------------------------

    def _sendto(self, msg: str) -> None:
        try:
            self.sock.sendto(msg.encode(), (self.esp_ip, self.port))
        except OSError as e:
            self.add_log(f"送信エラー: {e}")

    def _discover(self) -> None:
        # 255.255.255.255 は複数の WiFi アダプタがあると別のアダプタに出ていくことがあるので、
        # 自分の IP と同じ /24 の全アドレスにも直接送る (iPhone テザリング 172.20.10.x 等)
        targets = ["255.255.255.255"]
        for ip in _local_ipv4_addresses():
            prefix = ip.rsplit(".", 1)[0]
            targets += [f"{prefix}.{i}" for i in range(1, 255) if f"{prefix}.{i}" != ip]
        for target in targets:
            try:
                self.sock.sendto(b"DISCOVER", (target, self.port))
            except OSError:
                pass

    def _tx_loop(self) -> None:
        last_discover = 0.0
        while self._running:
            now = time.monotonic()
            searching = self.esp_ip is None or (self.auto_discover and not self.connected)
            if searching:
                if now - last_discover > DISCOVER_INTERVAL_S:
                    last_discover = now
                    self._discover()
            if self.esp_ip is not None and self.heartbeat_enabled.is_set():
                self._sendto("0 HB")
            time.sleep(HEARTBEAT_INTERVAL_S)

    def _rx_loop(self) -> None:
        while self._running:
            try:
                data, addr = self.sock.recvfrom(512)
            except (socket.timeout, ConnectionResetError):
                continue
            except OSError:
                time.sleep(0.1)
                continue
            msg = data.decode(errors="replace").strip()
            # 自動探索ではエミュレータを無視する (実機と取り違えないように)
            if (self.auto_discover and msg.startswith("HELLO") and "emulator" not in msg
                    and addr[0] != self.esp_ip and (self.esp_ip is None or not self.connected)):
                self.esp_ip = addr[0]
                self.add_log(f"ESP32 を発見: {addr[0]}")
            if addr[0] != self.esp_ip:
                continue
            self.last_rx = time.monotonic()
            self._handle(msg)

    def _handle(self, msg: str) -> None:
        kind, _, rest = msg.partition(" ")
        if kind == "STATE":
            state, _, info = rest.partition(" ")
            if state != self.drone_state:
                self.add_log(f"状態: {self.drone_state} → {state}")
            self.drone_state, self.drone_info = state, info
        elif kind == "ACK":
            pass
        elif kind == "NAK":
            _seq, _, rest = rest.partition(" ")
            cmd, _, reason = rest.partition(" ")
            self.add_log(f"← {cmd} 拒否: {NAK_REASONS.get(reason, reason)}")
        elif kind != "HELLO":
            self.add_log(f"← {msg}")
