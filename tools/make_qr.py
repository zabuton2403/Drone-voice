"""URL などの文字列から QR コードの PNG を作る (Python 標準ライブラリのみ)。

使い方:
    python tools/make_qr.py https://<ユーザー名>.github.io/drone-voice/
    python tools/make_qr.py <URL> -o share_qr.png --scale 12

誤り訂正レベル M、バイトモード、バージョン 1〜10 (約 200 バイトまで)。
"""
from __future__ import annotations

import argparse
import struct
import zlib

# --- 誤り訂正レベル M の表 (バージョン 1〜10) --------------------------------
# version: (ブロックあたりの誤り訂正語数, [(ブロック数, ブロックあたりのデータ語数), ...])
EC_M = {
    1: (10, [(1, 16)]),
    2: (16, [(1, 28)]),
    3: (26, [(1, 44)]),
    4: (18, [(2, 32)]),
    5: (24, [(2, 43)]),
    6: (16, [(4, 27)]),
    7: (18, [(4, 31)]),
    8: (22, [(2, 38), (2, 39)]),
    9: (22, [(3, 36), (2, 37)]),
    10: (26, [(4, 43), (1, 44)]),
}
ALIGN = {
    1: [], 2: [6, 18], 3: [6, 22], 4: [6, 26], 5: [6, 30], 6: [6, 34],
    7: [6, 22, 38], 8: [6, 24, 42], 9: [6, 26, 46], 10: [6, 28, 50],
}
ECL_M_BITS = 0b00


# --- Reed-Solomon (GF(256), 原始多項式 0x11D) ---------------------------------

def gf_mul(x: int, y: int) -> int:
    z = 0
    for i in reversed(range(8)):
        z = (z << 1) ^ ((z >> 7) * 0x11D)
        z ^= ((y >> i) & 1) * x
    return z


def rs_divisor(degree: int) -> list[int]:
    result = [0] * (degree - 1) + [1]
    root = 1
    for _ in range(degree):
        for j in range(degree):
            result[j] = gf_mul(result[j], root)
            if j + 1 < degree:
                result[j] ^= result[j + 1]
        root = gf_mul(root, 0x02)
    return result


def rs_remainder(data: list[int], divisor: list[int]) -> list[int]:
    result = [0] * len(divisor)
    for b in data:
        factor = b ^ result.pop(0)
        result.append(0)
        for i, coef in enumerate(divisor):
            result[i] ^= gf_mul(coef, factor)
    return result


# --- データ部 ---------------------------------------------------------------

def data_capacity(version: int) -> int:
    return sum(n * k for n, k in EC_M[version][1])


def encode_data(payload: bytes, version: int) -> list[int]:
    count_bits = 8 if version < 10 else 16
    bits: list[int] = []

    def put(value: int, n: int) -> None:
        bits.extend((value >> i) & 1 for i in reversed(range(n)))

    put(0b0100, 4)  # バイトモード
    put(len(payload), count_bits)
    for b in payload:
        put(b, 8)
    cap_bits = data_capacity(version) * 8
    put(0, min(4, cap_bits - len(bits)))  # 終端
    put(0, -len(bits) % 8)
    words = [int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8)]
    pad = 0xEC
    while len(words) < data_capacity(version):
        words.append(pad)
        pad ^= 0xEC ^ 0x11
    return words


def add_ec_and_interleave(words: list[int], version: int) -> list[int]:
    ec_len, groups = EC_M[version]
    divisor = rs_divisor(ec_len)
    blocks, pos = [], 0
    for n, k in groups:
        for _ in range(n):
            blocks.append(words[pos:pos + k])
            pos += k
    ecs = [rs_remainder(b, divisor) for b in blocks]
    out = []
    for i in range(max(len(b) for b in blocks)):
        out.extend(b[i] for b in blocks if i < len(b))
    for i in range(ec_len):
        out.extend(e[i] for e in ecs)
    return out


# --- 配置 -------------------------------------------------------------------

