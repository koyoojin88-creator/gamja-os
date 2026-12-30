#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 저장 칩 로더를 짓는다(가상머신 안). 인자: 결과 폴더. 다음 순서는 boot/pack.py
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; O="$1"; W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT; mkdir -p "$O"
X=arm-linux-gnueabihf-
F="-march=armv7-a -mfloat-abi=soft -marm -O2 -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-builtin -fno-unwind-tables -mno-unaligned-access -fno-tree-loop-distribute-patterns -Wall -Wextra ${DEF:-}"
${X}gcc -march=armv7-a -mfloat-abi=soft ${DEF:-} -c -o "$W/start.o" "$H/start.S"
${X}gcc $F -c -o "$W/main.o" "$H/main.c"
${X}gcc $F -c -o "$W/find.o" "$H/../nand/find.c"
${X}ld -T "$H/loader.ld" -o "$W/loader.elf" "$W/start.o" "$W/main.o" "$W/find.o"
${X}objcopy -O binary "$W/loader.elf" "$O/loader.bin"
cp "$W/loader.elf" "$O/"
${X}size "$W/loader.elf"
