#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""로더를 QEMU 의 Cortex-A8 보드(메모리가 0x40000000 부터 1GB)에서 돌려 본다. 가상머신 안에서 run.sh 가 부른다.

  python3 -I qemu.py 폴더

QEMU 는 캐시를 흉내 내지 않고 저장 칩 회로도 없다. 칩은 메모리에 둔 쪽(paper-*)이나 fake.c(fake-*)로 대신한다.
"""
import concurrent.futures
import os
import re
import struct
import subprocess
import sys
import time
import zlib

D = sys.argv[1]
at = lambda n: os.path.join(D, n)
read = lambda n: open(at(n), "rb").read()
SCREEN, REPORT, MARK, LOAD = 0x4FD00000, 0x4FE80000, 0x5F000000, 0x41000000


def run(name, image, entry=LOAD + 1, more=(), chip="chip"):
    """돌리고 (적은 글, 커널이 받은 값, 0x41000000 의 내용, 화면)을 돌려준다"""
    q = ["qemu-system-arm", "-M", "cubieboard", "-m", "1G", "-display", "none", "-serial", "none", "-monitor", "stdio"]
    for f, a in ((image, LOAD), (chip, 0x60000000), *more):
        q += ["-device", f"loader,file={at(f)},addr={a:#x},force-raw=on"]
    p = subprocess.Popen(q + ["-device", f"loader,addr={entry:#x},cpu-num=0"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, text=True)

    def mem(a, n):
        f = at(name + ".mem")
        if os.path.exists(f):
            os.unlink(f)
        p.stdin.write(f'pmemsave {a:#x} {n} "{f}"\n')
        p.stdin.flush()
        for _ in range(200):
            if os.path.exists(f) and os.path.getsize(f) == n:
                return open(f, "rb").read()
            time.sleep(0.02)
        raise AssertionError(name + ": 메모리를 못 떴다")

    try:
        for _ in range(180):    # 끝을 알리는 것: 커널이 적은 표시, 멈춘 로더의 글, 빨간 띠
            time.sleep(0.25)
            head = mem(REPORT, 8)
            if mem(MARK, 4) == b"BOOK" or mem(SCREEN, 4) == struct.pack("<I", 0xFF2020):
                break
            if head[:4] == b"NBL1" and "켤 묶음이 아니다".encode() in mem(REPORT + 8, 4096):
                break
        n = struct.unpack("<I", mem(REPORT + 4, 4))[0]
        return mem(REPORT + 8, n).decode() if 0 < n < 0x10000 else "", struct.unpack("<6I", mem(MARK, 24)), mem(LOAD, 0x80000), mem(SCREEN, 320 * 480 * 4)
    finally:
        p.kill()
        p.wait()


def booted(r, bundle):
    """커널이 shim.S 를 거쳐 제대로 켜졌나: r0=0, r1=-1, r2=장치 트리, MMU·캐시 꺼짐, SVC·인터럽트 막힘"""
    text, m, mem, _ = r
    assert m[0] == 0x4B4F4F42 and m[1:4] == (0, 0xFFFFFFFF, LOAD + 0x10000), (text, m)
    assert not m[4] & 0x1005 and m[5] & 0xDF == 0xD3, m
    assert mem[:len(bundle)] == bundle, "옮긴 묶음이 다르다"


def good_read(r):
    b = read("frag")
    assert f"읽는 데" in r[0] and f"{len(b)}바이트" in r[0] and f"crc32 {zlib.crc32(b):08x}" in r[0], r[0]


def check(name):
    boot = read("boot")
    if name == "paper":                 # MMU 꺼진 채 들어옴, 파일을 읽고 함께 온 묶음을 켬
        r = run(name, "paper-frag")
        good_read(r), booted(r, boot)
        open(at("screen"), "wb").write(r[3])
    elif name == "mmu":                 # iBSS 처럼 MMU·캐시가 켜진 채 들어옴
        r = run(name, "paper-frag", 0x5E000000, (("pre", 0x5E000000),))
        good_read(r), booted(r, boot)
    elif name == "wrong":               # 가상 주소와 물리 주소가 다르면 빨간 띠를 긋고 멈춤
        r = run(name, "paper-frag", 0x5E000000, (("wrong", 0x5E000000), ("paper-frag", 0x5D000000)))
        assert r[1][0] == 0 and not r[0] and r[3][:1280 * 8] == struct.pack("<I", 0xFF2020) * 2560, r[:2]
    elif name == "second":              # 없는 파일과 망가진 첫째를 지나 온전한 둘째를 켬. 함께 온 묶음 없음
        r = run(name, "paper-second")
        t = r[0]
        assert -1 < t.find("찾지 못함") < t.find("검사값이 다르다") < t.find("온전한 묶음이다"), t
        booted(r, boot)
    elif name == "old":                 # iOS 가 다시 쓰기 시작한 칩: 마지막 목록으로 읽고, 검사값이 맞는 것만 켬
        r = run(name, "paper-second", chip="chip-old")
        assert "목록이 낡았다" in r[0] and "검사값이 다르다" in r[0] and "온전한 묶음이다" in r[0], r[0]
        booted(r, boot)
    elif name == "oldjunk":             # 그런 칩에 온전한 묶음이 없으면 켜지 않음
        r = run(name, "paper-junk", chip="chip-old")
        assert "목록이 낡았다" in r[0] and "켤 묶음이 아니다" in r[0] and "온전한" not in r[0] and r[1][0] == 0, r[:2]
    elif name == "first":               # 첫째가 온전하면 둘째는 읽지 않음
        r = run(name, "paper-first")
        assert "온전한 묶음이다" in r[0] and "boot-bad" not in r[0] and "낡았다" not in r[0], r[0]
        booted(r, boot)
    elif name == "both":                # 시험용: 온전하든 아니든 둘 다 읽어 보고 함께 온 묶음을 켬
        r = run(name, "paper-both")
        assert "검사값이 다르다" in r[0] and "온전한 묶음이다" in r[0], r[0]
        booted(r, boot)
    elif name == "junk":                # 온전한 것이 하나도 없으면 켜지 않음
        r = run(name, "paper-junk")
        good_read(r)
        assert (r[0].count("꼬리표가 없다"), r[0].count("검사값이 다르다"), r[0].count("묶음의 꼴이 아니다")) == (3, 1, 1), r[0]
        assert "켤 묶음이 아니다" in r[0] and "온전한" not in r[0] and r[1][0] == 0, r[:2]
    elif name == "none":                # 파일이 없어도 함께 온 묶음은 켬
        r = run(name, "paper-none")
        assert "찾지 못함: " in r[0] and "crc32" not in r[0], r[0]
        booted(r, boot)
    else:                               # 흉내 회로: 칩 읽기 순서, 되돌리기, 고장
        want = {"fake": "열지 못함: 관리 블록이 없다", "nodma": "DMA 클럭이 꺼져 있다", "dead": "답이 없다", "nodata": "에서 멈췄다", "dmabusy": "DMA 통로가 쓰이고 있다"}[name]
        r = run(name, "fake-" + name)
        assert want in r[0] and ("되돌림: 클럭 0 10" in r[0]) == (name not in ("nodma", "dmabusy")) and "규칙 어김" not in r[0], r[0]
        assert (r[0].count(": 98 D7 94 32") == 4) == (name in ("fake", "nodata")), r[0]
        booted(r, boot)
    return r[0]


names = ["paper", "mmu", "wrong", "second", "old", "oldjunk", "first", "both", "junk", "none", "fake", "nodma", "dead", "nodata", "dmabusy"]
bad = 0
with concurrent.futures.ThreadPoolExecutor(3) as pool:
    for n, f in [(n, pool.submit(check, n)) for n in names]:
        try:
            text = f.result()
            print("됨  ", n)
            if n in ("second", "fake"):
                print(re.sub("^", "      ", text.strip(), flags=re.M))
        except Exception as e:
            bad += 1
            print("실패", n, repr(e)[:1500])
sys.exit(1 if bad else 0)
