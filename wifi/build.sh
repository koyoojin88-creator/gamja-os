#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 와이파이 프로그램(wifi)과 시험 도구(wl)를 폰용으로 짓는다(가상머신 안에서). 결과: out/wifi/{wifi,wl}
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p ../out/wifi
for p in wifi wl; do
	arm-linux-gnueabihf-gcc -static -Os -s -Wall -Wextra -march=armv7-a -mfpu=neon -std=gnu11 -D_GNU_SOURCE -o ../out/wifi/$p $p.c chip.c bus.c ../os/touch.c
done
ls -l ../out/wifi/wifi ../out/wifi/wl
