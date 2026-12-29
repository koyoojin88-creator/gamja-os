#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 저장 칩 로더가 남긴 글(boot.h 의 REPORT)을 켜진 감자 OS 에서 읽어 온다. 맥에서 돌린다. 폰에는 쓰지 않는다.
L="$(cd "$(dirname "$0")/.." && pwd)"
python3 -I "$L/port/boot/sh3gs.py" --wait 60 --timeout 60 'r() { busybox devmem $((0x4FE80000 + $1)) 32; }; n=$(($(r 4))); r 0; r 4; [ $n -lt 4096 ] && i=0 && while [ $i -lt $n ]; do r $((8 + i)); i=$((i + 4)); done' |
python3 -I -c '
import re, struct, sys
w = [int(x, 16) for x in re.findall(r"^\s*0x([0-9A-Fa-f]{8})\s*$", sys.stdin.read(), re.M)]
b = struct.pack("<%dI" % len(w), *w)
if b[:4] != b"NBL1":
    sys.exit("로더가 남긴 글이 없다")
print(b[8:8 + w[1]].decode(errors="replace"))'
