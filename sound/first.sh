#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 이어폰으로 첫 소리(폰에서 돌린다, /tmp/snd 가 있어야 한다). 가장 작은 소리부터 다섯 번, 사이마다 2초 쉰다.
# 몇 번 들렸는지로 어느 크기부터 들리는지 가린다. 이어폰은 귀에 끼지 않는다.
S=/tmp/snd
trap '$S off >/dev/null' EXIT
$S on | tail -1
for db in ${*:--60 -45 -30 -15 0}; do
	echo "== $db dB"
	$S tone $db || { echo "실패해서 멈춘다"; exit 1; }
	sleep 2
done
