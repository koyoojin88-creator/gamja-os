#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 가상머신에서 화면 없이 화면 관리자와 앱을 돌려 그림을 떠 본다. 인자: 결과 폴더(build.sh 와 같은 곳)
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"; O="$1/test"; S="$O/shots"; mkdir -p "$S"
export TZ=KST-9
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/power_test" "$H/test/power_test.c" && "$O/power_test" 2>/dev/null || { echo "전원 돌보기 시험 실패"; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/limit_test" "$H/test/limit_test.c" && "$O/limit_test" || { echo "USB 한도 시험 실패"; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/map_test" "$H/test/map_test.c" && "$O/map_test" || { echo "터치 클럭 시험 실패"; exit 1; }
sudo mkdir -p /os && sudo mount --bind "$O/os" /os
mkdir -p "$O/os/apps/crash"; printf '고장 시험\n' > "$O/os/apps/crash/name"
# 와이파이 프로그램 자리에 넣는 흉내. 신호를 받으면 1초 뒤에 끝난다. /tmp/wifi-demo 에 적은 코드로 스스로 끝날 수도 있다
cat > "$O/os/wifi/wifi" <<'E'
#!/bin/bash
echo "켬 $*" >> /tmp/wifi-runs; trap 'sleep 1; echo 끔 >> /tmp/wifi-runs; exit 0' TERM
s() { printf '%-7s\n' "$1" > /tmp/wifi.state; }
s start; sleep 0.3; s join; sleep 0.3
[ -s /tmp/wifi-demo ] && { r=$(cat /tmp/wifi-demo); [ "$r" = kill ] && kill -9 $$; exit "$r"; }
s "on -52"; while :; do sleep 0.1; done
E
chmod 755 "$O/os/wifi/wifi"; rm -f "$O/os/wifi/key.bin" /tmp/wifi-runs /tmp/wifi-demo
gcc -std=gnu11 -D_GNU_SOURCE -g -static -o "$O/os/apps/crash/app" "$H/test/crash.c" "$H/ui.c" -lm
WM_SPLASH_SHOT="$S/0-splash.ppm" WM_HEADLESS=1 /os/wm 2> "$S/wm.log" & W=$!
c() { echo "$1" > /tmp/wm.cmd; sleep "${2:-0.6}"; }
sleep 2.5
c "shot $S/1-home.ppm"; c "key next"; c "shot $S/2-home-next.ppm"
c "launch clock"; c "shot $S/3-clock.ppm"; c "key next"; c "shot $S/4-clock-analog.ppm"
echo "63 3821 412 620 989 318 2" > /tmp/battery-demo	# 꾸민 값: 63% 3.82V 충전 중
c "key home"; c "launch status" 4; c "shot $S/5-status.ppm"; rm -f /tmp/battery-demo; c "shot $S/5-status-nobat.ppm" 6; c "shot $S/5-status-nobat.ppm"
c "launch crash" 1.2; c "shot $S/6-after-crash.ppm"
c "key power"; c "shot $S/7-off.ppm"; c "key home"; c "shot $S/8-on.ppm"
c "launch nothere"; c "shot $S/9-missing.ppm"
# 터치: 홈에서 그림판 아이콘(고장 시험 앱 때문에 둘째 줄 첫 칸)을 눌러 열고, 한 줄 긋고, 시계에서 누르고 쓸어넘긴다
tap() { c "touch down $1 $2" 0.05; c "touch up $1 $2"; }
tap 60 196; c "shot $S/t1-tap-opens.ppm"
c "touch down 40 100" 0.05; for i in $(seq 1 12); do c "touch move $((40 + i * 20)) $((100 + i * 22))" 0.03; done; c "touch up 280 364"; tap 130 450; c "touch down 60 300" 0.05; c "touch move 250 300" 0.05; c "touch up 250 300"; c "shot $S/t2-draw.ppm"
c "key home"; c "shot $S/t3-home.ppm"
# 와이파이: 열쇠 없음 → 켜짐 → 화면을 끄면 쉬고 켜면 다시 → 끄기 → 틀린 열쇠 → 죽으면 다시 띄움
bad() { echo "와이파이 시험 실패: $*"; cat /tmp/wifi-runs; FAIL=1; }
is() { [ "$(tr -d ' ' < /tmp/wifi.state)" = "$1" ] || bad "$2: 상태 $(cat /tmp/wifi.state)"; }
runs() { [ "$(cut -d' ' -f1 /tmp/wifi-runs | tr '\n' ' ')" = "$1" ] || bad "$2"; }
FAIL=0; c "launch wifi"; is off 처음; c "shot $S/w1-off.ppm"; tap 160 344; is nokey "열쇠 없음"; c "shot $S/w2-nokey.ppm"
: > "$O/os/wifi/key.bin"; tap 160 344; c "shot $S/w3-join.ppm" 1; is on-52 켬; c "shot $S/w4-addr.ppm"
sudo ip link add wlan0 type dummy; sudo ip addr add 10.9.0.2/24 dev wlan0; sudo ip link set wlan0 up; sudo ip route add default via 10.9.0.1 dev wlan0 metric 9999
c "shot $S/w5-on.ppm" 1; c "shot $S/w5-on.ppm"; sudo ip link del wlan0
c "key power" 1.6; is rest "화면 끔"; runs "켬 끔 " "화면을 껐는데 안 끝남"; c "key power" 0.2; is start "화면 켠 직후"; runs "켬 끔 " "화면을 켜자마자 띄움"; sleep 1.6; is on-52 "화면 켬"
c "key power" 0.2; c "key power" 2.4; is on-52 "빨리 껐다 켬"; runs "켬 끔 켬 끔 켬 " "빨리 껐다 켬"
tap 160 344; is off "끄는 중"; sleep 1; is off 끔; c "key power"; c "key power" 1; is off "꺼 둔 채 화면"; runs "켬 끔 켬 끔 켬 끔 " "껐는데 다시 뜸"
echo 4 > /tmp/wifi-demo; tap 160 344; sleep 1; is fail4 "틀린 열쇠"; c "shot $S/w6-badkey.ppm"
echo kill > /tmp/wifi-demo; tap 160 344; sleep 0.6; is wait1 죽음; c "shot $S/w7-wait.ppm"; : > /tmp/wifi-demo; sleep 2.5; is on-52 "죽은 뒤 다시"
[ "$(grep -c "켬 /os/wifi/fw.bin /os/wifi/nvram.bin /os/wifi/key.bin /os/wifi/udhcpc.sh" /tmp/wifi-runs)" = 6 ] || bad "부른 꼴이나 횟수"; c "key home"
# 전광판: 결과 폴더에 board.txt 가 있으면 카드를 하나씩 넘기며 뜬다(꾸민 값은 os/apps/board/board-demo.sh)
if [ -f "$O/board.txt" ]; then
	cp "$O/board.txt" /tmp/board.txt; c "launch board" 1.2
	for i in $(seq -w 1 "$(grep -c ^CARD "$O/board.txt")"); do c "shot $S/b$i.ppm" 0.3; c "key next" 0.8; done
fi
kill -0 $W && echo "화면 관리자 살아 있음"; ps -o rss=,args= --ppid $W
c quit; wait $W; echo "wm 끝 코드 $?"; cat "$S/wm.log"
[ "$(tail -1 /tmp/wifi-runs)" = 끔 ] || bad "화면 관리자가 끝나도 남음"; [ $FAIL = 0 ] && echo "와이파이 시험 통과"
sudo umount /os; rm -f "$O/os/apps/crash/app" "$O/os/apps/crash/name"; rmdir "$O/os/apps/crash"; exit $FAIL
