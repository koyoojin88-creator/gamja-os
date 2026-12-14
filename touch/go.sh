#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 터치 시험 시작: DFU 를 30분 기다렸다가 감자 OS 를 켜고 시험 도구·펌웨어를 올린 뒤 칩 상태를 읽는다(쓰기는 없음).
# 이어서 할 일: sh3gs.py '/tmp/tp boot' → 되면 '/tmp/tp watch 20' 에 손가락을 대 본다.
cd "$(dirname "$0")/.." || exit 1
sh port/boot/wait_dfu.sh || { echo "DFU 부팅 안 됨"; exit 1; }
python3 -I port/boot/sh3gs.py --wait 110 'cat /etc/os-release; uptime' && sh touch/push.sh && python3 -I port/boot/sh3gs.py '/tmp/tp info'
