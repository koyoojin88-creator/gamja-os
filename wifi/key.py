#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""공유기 이름과 비밀번호로 wl join 이 쓰는 열쇠 파일을 만든다.

  python3 -I wifi/key.py          이름과 비밀번호를 물어 out/wifi/key.bin 을 만든다
  python3 -I wifi/key.py --test   알려진 값으로 셈이 맞는지 본다

비밀번호는 화면에 나오지 않고 어디에도 적지 않는다. 계산한 열쇠만 이 사용자만 읽는 파일로 둔다.
열쇠만으로도 그 공유기에 붙을 수 있으니 비밀번호처럼 다룬다. 저장소에 넣지 않는다(out/ 은 빠져 있다).
파일은 68바이트다: 이름 길이 4, 이름 32, 열쇠 32.
"""
import getpass
import hashlib
import os
import struct
import sys


def key(password, name):
    return hashlib.pbkdf2_hmac("sha1", password, name, 4096, 32)


if sys.argv[1:] == ["--test"]:
    # IEEE 802.11 표준 부록의 시험 값
    ok = key(b"password", b"IEEE").hex() == "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"
    print("맞다" if ok else "틀리다")
    sys.exit(not ok)
if sys.argv[1:]:
    sys.exit(__doc__)

name = input("공유기 이름(2.4GHz): ").encode()
if not 1 <= len(name) <= 32:
    sys.exit("이름은 1~32바이트여야 한다")
password = getpass.getpass("비밀번호(화면에 안 나옴): ")
if password != getpass.getpass("한 번 더: "):
    sys.exit("두 번 넣은 것이 다르다. 다시 한다")
if not 8 <= len(password) <= 63 or not password.isascii() or not password.isprintable():
    sys.exit("비밀번호는 영문·숫자·기호 8~63자여야 한다")
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../out/wifi/key.bin")
os.makedirs(os.path.dirname(path), exist_ok=True)
if os.path.exists(path):
    os.remove(path)
with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
    f.write(struct.pack("<I32s", len(name), name) + key(password.encode(), name))
print("열쇠를 만들었다. 비밀번호는 저장하지 않았다")
