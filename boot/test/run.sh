#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 저장 칩 로더의 시험. 맥에서 돌린다(시험 칩은 맥의 HFS+ 로 만들고, 짓기와 QEMU 는 가상머신에서 한다). 1분쯤.
# 결과 폴더(out/boot/test)에 화면 그림 screen 이 남는다.
set -euo pipefail
L="$(cd "$(dirname "$0")/../.." && pwd)"; T="$L/out/boot/test"; mkdir -p "$T"; rm -f "$T"/*
vm() { LIMA_HOME="$L/vm" "$L/tools/lima/bin/limactl" shell ios3gs -- bash -euo pipefail -c "$1"; }
vm "cd '$L/boot'; W=\$(mktemp -d); X=arm-linux-gnueabihf-; S='-march=armv7-a -mfloat-abi=soft -c'
\${X}gcc \$S -DSIZE=0x30000 -o \$W/p.o test/payload.S; \${X}objcopy -O binary \$W/p.o \$W/zimage
\${X}gcc -march=armv7-a -mfpu=neon -c -o \$W/shim.o ../port/loader/shim.S; \${X}ld -Ttext=0x41000000 -o \$W/shim.elf \$W/shim.o; \${X}objcopy -O binary \$W/shim.elf \$W/shim
for d in '' -DWRONG; do \${X}gcc \$S \$d -o \$W/x.o test/pre.S; \${X}ld -Ttext=0x5E000000 -o \$W/x.elf \$W/x.o 2>/dev/null; \${X}objcopy -O binary \$W/x.elf '$T/'\$([ -n \"\$d\" ] && echo wrong || echo pre); done
head -c 1500 /dev/urandom > \$W/tail; (printf '\\320\\015\\376\\355'; cat \$W/tail) > \$W/dtb
python3 -I ../port/loader/pack.py \$W/shim \$W/dtb \$W/zimage '$T/boot' >/dev/null
DEF=-DPAPER ./build.sh \$W/paper >/dev/null 2>&1; cp \$W/paper/loader.bin '$T/paper.bin'
for b in fake nodma dead nodata dmabusy; do ( D=-DFAKE; [ \$b = fake ] || D=\"-DFAKE -DBAD=\\\"\$b\\\"\"; DEF=\"\$D\" ./build.sh \$W/\$b >/dev/null 2>\$W/\$b.log || { cat \$W/\$b.log; exit 1; }; cp \$W/\$b/loader.bin '$T/'\$b.bin ) & done; wait
rm -r \$W"
# 칩에 넣을 묶음: 온전한 것, 꼬리표 없는 것, 가운데 한 바이트가 다른 것, 뒤가 잘린 것, 꼬리표는 맞지만 묶음이 아닌 것
python3 -I - "$L/boot" "$T" <<'E'
import sys
sys.path.insert(0, sys.argv[1]); sys.dont_write_bytecode = True
import pack
at = lambda n: sys.argv[2] + "/boot" + n
raw = pack.read(at(""))
good = pack.seal(raw)
bad = bytearray(good); bad[len(raw) // 2] ^= 1
for n, b in (("-raw", raw), ("-bad", bad), ("-short", good[:-8192]), ("-odd", pack.seal(raw[4:]))):
    open(at(n), "wb").write(b)
E
python3 -I "$L/boot/pack.py" seal "$T/boot" "$T/boot-good" > /dev/null; python3 -I "$L/boot/pack.py" check "$T/boot-good"
if python3 -I "$L/boot/pack.py" check "$T/boot-bad" 2> /dev/null; then echo "망가진 묶음을 맞다고 했다"; exit 1; fi
python3 -I "$L/nand/files.py" --selftest "$T"
with() { python3 -I "$L/boot/pack.py" test "$T/$1.bin" "$T/$2" "$T/boot" "${@:3}" > /dev/null; }     # 함께 보낸 묶음을 켜는 것
alone() { python3 -I "$L/boot/pack.py" boot "$T/paper.bin" "$T/paper-$1" "${@:2}" > /dev/null; }        # 칩의 묶음을 켜는 것
with paper paper-frag frag; with paper paper-none usr/none; with paper paper-both boot-bad boot-good
alone second usr/none boot-bad boot-good; alone first boot-good boot-bad; alone junk frag boot-raw boot-short boot-bad boot-odd
for b in fake nodma dead nodata dmabusy; do with $b fake-$b some/file; done
vm "python3 -I '$L/boot/test/qemu.py' '$T'"
