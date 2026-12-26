#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 지은 시스템을 USB 로 켜져 있는 3GS 에 올리고 화면 관리자를 다시 띄운다(맥에서 실행). 폰을 끄면 사라진다.
set -e
L="$(cd "$(dirname "$0")/.." && pwd)"
SH="python3 -I $L/port/boot/sh3gs.py"
T="$L/out/os/os.tgz"
COPYFILE_DISABLE=1 tar --no-xattrs -C "$L/out/os/arm" -czf "$T" os
$SH --push "$T" /tmp/os.tgz
# 도는 프로그램 파일은 덮어쓸 수 없으니 먼저 멈춘다. 와이파이를 끄고 끝나느라 몇 초 늦을 수 있다
$SH "[ -p /tmp/wm.cmd ] && pidof wm >/dev/null && echo quit > /tmp/wm.cmd; sleep 1
i=0; while pidof wm >/dev/null && [ \$i -lt 12 ]; do sleep 1; i=\$((i+1)); done
date -u -s @$(date +%s) >/dev/null
tar xzf /tmp/os.tgz -C /
: > /tmp/wm.log
setsid /os/run </dev/null >/dev/null 2>&1 &
sleep 2; ps | grep -E '/os|home' | grep -v grep; cat /tmp/wm.log; date"
