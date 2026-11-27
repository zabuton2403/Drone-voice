"""ESP32 ファームウェアの簡易エミュレータ (実機なしで PC アプリを試すため)。

    python tools/esp32_emulator.py
    python pc_app/server.py --esp-ip 127.0.0.1

プロトコルと状態遷移は esp32/drone_voice_esp32c3/drone_voice_esp32c3.ino と同じ。
"""
from __future__ import annotations

import socket
import time

PORT = 4210
ARM_DELAY, TAKEOFF_TIME, LAND_TIME = 1.5, 2.5, 6.0
LINK_TIMEOUT = 1.5
HOVER_THR, MAX_DEFLECTION, MAX_POWER = 1500, 250, 70

state, state_start = "DISARMED", time.monotonic()
move_end, move_axis, move_delta = 0.0, "", 0
last_packet, remote = 0.0, None


def set_state(s: str) -> None:
    global state, state_start
    if s != state:
        print(f"[STATE] {state} -> {s}")
    state, state_start = s, time.monotonic()


def handle(cmd: str, args: list[str]) -> str | None:
    global move_end, move_axis, move_delta
    if cmd == "HB":
        return None
    if cmd == "ESTOP":
        set_state("DISARMED")
        return None
    if cmd == "TAKEOFF":
        if state != "DISARMED":
            return "already_flying"
        set_state("ARMING")
        return None
    if cmd == "LAND":
        if state == "DISARMED":
            return "not_flying"
        set_state("DISARMED" if state == "ARMING" else "LANDING")
        return None
    if cmd == "HOVER":
        if state == "MOVING":
            set_state("HOVERING")
        return None
    if cmd == "MOVE":
        if state not in ("HOVERING", "MOVING"):
            return "not_hovering"
        try:
            direction, duration, power = args[0], int(args[1]), int(args[2])
        except (IndexError, ValueError):
            return "bad_args"
        axes = {"forward": ("pitch", 1), "back": ("pitch", -1), "right": ("roll", 1),
                "left": ("roll", -1), "up": ("thr", 1), "down": ("thr", -1),
                "yaw_right": ("yaw", 1), "yaw_left": ("yaw", -1)}
        if direction not in axes:
            return "bad_direction"
        move_axis, sign = axes[direction]
        move_delta = sign * MAX_DEFLECTION * min(power, MAX_POWER) // 100
        move_end = time.monotonic() + min(duration, 5000) / 1000
        set_state("MOVING")
        return None
    return "unknown_command"


def tick() -> dict[str, int]:
    now = time.monotonic()
    t = now - state_start
    if state == "ARMING" and now - last_packet > LINK_TIMEOUT:
        print("[FAILSAFE] リンク断 -> アーム中止")
        set_state("DISARMED")
    if state in ("TAKING_OFF", "HOVERING", "MOVING") and now - last_packet > LINK_TIMEOUT:
        print("[FAILSAFE] リンク断 -> 着陸")
        set_state("LANDING")
    rc = {"thr": 1000, "roll": 1500, "pitch": 1500, "yaw": 1500, "arm": 0}
    if state == "ARMING":
        rc["arm"] = 1
        if t >= ARM_DELAY:
            set_state("TAKING_OFF")
    elif state == "TAKING_OFF":
        rc.update(arm=1, thr=1650)
        if t >= TAKEOFF_TIME:
            set_state("HOVERING")
    elif state in ("HOVERING", "MOVING"):
        rc.update(arm=1, thr=HOVER_THR)
        if state == "MOVING":
            if now >= move_end:
                set_state("HOVERING")
            else:
                rc[move_axis] += move_delta
    elif state == "LANDING":
        rc.update(arm=1, thr=1380)
        if t >= LAND_TIME:
            set_state("DISARMED")
    return rc


def main() -> None:
    global last_packet, remote
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", PORT))
    sock.settimeout(0.02)
    print(f"ESP32 エミュレータ: UDP {PORT} で待機中 (Ctrl+C で終了)")
    last_state_sent = 0.0
    rc = tick()
    while True:
        try:
            data, addr = sock.recvfrom(256)
            msg = data.decode(errors="replace").strip()
            if msg.startswith("DISCOVER"):
                sock.sendto(b"HELLO drone_voice_emulator", addr)
            else:
                remote, last_packet = addr, time.monotonic()
                parts = msg.split()
                if len(parts) >= 2:
                    seq, cmd, args = parts[0], parts[1], parts[2:]
                    err = handle(cmd, args)
                    if cmd != "HB":
                        print(f"[CMD] {cmd} {' '.join(args)} -> {err or 'OK'}")
                        reply = f"NAK {seq} {cmd} {err}" if err else f"ACK {seq} {cmd}"
                        sock.sendto(reply.encode(), addr)
        except (socket.timeout, ConnectionResetError):
            pass

        rc = tick()
        now = time.monotonic()
        if remote and now - last_state_sent >= 0.25:
            last_state_sent = now
            line = (f"STATE {state} thr={rc['thr']} roll={rc['roll']} "
                    f"pitch={rc['pitch']} yaw={rc['yaw']} arm={rc['arm']}")
            sock.sendto(line.encode(), remote)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
