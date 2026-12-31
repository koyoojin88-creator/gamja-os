#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""NOR 쓰기 — 최종 NOR 상을 폰에 굽는다.

DFU 모드의 3GS 에 limera1n → 패치 iBSS → iBSS-flash 셸코드 + NOR 1MB 를 보낸다.

  python3 -I nor/flash.py <최종NOR.bin>

ipwndfu (Trognon py3 패치판) 의 dfuexec.flash_nor 를 py3 로 다시 쓴 것이다.
dfuexec.flash_nor 에 py2 문자열 패딩이 남아 있어 py3 에서 TypeError 가 나므로
이 스크립트가 대신한다. limera1n·dfu·recovery·image3 모듈은 그대로 쓴다.

  *** 벽돌 위험 — 반드시 사용자 승인을 받고 실행한다 ***
  *** 실행 전 폰이 DFU 모드인지 확인한다 ***
"""
import hashlib
import os
import struct
import sys
import time

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools", "ipwndfu")
sys.path.insert(0, TOOLS)

import dfu          # noqa: E402
import image3       # noqa: E402
import limera1n     # noqa: E402
import recovery     # noqa: E402
import usb          # noqa: E402
import utilities    # noqa: E402

NOR_SIZE = 0x100000
RECOVERY_LOAD_ADDRESS = 0x41000000
ORIGINAL_NOR_PAYLOAD_BASE = struct.pack("<I", 0x41000080)
IBSS_PATH = os.path.join(TOOLS, "dl", "n88ap-iBSS-4.3.5.img3")
if not os.path.exists(IBSS_PATH):
    IBSS_PATH = os.path.join(os.path.dirname(__file__), "..", "dl", "ibss", "n88ap-iBSS-4.3.5.img3")
FLASH_SHELLCODE_PATH = os.path.join(TOOLS, "bin", "ibss-flash-nor-shellcode.bin")
IBSS_SHA256 = "b47816105ce97ef02637ec113acdefcdee32336a11e04eda0a6f4fc5e6617e61"


def boot_ibss():
    """limera1n → 패치 iBSS → Recovery 모드."""
    print("limera1n 실행…")
    limera1n.exploit()

    ibss_data = open(IBSS_PATH, "rb").read()
    assert len(ibss_data) > 0, "iBSS 파일이 비어 있다"
    assert hashlib.sha256(ibss_data).hexdigest() == IBSS_SHA256, "iBSS 해시가 맞지 않다"

    iBSS = image3.Image3(ibss_data)
    decrypted = iBSS.newImage3(decrypted=True)
    patches = [
        (0x14954, b"run\x00"),
        (0x17654, struct.pack("<I", 0x41000001)),
    ]
    patched = decrypted[:64] + utilities.apply_patches(decrypted[64:], patches)

    device = dfu.acquire_device()
    dfu.reset_counters(device)
    dfu.request_image_validation(device)
    dfu.release_device(device)
    time.sleep(0.5)

    device = dfu.acquire_device()
    print("패치 iBSS 보내는 중…")
    dfu.send_data(device, patched)
    dfu.request_image_validation(device)
    dfu.release_device(device)
    time.sleep(0.5)

    print("Recovery 모드 대기…")
    device = recovery.acquire_device()
    recovery.release_device(device)
    print("Recovery 모드 진입.")


def flash_nor(nor_data):
    """iBSS-flash 셸코드 + NOR 1MB 를 보내 굽는다."""
    boot_ibss()

    print("iBSS-flash 셸코드 보내는 중…")
    shellcode = open(FLASH_SHELLCODE_PATH, "rb").read()
    sc_len = len(shellcode)
    assert sc_len <= 256, f"셸코드가 {sc_len}B 로 너무 크다"
    idx = shellcode.rfind(ORIGINAL_NOR_PAYLOAD_BASE)
    assert idx >= 0, "NOR_PAYLOAD_BASE(0x41000080) 를 셸코드에서 못 찾음"
    new_base = struct.pack("<I", RECOVERY_LOAD_ADDRESS + sc_len)
    shellcode = shellcode[:idx] + new_base + shellcode[idx + 4:]
    payload = shellcode + nor_data

    device = recovery.acquire_device()
    assert "CPID:8920" in device.serial_number, "iPhone 3GS 가 아니다"
    recovery.send_data(device, payload)
    try:
        print("run 명령…")
        recovery.send_command(device, "run")
    except usb.core.USBError:
        pass
    recovery.release_device(device)
    print("화면이 빨갛지 않으면 성공. 폰이 저절로 다시 켜집니다.")


def main(argv):
    if len(argv) != 1:
        sys.exit(__doc__)
    nor_path = argv[0]

    nor = open(nor_path, "rb").read()
    assert len(nor) == NOR_SIZE, f"입력이 1MB 가 아니다: {len(nor)}"
    assert nor[:4] == b"2GMI", "IMG2 머리가 아니다"

    print(f"NOR: {nor_path} ({len(nor):,}B)")
    print("*** 이 명령은 폰의 NOR 을 덮어씁니다. 벽돌 위험! ***")
    flash_nor(nor)


if __name__ == "__main__":
    main(sys.argv[1:])
