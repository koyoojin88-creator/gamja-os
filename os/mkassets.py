#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""글자 그림(font.bin)과 앱 아이콘, 로고를 만든다. Pillow 가 필요하다(가변 글꼴을 쓰므로 FreeType 이 든 판).

  python3 mkassets.py <결과 폴더>

글꼴은 프리텐다드 가변 글꼴이다(fonts/, SIL Open Font License 1.1).
"""
import math
import pathlib
import struct
import sys
from PIL import Image, ImageDraw, ImageFont

MED, SEMI, BOLD, THIN, LIGHT = 500, 600, 700, 200, 300   # 가변 글꼴의 굵기 축
OUT = pathlib.Path(sys.argv[1])
HERE = pathlib.Path(__file__).resolve().parent
FONT = HERE / "fonts/PretendardVariable.ttf"

ascii_ = [chr(c) for c in range(0x20, 0x7F)]
extra = list("°·–—…‘’“”←↑→↓℃%×÷±•○●△▲▽▼□■☆★㎍㎥㎡²³·ㆍ「」『』〈〉《》～€£¥")
# KS X 1001 한글 2350자. 앱이 쓰는 글과 일정·노선 이름에는 넉넉하다
hangul = []
for hi in range(0xB0, 0xC9):
    for lo in range(0xA1, 0xFF):
        try:
            hangul.append(bytes([hi, lo]).decode("euc-kr"))
        except UnicodeDecodeError:
            pass
assert len(hangul) == 2350
full, digits = ascii_ + extra + hangul, list("0123456789:.-%°")
FACES = [(13, MED, full), (17, SEMI, full), (26, BOLD, full), (44, LIGHT, digits), (96, THIN, digits)]

tables, pixels, pix_len = [], [], 0
for size, weight, chars in FACES:
    f = ImageFont.truetype(str(FONT), size)
    f.set_variation_by_axes([weight])
    rows = []
    for ch in sorted(set(chars)):
        x0, y0, x1, y1 = f.getbbox(ch, anchor="ls")
        adv = round(f.getlength(ch) * 64)
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        if w and h:
            im = Image.new("L", (w, h))
            ImageDraw.Draw(im).text((-x0, -y0), ch, 255, font=f, anchor="ls")
            data = im.tobytes()
        else:
            w = h = 0
            data = b""
        rows.append((ord(ch), pix_len, x0, y0, w, h, adv))
        pixels.append(data)
        pix_len += len(data)
    tables.append(rows)
head = 8 + 8 * len(FACES)
pos, at = head, []
for rows in tables:
    at.append(pos)
    pos += 20 * len(rows)
out = bytearray(b"3GF1" + struct.pack("<I", len(FACES)))
for rows, a in zip(tables, at):
    out += struct.pack("<II", len(rows), a)
for rows in tables:
    for cp, off, ox, oy, w, h, adv in rows:
        out += struct.pack("<IIhhHHi", cp, pos + off, ox, oy, w, h, adv)
out += b"".join(pixels)
OUT.mkdir(parents=True, exist_ok=True)
(OUT / "font.bin").write_bytes(out)
print("font.bin", len(out), "B,", [len(r) for r in tables])

N, K = 64, 8   # 아이콘 크기, 확대 배율


def base(top, bottom):
    S = N * K
    g = Image.new("RGB", (1, S))
    for y in range(S):
        t = y / (S - 1)
        g.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)))
    im = g.resize((S, S)).convert("RGBA")
    m = Image.new("L", (S, S))
    ImageDraw.Draw(m).rounded_rectangle([0, 0, S - 1, S - 1], 14 * K, fill=255)
    im.putalpha(m)
    return im, ImageDraw.Draw(im)


def save(name, im):
    im = im.resize((N, N), Image.LANCZOS)
    d = OUT / "apps" / name
    d.mkdir(parents=True, exist_ok=True)
    (d / "icon").write_bytes(b"".join(struct.pack("<I", a << 24 | r << 16 | g << 8 | b) for r, g, b, a in im.getdata()))


W = (255, 255, 255, 255)
im, d = base((52, 58, 74), (20, 23, 32))
c = 32 * K
d.ellipse([c - 22 * K, c - 22 * K, c + 22 * K, c + 22 * K], fill=W)
for ang, ln, w, col in ((305, 12, 3.4, (20, 23, 32, 255)), (60, 17, 2.6, (20, 23, 32, 255)), (180, 18, 1.4, (255, 110, 70, 255))):
    a = math.radians(ang)
    d.line([c, c, c + math.sin(a) * ln * K, c - math.cos(a) * ln * K], fill=col, width=round(w * K))
d.ellipse([c - 2.4 * K, c - 2.4 * K, c + 2.4 * K, c + 2.4 * K], fill=(255, 110, 70, 255))
save("clock", im)

im, d = base((74, 168, 255), (28, 92, 214))
pts = [(10, 38), (20, 38), (26, 20), (34, 48), (40, 32), (44, 38), (54, 38)]
d.line([(x * K, y * K) for x, y in pts], fill=W, width=4 * K, joint="curve")
for x, y in (pts[0], pts[-1]):
    d.ellipse([(x - 2) * K, (y - 2) * K, (x + 2) * K, (y + 2) * K], fill=W)
save("status", im)

im, d = base((255, 190, 84), (236, 120, 40))
d.rounded_rectangle([10 * K, 15 * K, 54 * K, 49 * K], 5 * K, fill=(38, 28, 22, 255))
for y, x1, col in ((23, 34, (255, 211, 107, 255)), (32, 47, W), (41, 41, W)):
    d.line([17 * K, y * K, x1 * K, y * K], fill=col, width=round(3.6 * K))
save("board", im)

im, d = base((246, 240, 228), (222, 206, 180))
pts = [(12 + i * 40 / 60, 36 - 13 * math.sin(i / 60 * 2 * math.pi)) for i in range(61)]
for x, y in pts:
    d.ellipse([(x - 3.2) * K, (y - 3.2) * K, (x + 3.2) * K, (y + 3.2) * K], fill=(200, 140, 64, 255))
d.ellipse([46 * K, 30 * K, 58 * K, 42 * K], fill=(38, 28, 22, 255))
save("draw", im)

im, d = base((96, 214, 190), (24, 142, 132))
cx, cy = 32, 45
d.ellipse([(cx - 4) * K, (cy - 4) * K, (cx + 4) * K, (cy + 4) * K], fill=W)
for r in (14, 25):
    d.arc([(cx - r) * K, (cy - r) * K, (cx + r) * K, (cy + r) * K], 225, 315, fill=W, width=5 * K)
save("wifi", im)

im, d = base((255, 122, 162), (206, 48, 104))
for x, y in ((21, 45), (43, 40)):
    d.ellipse([(x - 6.5) * K, (y - 5) * K, (x + 6.5) * K, (y + 5) * K], fill=W)
for x, y0, y1 in ((25.7, 20, 45), (47.7, 15, 40)):
    d.line([x * K, y0 * K, x * K, y1 * K], fill=W, width=round(3.6 * K))
d.polygon([(x * K, y * K) for x, y in ((23.9, 18), (49.5, 12), (49.5, 20), (23.9, 26))], fill=W)
save("music", im)

# 시작 화면 로고: 싹 난 감자(os/logo/logo.py 가 만든 그림). 크기는 ui.h 의 LOGO 와 같아야 한다
L = 168
a = Image.open(HERE / "logo/logo.png").getchannel("A").resize((L, L), Image.LANCZOS)
(OUT / "logo").write_bytes(b"".join(struct.pack("<I", v << 24 | 0xDDA963) for v in a.getdata()))
