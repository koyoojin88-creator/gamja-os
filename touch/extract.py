# SPDX-License-Identifier: GPL-3.0-or-later
"""iOS 에서 꺼낸 N88.mtprops 와 reg.xml 에서 터치 칩에 넣을 세 파일을 뽑는다. 인자: 두 파일이 든 폴더

  n88-touch.fw  펌웨어. mtprops 의 N1F54,1 → Constructed Firmware
  cal.bin       그 폰의 화면 보정값(장치 등록부 multi-touch)
  proxcal.bin   그 폰의 근접 보정값(같은 자리)
세 파일을 다 확인한 뒤에만 쓴다. 애플 것이라 밖에 나눠 주지 않는다."""
import pathlib
import plistlib
import re
import sys

CHIP = "N1F54,1"


def firmware(raw):
    props = plistlib.loads(raw)
    if CHIP not in props:
        sys.exit(f"이 폰의 터치 칩은 아직 모르는 종류다: {', '.join(props)} ({CHIP} 만 된다)")
    fw = props[CHIP]["Constructed Firmware"]
    # 18E1 3001 | 낱말 수(2) | 주소(4) | 머리 검사합(2) | 본문 | 본문 검사합(4, 아래 16비트가 먼저)
    n = int.from_bytes(fw[4:6], "big") * 4
    body, tail = fw[12:12 + n], fw[12 + n:12 + n + 4]
    if fw[:4] != b"\x18\xe1\x30\x01" or len(body) != n or len(tail) != 4:
        sys.exit("펌웨어 모양이 다르다")
    if sum(body) != int.from_bytes(tail[2:] + tail[:2], "big"):
        sys.exit("펌웨어 검사합이 맞지 않는다. 다시 꺼내 본다")
    return fw


def calibration(raw):
    part = re.split(rb"<!-- (.*?) -->\n", raw)[1:]
    for name, xml in zip(part[::2], part[1::2]):
        if name.endswith(b"/multi-touch") and xml.strip():
            d = plistlib.loads(xml)
            cal, prox = d.get("multi-touch-calibration", b""), d.get("prox-calibration", b"")
            if len(cal) == 256 and len(prox) == 128 and any(cal) and any(prox):
                return cal, prox
            sys.exit(f"보정값 크기가 다르다: 화면 {len(cal)}, 근접 {len(prox)}")
    sys.exit("보정값이 없다. 폰에서 regdump 가 돌지 않았을 수 있다")


def main():
    d = pathlib.Path(sys.argv[1])
    fw = firmware((d / "N88.mtprops").read_bytes())
    cal, prox = calibration((d / "reg.xml").read_bytes())
    for name, data in (("n88-touch.fw", fw), ("cal.bin", cal), ("proxcal.bin", prox)):
        (d / name).write_bytes(data)
        print(f"{name} {len(data):,}B")


main()
