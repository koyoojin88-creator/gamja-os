#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""iOS 에서 꺼낸 와이파이 묶음을 칩에 넣을 꼴로 바꾼다. 인자: wifi.tar 와 sdio.xml 이 든 폴더. 결과: fw.bin, nvram.bin

설정 글은 줄마다 '이름=값' 인 글을 0 바이트로 잇고 0 두 개로 끝낸 것이다. iOS 처럼 무선 주소와 송신 보정값을 앞에 더한다(제품 이름은 파일에 이미 있어 더하지 않는다).
무선 주소와 보정값은 이 폰만의 것이라 화면에는 이름과 길이만 찍는다.
"""
import hashlib, os, plistlib, re, struct, sys, tarfile

W = sys.argv[1]
DIR = "4325b0/"
FW, NV = "default.bin", "bcm94325sdgmdl3.txt"


def normalize(raw):
    """주석과 빈 줄을 빼고 줄 앞뒤 공백을 걷는다"""
    out = []
    for line in re.split(rb"[\r\n\0]+", raw):
        line = line.split(b"#")[0].strip()
        if line:
            if b"=" not in line:
                sys.exit("설정 글에 '=' 가 없는 줄이 있다")
            out.append(line)
    return out


def provisioned(props):
    mac, cal = bytes(props.get("local-mac-address", b"")), bytes(props.get("tx-calibration-2.4", b""))
    if len(mac) != 6 or not any(mac) or mac[0] & 1:
        sys.exit("무선 주소가 없거나 이상하다")
    out = [b"macaddr=" + mac.hex(":").encode()]
    if len(cal) >= 6 and any(cal[:6]):
        out = [b"pa0b%d=%d" % (i, v) for i, v in enumerate(struct.unpack("<3h", cal[:6]))] + out
    else:
        print("송신 보정값이 비어 있어 넣지 않는다")
    return out


def main():
    files = {}
    with tarfile.open(os.path.join(W, "wifi.tar")) as t:
        for m in t.getmembers():
            if m.isfile():
                print(f"  {m.name} {m.size}B")
                files[m.name] = t.extractfile(m).read()
    pick = {n: next((b for p, b in files.items() if p.endswith(DIR + n)), None) for n in (FW, NV)}
    for n, b in pick.items():
        if not b:
            sys.exit(f"{DIR}{n} 이 없다")
    xml = open(os.path.join(W, "sdio.xml"), "rb").read()
    props = plistlib.loads(xml[xml.index(b"<?xml"):])
    base = normalize(pick[NV])
    extra = provisioned(props)
    lines = extra + base
    names = [l.split(b"=")[0].decode() for l in lines]
    twice = sorted({n for n in names if names.count(n) > 1})
    nv = b"\0".join(lines) + b"\0\0"
    fw = pick[FW]
    for name, data in (("fw.bin", fw), ("nvram.bin", nv)):
        with open(os.path.join(W, name), "wb") as f:
            f.write(data)
    ver = sorted(set(re.findall(rb"[Vv]ersion:? ?(\d+\.\d+\.\d+[\d.]*)", fw)))
    print(f"펌웨어 {len(fw)}B sha256 {hashlib.sha256(fw).hexdigest()[:16]} 판 {b', '.join(ver).decode() or '못 찾음'}")
    print(f"설정 {len(nv)}B, {len(base)}줄에 {len(extra)}줄({', '.join(n for n in names[:len(extra)])})을 더함")
    print(f"두 번 나오는 이름: {', '.join(twice) or '없음'}")


main()
