#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 맥에서 만든 공유기 열쇠를 USB 로 켜져 있는 폰에 올린다(맥에서 실행). 먼저 wifi/key.py 로 열쇠를 만든다. 인자 off 를 주면 폰에서 지운다.
# 폰에는 메모리에만 있어 전원이 끊기거나 커널을 갈아타면 사라진다. 부팅 묶음에는 넣지 않는다.
set -e
L="$(cd "$(dirname "$0")/.." && pwd)"
SH="python3 -I $L/port/boot/sh3gs.py"
if [ "$1" = off ]; then
	$SH "rm -f /os/wifi/key.bin"
	echo "폰에서 열쇠를 지웠다"
	exit 0
fi
[ -f "$L/out/wifi/key.bin" ] || { echo "열쇠가 없다. 먼저 python3 -I wifi/key.py"; exit 1; }
$SH "mkdir -p /os/wifi && chmod 700 /os/wifi" && $SH --push "$L/out/wifi/key.bin" /os/wifi/key.bin >/dev/null
$SH "chmod 600 /os/wifi/key.bin"
echo "열쇠를 올렸다. 폰의 와이파이 앱에서 켠다"
