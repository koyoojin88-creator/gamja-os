#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 저장 칩 읽기 도구를 짓는다(가상머신 안). 인자: 결과 폴더
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$1"
arm-linux-gnueabihf-gcc -std=gnu11 -D_GNU_SOURCE -O2 -static -s -Wall -Wextra -mcpu=cortex-a8 -mfpu=neon -o "$1/nand" "$H/nand.c" "$H/find.c"