class Matrix:
    def __init__(self, version: int):
        self.version = version
        self.size = version * 4 + 17
        self.mod = [[False] * self.size for _ in range(self.size)]
        self.func = [[False] * self.size for _ in range(self.size)]

    def set_func(self, x: int, y: int, dark: bool) -> None:
        self.mod[y][x] = dark
        self.func[y][x] = True

    def draw_function_patterns(self) -> None:
        s = self.size
        for i in range(s):  # タイミングパターン
            self.set_func(6, i, i % 2 == 0)
            self.set_func(i, 6, i % 2 == 0)
        for cx, cy in ((3, 3), (s - 4, 3), (3, s - 4)):  # ファインダ + 分離帯
            for dy in range(-4, 5):
                for dx in range(-4, 5):
                    x, y = cx + dx, cy + dy
                    if 0 <= x < s and 0 <= y < s:
                        d = max(abs(dx), abs(dy))
                        self.set_func(x, y, d not in (2, 4))
        pos = ALIGN[self.version]
        last = len(pos) - 1
        for i, ay in enumerate(pos):  # アライメントパターン
            for j, ax in enumerate(pos):
                if (i, j) in ((0, 0), (0, last), (last, 0)):
                    continue
                for dy in range(-2, 3):
                    for dx in range(-2, 3):
                        self.set_func(ax + dx, ay + dy, max(abs(dx), abs(dy)) != 1)
        self.draw_format(0)  # 予約だけ (後でマスクを決めて書き直す)
        if self.version >= 7:
            rem = self.version
            for _ in range(12):
                rem = (rem << 1) ^ ((rem >> 11) * 0x1F25)
            bits = self.version << 12 | rem
            for i in range(18):
                bit = (bits >> i) & 1 == 1
                a, b = s - 11 + i % 3, i // 3
                self.set_func(a, b, bit)
                self.set_func(b, a, bit)

    def draw_format(self, mask: int) -> None:
        s = self.size
        data = ECL_M_BITS << 3 | mask
        rem = data
        for _ in range(10):
            rem = (rem << 1) ^ ((rem >> 9) * 0x537)
        bits = (data << 10 | rem) ^ 0x5412

        def bit(i: int) -> bool:
            return (bits >> i) & 1 == 1

        for i in range(6):
            self.set_func(8, i, bit(i))
        self.set_func(8, 7, bit(6))
        self.set_func(8, 8, bit(7))
        self.set_func(7, 8, bit(8))
        for i in range(9, 15):
            self.set_func(14 - i, 8, bit(i))
        for i in range(8):
            self.set_func(s - 1 - i, 8, bit(i))
        for i in range(8, 15):
            self.set_func(8, s - 15 + i, bit(i))
        self.set_func(8, s - 8, True)  # 常に黒のモジュール

    def place_data(self, codewords: list[int]) -> None:
        s, i = self.size, 0
        total = len(codewords) * 8
        right = s - 1
        while right >= 1:
            if right == 6:
                right = 5
            upward = ((right + 1) & 2) == 0
            for vert in range(s):
                y = s - 1 - vert if upward else vert
                for j in range(2):
                    x = right - j
                    if not self.func[y][x] and i < total:
                        self.mod[y][x] = (codewords[i >> 3] >> (7 - (i & 7))) & 1 == 1
                        i += 1
            right -= 2

    def apply_mask(self, mask: int) -> None:
        f = [
            lambda x, y: (x + y) % 2 == 0,
            lambda x, y: y % 2 == 0,
            lambda x, y: x % 3 == 0,
            lambda x, y: (x + y) % 3 == 0,
            lambda x, y: (x // 3 + y // 2) % 2 == 0,
            lambda x, y: x * y % 2 + x * y % 3 == 0,
            lambda x, y: (x * y % 2 + x * y % 3) % 2 == 0,
            lambda x, y: ((x + y) % 2 + x * y % 3) % 2 == 0,
        ][mask]
        for y in range(self.size):
            for x in range(self.size):
                if not self.func[y][x] and f(x, y):
                    self.mod[y][x] = not self.mod[y][x]

    def penalty(self) -> int:
        s, m, score = self.size, self.mod, 0
        lines = [row for row in m] + [[m[y][x] for y in range(s)] for x in range(s)]
        finder_like = ([True, False, True, True, True, False, True, False, False, False, False],
                       [False, False, False, False, True, False, True, True, True, False, True])
        for line in lines:
            run = 1
            for k in range(1, s + 1):
                if k < s and line[k] == line[k - 1]:
                    run += 1
                else:
                    if run >= 5:
                        score += run - 2
                    run = 1
            for k in range(s - 10):
                if tuple(line[k:k + 11]) in map(tuple, finder_like):
                    score += 40
        for y in range(s - 1):
            for x in range(s - 1):
                if m[y][x] == m[y][x + 1] == m[y + 1][x] == m[y + 1][x + 1]:
                    score += 3
        dark = sum(map(sum, m))
        total = s * s
        score += abs(dark * 20 - total * 10) // total * 10  # 黒の割合が 50% から離れるほど減点
        return score


def make_qr(text: str) -> Matrix:
    payload = text.encode("utf-8")
    for version in EC_M:
        header_bits = 4 + (8 if version < 10 else 16)
        if header_bits + len(payload) * 8 <= data_capacity(version) * 8:
            break
    else:
        raise ValueError("長すぎます (約 200 バイトまで)")
    codewords = add_ec_and_interleave(encode_data(payload, version), version)

    best, best_score = None, None
    for mask in range(8):
        q = Matrix(version)
        q.draw_function_patterns()
        q.place_data(codewords)
        q.apply_mask(mask)
        q.draw_format(mask)
        score = q.penalty()
        if best_score is None or score < best_score:
            best, best_score = q, score
    return best


def write_png(q: Matrix, path: str, scale: int = 12, border: int = 4) -> None:
    n = (q.size + border * 2) * scale
    rows = []
    for py in range(n):
        y = py // scale - border
        row = bytearray([0])  # フィルタなし
        for px in range(n):
            x = px // scale - border
            dark = 0 <= x < q.size and 0 <= y < q.size and q.mod[y][x]
            row.append(0 if dark else 255)
        rows.append(bytes(row))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 0, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(b"".join(rows), 9))
           + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main() -> None:
    ap = argparse.ArgumentParser(description="QR コードの PNG を作る")
    ap.add_argument("text", help="QR コードにする URL など")
    ap.add_argument("-o", "--output", default="share_qr.png")
    ap.add_argument("--scale", type=int, default=12, help="1 マスのピクセル数")
    args = ap.parse_args()
    q = make_qr(args.text)
    write_png(q, args.output, args.scale)
    print(f"{args.output} を作りました (バージョン {q.version}, {q.size}x{q.size})")


if __name__ == "__main__":
    main()
