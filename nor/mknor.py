#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""묶지 않은 부팅(alloc8)용 NOR 상의 앞단계를 짓는다. 폰에는 쓰지 않는다.

깨끗한 NOR 사본에서 'illb' 를 평문 패치 LLB 로, 'ibot' 을 우리 로더로 바꾼 교체본(1MB)을 낸다.
둘 다 KBAG·서명 없는 Img3 라, 부트롬·LLB 의 적재가 복호화도 서명 검사도 없이 평문으로 올린다
(근거는 docs/untether.md 의 '넣을 것은 평문 Img3' 절). 실제 alloc8 덧씌우기와 NOR 쓰기는
ipwndfu 로, 사용자 승인을 받아 따로 한다.

  python3 -I nor/mknor.py <nor사본> <평문LLB.bin> <로더.bin> <결과>

LLB 패치: 서명 검사 함수(84006828)의 들머리에서 바로 '맞음'을 돌려주게 두 낱말을 고친다.
  8400683e: movs r6,#0   (00 26)
  84006840: b.n 84006a36 (f9 e0)
"""
import os
import struct
import sys

# 평문 LLB.bin 안의 자리(LLB 는 0x84000000 에 올라가므로 주소 - 0x84000000)
LLB_PATCH = [(0x683e, b"\x00\x26", b"\x42\x68"),   # movs r6,#0  (원래 ldr r2,[r0,#4])
             (0x6840, b"\xf9\xe0", b"\x12\xf0")]   # b.n 84006a36 (원래 tst.w r2,#2 의 앞 두 바이트)

DROP = (b"KBAG", b"ECID", b"SHSH", b"CERT")        # 뺄 꼬리표(암호화 열쇠·서명)


def parse_img3(b, o=0):
    mg, tot, dsz, ssz, typ = struct.unpack_from("<4sIII4s", b, o)
    assert mg == b"3gmI", (hex(o), mg)
    tags = []
    p = o + 20
    while p < o + 20 + dsz:
        tm, ttot, tds = struct.unpack_from("<4sII", b, p)
        if ttot == 0:
            break
        tags.append((tm, b[p + 12:p + 12 + tds], ttot - 12 - tds))  # 매직, 데이터, 덧댐 길이
        p += ttot
    return typ, tot, tags


def build_img3(typ, tags, total):
    """KBAG·서명 없는 Img3 를 total 바이트로 패딩해 만든다. tags: (매직, 데이터, 덧댐)."""
    body = b""
    for tm, data, pad in tags:
        body += struct.pack("<4sII", tm, 12 + len(data) + pad, len(data)) + data + b"\x00" * pad
    dsz = len(body)
    ssz = sum(12 + len(d) + p for tm, d, p in tags if tm[::-1] not in (b"CERT", b"SHSH"))
    img = struct.pack("<4sIII4s", b"3gmI", total, dsz, ssz, typ) + body
    assert len(img) <= total, ("Img3 가 슬롯보다 크다", len(img), total)
    return img + b"\x00" * (total - len(img))


def replace_data(orig_img3, new_payload):
    """원래 Img3 의 TYPE·VERS·SEPO·CHIP·BORD 는 그대로, DATA 는 새 평문으로, 열쇠·서명은 뺀다.
    totalSize(슬롯 크기)는 원래 값을 지킨다."""
    typ, total, tags = parse_img3(orig_img3)
    out = []
    for tm, data, pad in tags:
        name = tm[::-1]
        if name in DROP:
            continue
        if name == b"DATA":
            data = new_payload
            pad = (-len(data)) % 4
        out.append((tm, data, pad))
    return build_img3(typ, out, total)


def main(argv):
    if len(argv) != 4:
        sys.exit(__doc__)
    nor_path, llb_path, loader_path, out_path = argv
    nor = bytearray(open(nor_path, "rb").read())
    assert len(nor) == 0x100000, "NOR 사본이 1MB 가 아니다"

    # 평문 LLB 를 패치한다(바이트를 먼저 확인).
    llb = bytearray(open(llb_path, "rb").read())
    for off, new, want in LLB_PATCH:
        got = bytes(llb[off:off + len(want)])
        assert got == want, (f"LLB 0x{off:x} 가 {want.hex()} 가 아니라 {got.hex()}")
        llb[off:off + len(new)] = new

    loader = open(loader_path, "rb").read()
    assert loader[0x20:0x24] == b"NBC1", "로더가 아니다(config 자리)"

    # NOR 펌웨어 영역의 이미지들을 순회(nor.py NorData 와 같은 꼴).
    bs, _, fb, fc = struct.unpack_from("<4x4I", nor, 0)
    fo, fl = bs * fb, bs * fc
    off = fo
    repl = {"illb": 0, "ibot": 0}
    while nor[off:off + 4] == b"3gmI":
        typ, tot, _ = parse_img3(nor, off)
        name = typ[::-1].decode("latin1")
        if name == "illb":
            new = replace_data(bytes(nor[off:off + tot]), bytes(llb))
            nor[off:off + tot] = new
            repl["illb"] += 1
        elif name == "ibot":
            new = replace_data(bytes(nor[off:off + tot]), loader)
            nor[off:off + tot] = new
            repl["ibot"] += 1
        off += tot
    assert repl == {"illb": 1, "ibot": 1}, ("illb·ibot 를 하나씩 바꾸지 못했다", repl)
    assert off <= fo + fl, "이미지가 펌웨어 영역을 넘었다"

    if os.path.exists(out_path):
        os.unlink(out_path)
    with os.fdopen(os.open(out_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(bytes(nor))
    print(f"{out_path}: {len(nor):,}B (illb·ibot 를 평문 패치본·로더로 바꿈)")


if __name__ == "__main__":
    main(sys.argv[1:])
