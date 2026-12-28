#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 음악 앱을 화면 관리자, 진짜 소리 프로그램(흉내 회로)과 함께 돌린다. run.sh 가 부른다. 인자: 시스템 사본이 든 폴더, 그림을 둘 폴더
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"; C="$1"; S="$2/music"; mkdir -p "$S"; FAIL=0
export TZ=KST-9 FAKE="$C/fake"; mkdir -p "$FAKE"
gcc -std=gnu11 -D_GNU_SOURCE -g -O1 -pthread -static -o "$C/os/sound" "$H/../sound/sound.c" "$H/../sound/mp3.c" "$H/../sound/test/fake.c" -lm || exit 1
sudo mount -t tmpfs -o mode=1777 none /tmp; sudo mkdir -p /os; sudo mount --bind "$C/os" /os
WM_HEADLESS=1 /os/wm 2> "$S/wm.log" & W=$!
c() { echo "$1" > /tmp/wm.cmd; sleep "${2:-0.6}"; }
tap() { c "touch down $1 $2" 0.05; c "touch up $1 $2"; }
sleep 2.5
# 음악: 빈 목록 → 골라 냄 → 멈춤과 이어 내기 → 볼륨 버튼 → 종이 울리면 멈춘 것이 됨 → 화면을 꺼도 다음 곡으로 → 마지막 곡에서 그침 → 풀 수 없는 곡은 건너뜀
mu() { echo "음악 시험 실패: $*"; cat /tmp/music.play /tmp/music.state /tmp/sound.log; FAIL=1; }
ms() { read -r _ s p t _ < /tmp/music.state; [ "$s" = "$1" ] && [ "$p" -ge "$2" ] && [ "$p" -le "$3" ] || mu "$4: $s $p"; grep "위반:" /tmp/sound.log && mu "$4: 위반"; }
song() { [ "$(sed -n 2p /tmp/music.play)" = "/tmp/music/$1.mp3" ] || mu "$2: 다른 곡"; }
stays() { [ "$(grep -c '^music: 깊은 잠 막음' "$S/wm.log") $(grep -c '^music: 깊은 잠 막지 않음' "$S/wm.log")" = "$1" ] || mu "$2: 깊은 잠 막기"; }
c "launch music"; c "shot $S/u1-empty.ppm" 0.3; tap 160 192; [ -e /tmp/music.play ] && mu "곡이 없는데 냄"
mkdir -p /tmp/music; M="$H/../sound/test/mp3"; cp "$M/44k.mp3" "/tmp/music/가 첫 곡.mp3"; cp "$M/48k.mp3" "/tmp/music/나 아주 긴 이름을 가진 둘째 곡이라서 한 줄에 다 들어가지 않는 노래 (라이브).mp3"; cp "$M/22k.mp3" /tmp/music/.in-0
for i in 1 2 3 4 5 6; do head -c 3000 /dev/zero > "/tmp/music/하 못 푸는 곡 $i.mp3"; done; sleep 2.3; c "shot $S/u2-list.ppm" 0.2
tap 160 290; sleep 0.9; song "가 첫 곡" 고르기; ms play 300 1700 내기; stays "1 0" 내기; c "shot $S/u3-play.ppm" 0.1; tap 160 192; ms cut 500 2300 멈춤; P=$p; stays "1 1" 멈춤; c "shot $S/u4-pause.ppm" 0.2
c "key prev"; [ "$(cat /tmp/music.vol)" = -36 ] || mu "볼륨 위"; c "key next" 0.2; c "key next"; [ "$(cat /tmp/music.vol)" = -44 ] || mu "볼륨 아래"
tap 160 192; [ "$(sed -n 1p /tmp/music.play | cut -d' ' -f2)" -ge "$P" ] || mu "이어 내는 자리"; c "sound bell" 0.7; sleep 2; ms cut "$P" 2700 "종이 끼어듦"; stays "2 2" "종이 끼어듦"
tap 160 292; c "key power"; sleep 4; song "나 아주 긴 이름을 가진 둘째 곡이라서 한 줄에 다 들어가지 않는 노래 (라이브)" "화면을 꺼도 다음 곡"; ms play 100 1600 "다음 곡"; c "key power"; c "shot $S/u5-next.ppm" 0.1
sleep 5; song "하 못 푸는 곡 6" "못 푸는 곡 건너뛰기"; ms bad 0 0 "못 푸는 곡"; stays "3 3" "마지막 곡 뒤"; c "shot $S/u6-end.ppm" 0.2
c "touch down 160 440" 0.05; c "touch move 160 380" 0.05; c "touch move 160 300" 0.05; c "touch up 160 300"; c "shot $S/u7-scroll.ppm" 0.2
c quit; wait $W; r=$?; [ $r = 0 ] || mu "화면 관리자 끝 코드 $r"
[ "$(cat "$FAKE/state")" = off ] || mu "켜 둔 채 끝남"
[ $FAIL = 0 ] && echo "음악 시험 통과" || cat "$S/wm.log"; exit $FAIL
