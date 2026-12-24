#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 와이파이 칩 시험 도구를 짓는다(가상머신 안에서). 결과: out/wifi/wl
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p ../out/wifi
arm-linux-gnueabihf-gcc -static -Os -Wall -Wextra -march=armv7-a -mfpu=neon -std=gnu11 -D_GNU_SOURCE -o ../out/wifi/wl wl.c ../os/touch.c
arm-linux-gnueabihf-strip ../out/wifi/wl
ls -l ../out/wifi/wl
