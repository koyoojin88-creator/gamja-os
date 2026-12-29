#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""저장 칩 로더를 iBSS 에 보낼 파일로 묶는다.

  python3 -I boot/pack.py loader.bin 결과 읽을경로 [부팅묶음]

부팅 묶음(3gs-linux.bin)을 주면 로더 뒤에 붙인다. 로더는 파일을 읽어 본 뒤 그 묶음을 켠다. 주지 않으면 읽은 파일을 켠다.
부팅 묶음에는 이 폰의 비밀값이 들 수 있어 결과는 나만 읽게 한다.
"""
import os
import struct
import sys
import unicodedata

HEAD, ROOM = 0x20, 180

if len(sys.argv) not in (4, 5):
    sys.exit(__doc__)
loader = bytearray(open(sys.argv[1], "rb").read())
path = unicodedata.normalize("NFD", sys.argv[3]).encode()
load = open(sys.argv[4], "rb").read() if len(sys.argv) > 4 else b""
if loader[HEAD:HEAD + 4] != b"NBC1" or len(loader) > 0x10000:
    sys.exit("로더가 아니다")
if not path or b"\0" in path or len(path) >= ROOM:
    sys.exit("경로가 비었거나 너무 길다")
if load and (load[0x10000:0x10004] != b"\xd0\x0d\xfe\xed" or load[0x20024:0x20028] != b"\x18\x28\x6f\x01"):
    sys.exit("부팅 묶음이 아니다")
at = 0x10000
loader[HEAD + 4:HEAD + 12 + ROOM] = struct.pack("<2I", at if load else 0, len(load)) + path.ljust(ROOM, b"\0")
out = bytes(loader).ljust(at, b"\0") + load if load else bytes(loader)
if os.path.exists(sys.argv[2]):
    os.unlink(sys.argv[2])
with os.fdopen(os.open(sys.argv[2], os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
    f.write(out)
print(f"{sys.argv[2]}: {len(out):,}B (로더 {len(loader):,}B, 부팅 묶음 {len(load):,}B)")
