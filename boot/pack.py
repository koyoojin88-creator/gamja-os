#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""저장 칩 로더에 쓸 파일을 만든다.

  python3 -I boot/pack.py seal 부팅묶음 결과                      저장 칩에 넣을 묶음. 끝에 크기와 검사값을 적은 꼬리표를 붙인다
  python3 -I boot/pack.py check 파일                             꼬리표가 맞는지 본다
  python3 -I boot/pack.py test loader.bin 결과 부팅묶음 경로...    iBSS 에 보낼 것. 칩의 파일을 모두 읽어 본 뒤 함께 보낸 묶음을 켠다
  python3 -I boot/pack.py boot loader.bin 결과 경로...            iBSS 에 보낼 것. 칩에서 꼬리표가 맞는 첫째 묶음을 켠다

부팅 묶음에는 이 폰의 비밀값이 들 수 있어 결과는 나만 읽게 한다.
"""
import os
import struct
import sys
import unicodedata
import zlib

HEAD, ROOM, AT = 0x20, 180, 0x10000


def read(p):
    with open(p, "rb") as f:
        return f.read()


def write(p, b):
    if os.path.exists(p):
        os.unlink(p)
    with os.fdopen(os.open(p, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(b)
    print(f"{p}: {len(b):,}B")


def bundle(b):
    """port/loader/pack.py 가 만든 꼴인가. 로더(main.c 의 bundle)와 같은 것을 본다"""
    if len(b) <= 0x20040 or len(b) % 4 or b[AT:AT + 4] != b"\xd0\x0d\xfe\xed" or b[0x20024:0x20028] != b"\x18\x28\x6f\x01":
        return False
    start, end = struct.unpack_from("<2I", b, 0x20028)
    return end - start == len(b) - 0x20000


def seal(b):
    c = zlib.crc32(b)
    return b + struct.pack("<4s3I", b"NBE1", len(b), c, c ^ 0xFFFFFFFF)


def pack(loader, paths, load=b""):
    loader = bytearray(loader)
    if loader[HEAD:HEAD + 4] != b"NBC1" or len(loader) > AT:
        sys.exit("로더가 아니다")
    text = [unicodedata.normalize("NFD", p).encode() for p in paths]
    if not text or not all(text) or any(b"\0" in t for t in text) or sum(len(t) + 1 for t in text) >= ROOM:
        sys.exit("경로가 비었거나 너무 길다")
    loader[HEAD + 4:HEAD + 12 + ROOM] = struct.pack("<2I", AT if load else 0, len(load)) + b"\0".join(text).ljust(ROOM, b"\0")
    return bytes(loader).ljust(AT, b"\0") + load if load else bytes(loader)


def main(a):
    if len(a) == 3 and a[0] == "seal":
        b = read(a[1])
        if not bundle(b):
            sys.exit("부팅 묶음이 아니다")
        write(a[2], seal(b))
    elif len(a) == 2 and a[0] == "check":
        b = read(a[1])
        if not bundle(b[:-16]) or seal(b[:-16]) != b:
            sys.exit("꼬리표가 맞지 않는다")
        print(f"맞다: 묶음 {len(b) - 16:,}B")
    elif len(a) > 4 and a[0] == "test":
        b = read(a[3])
        if not bundle(b):
            sys.exit("부팅 묶음이 아니다")
        write(a[2], pack(read(a[1]), a[4:], b))
    elif len(a) > 3 and a[0] == "boot":
        write(a[2], pack(read(a[1]), a[3:]))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
