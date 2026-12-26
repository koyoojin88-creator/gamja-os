#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 켜져 있는 감자 OS 를 새 부팅 묶음으로 갈아탄다(맥에서 실행, DFU 필요 없음). 인자: 부팅 묶음(없으면 out/3gs-linux.bin)
# 폰의 저장장치는 건드리지 않는다. 새 커널이 안 뜨면 홈+전원 버튼을 길게 눌러 끄고 DFU 부터 다시 한다.
set -e
L="$(cd "$(dirname "$0")/.." && pwd)"
SH="python3 -I $L/port/boot/sh3gs.py"
B="${1:-$L/out/3gs-linux.bin}"
$SH --push "$B" /tmp/new.bin
$SH "/os/kexec -l /tmp/new.bin && cat /sys/kernel/kexec_loaded" | tee /dev/stderr | grep -q '^1' || { echo "폰이 새 커널을 받지 않았다"; exit 1; }
OLD=$($SH 'cat /proc/sys/kernel/random/boot_id' | tr -d '\r' | grep -E '^[0-9a-f-]{36}$')
# 화면 관리자를 먼저 끝낸다. 전원 돌보기도 함께 끝나며 USB 한도를 낮춘다
$SH "[ -p /tmp/wm.cmd ] && pidof wm >/dev/null && echo quit > /tmp/wm.cmd; (sleep 3; i=0; while pidof wm >/dev/null && [ \$i -lt 10 ]; do sleep 1; i=\$((i+1)); done; /os/kexec -e) </dev/null >/dev/null 2>&1 &"
echo "넘어간다"
sleep 5
i=0
while [ $i -lt 6 ]; do
	NEW=$($SH --wait 15 'cat /proc/sys/kernel/random/boot_id' 2>/dev/null | tr -d '\r' | grep -E '^[0-9a-f-]{36}$' || true)
	if [ -n "$NEW" ] && [ "$NEW" != "$OLD" ]; then
		$SH "date -u -s @$(date +%s) >/dev/null; uname -v; uptime"
		echo "새 커널로 켜졌다"
		exit 0
	fi
	i=$((i + 1)); sleep 2
done
echo "새 커널이 USB 에 나타나지 않는다"
exit 1
