#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 소리 시험 도구와 소리 프로그램을 짓는다(가상머신 안). 인자: 결과 폴더. 감자 OS 에 넣는 것은 os/build.sh 가 따로 짓는다
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$1"
for p in snd sound; do
	arm-linux-gnueabihf-gcc -std=gnu11 -D_GNU_SOURCE -O2 -static -s -Wall -Wextra -mcpu=cortex-a8 -mfpu=neon -o "$1/$p" "$H/$p.c" "$H/hw.c" $([ $p = sound ] && echo "$H/mp3.c") -lm
done
