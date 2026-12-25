#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""로더·장치 트리·zImage 를 3GS 에 보낼 한 파일로 묶는다. 배치는 shim.S 와 같아야 한다.

  python3 pack.py shim.bin 3gs.dtb zImage out.bin [잠 표시 파일]

  +0x00000 로더(64KB 안), +0x10000 장치 트리(64KB 안), +0x20000 zImage
잠 표시(폰마다 다른 16바이트)를 주면 장치 트리의 빈 apple,sleep-marker 칸에 채우고, 결과 파일은 나만 읽게 한다.
"""
import os
import pathlib
import struct
import sys

DTB_OFF, ZIMAGE_OFF = 0x10000, 0x20000

shim, dtb, zimage = (pathlib.Path(p).read_bytes() for p in sys.argv[1:4])
if len(shim) > DTB_OFF:
    sys.exit(f"로더가 너무 큼: {len(shim)}B")
if len(dtb) > ZIMAGE_OFF - DTB_OFF:
    sys.exit(f"장치 트리가 너무 큼: {len(dtb)}B")
if dtb[:4] != b"\xd0\x0d\xfe\xed":
    sys.exit("장치 트리 머리가 d00dfeed 가 아님")
if len(sys.argv) > 5:
    mark = pathlib.Path(sys.argv[5]).read_bytes()
    if len(mark) != 16 or not any(mark):
        sys.exit("잠 표시는 0 이 아닌 16바이트여야 함")
    strings = struct.unpack(">I", dtb[12:16])[0]
    name = dtb.index(b"\0apple,sleep-marker\0", strings) + 1 - strings
    head = struct.pack(">III", 3, 16, name)      # FDT_PROP, 길이, 이름 자리
    if dtb.count(head + bytes(16)) != 1:
        sys.exit("장치 트리에서 빈 잠 표시 칸을 못 찾음")
    dtb = dtb.replace(head + bytes(16), head + mark)
if zimage[0x24:0x28] != b"\x18\x28\x6f\x01":
    sys.exit("zImage 표시(0x016f2818)가 없음")

out = bytearray(shim) + bytes(DTB_OFF - len(shim)) + dtb + bytes(ZIMAGE_OFF - DTB_OFF - len(dtb)) + zimage
dst = pathlib.Path(sys.argv[4])
dst.unlink(missing_ok=True)
with os.fdopen(os.open(dst, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600 if len(sys.argv) > 5 else 0o644), "wb") as f:
    f.write(out)
print(f"{sys.argv[4]}: {len(out):,}B (로더 {len(shim)}B, 장치 트리 {len(dtb)}B, zImage {len(zimage):,}B, 잠 표시 {'넣음' if len(sys.argv) > 5 else '없음'})")
