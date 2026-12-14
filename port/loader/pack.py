#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""로더·장치 트리·zImage 를 3GS 에 보낼 한 파일로 묶는다. 배치는 shim.S 와 같아야 한다.

  python3 pack.py shim.bin 3gs.dtb zImage out.bin

  +0x00000 로더(64KB 안), +0x10000 장치 트리(64KB 안), +0x20000 zImage
"""
import pathlib
import sys

DTB_OFF, ZIMAGE_OFF = 0x10000, 0x20000

shim, dtb, zimage = (pathlib.Path(p).read_bytes() for p in sys.argv[1:4])
if len(shim) > DTB_OFF:
    sys.exit(f"로더가 너무 큼: {len(shim)}B")
if len(dtb) > ZIMAGE_OFF - DTB_OFF:
    sys.exit(f"장치 트리가 너무 큼: {len(dtb)}B")
if dtb[:4] != b"\xd0\x0d\xfe\xed":
    sys.exit("장치 트리 머리가 d00dfeed 가 아님")
if zimage[0x24:0x28] != b"\x18\x28\x6f\x01":
    sys.exit("zImage 표시(0x016f2818)가 없음")

out = bytearray(shim) + bytes(DTB_OFF - len(shim)) + dtb + bytes(ZIMAGE_OFF - DTB_OFF - len(dtb)) + zimage
pathlib.Path(sys.argv[4]).write_bytes(out)
print(f"{sys.argv[4]}: {len(out):,}B (로더 {len(shim)}B, 장치 트리 {len(dtb)}B, zImage {len(zimage):,}B)")
