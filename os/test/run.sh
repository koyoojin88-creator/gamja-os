#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 가상머신에서 화면 없이 화면 관리자와 앱을 돌려 그림을 떠 본다. 인자: 결과 폴더(build.sh 와 같은 곳)
# 음악 시험(music.sh)은 따로 떼어 한꺼번에 돌린다. 둘은 /tmp 와 /os 와 프로세스 목록을 나눠 갖지 않는다. 둘째 인자 main 이나 music 을 주면 그것만 돈다.
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"; O="$1/test"; S="$O/shots"; mkdir -p "$S"
alone() { sudo unshare -mpf --mount-proc sudo -u "$(id -un)" bash "$@"; }
if [ "${2:-all}" != in ]; then
	C="$(mktemp -d -p /var/tmp)"; cp -r "$O/os" "$C/os"; r=0; m=""
	if [ "${2:-all}" != main ]; then alone "$H/test/music.sh" "$C" "$S" > "$C/log" 2>&1 & m=$!; fi
	if [ "${2:-all}" != music ]; then alone "$0" "$1" in || r=1; fi
	if [ -n "$m" ]; then wait $m || r=1; cat "$C/log"; fi
	rm -rf "$C"; exit $r
fi
sudo mount -t tmpfs -o mode=1777 none /tmp
export TZ=KST-9
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/power_test" "$H/test/power_test.c" && "$O/power_test" 2>/dev/null || { echo "전원 돌보기 시험 실패"; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/limit_test" "$H/test/limit_test.c" && "$O/limit_test" || { echo "USB 한도 시험 실패"; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/map_test" "$H/test/map_test.c" && "$O/map_test" || { echo "터치 클럭 시험 실패"; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -O2 -Wall -I"$H" -o "$O/alarm_test" "$H/test/alarm_test.c" && "$O/alarm_test" || { echo "전원 칩 알람 시험 실패"; exit 1; }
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
# 소리 프로그램은 진짜 sound.c 에 흉내 회로를 이은 것이다. 소리는 나지 않는다
export FAKE="$(mktemp -d)"
gcc -std=gnu11 -D_GNU_SOURCE -g -O1 -pthread -static -o "$O/os/sound" "$H/../sound/sound.c" "$H/../sound/mp3.c" "$H/../sound/test/fake.c" -lm || exit 1
rm -f /tmp/clock.alarm /tmp/wm.wake; TIMER_TEST="1000 2 2" WM_SPLASH_SHOT="$S/0-splash.ppm" WM_HEADLESS=1 /os/wm 2> "$S/wm.log" & W=$!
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
# 소리: 냄 → 그만 → 새로 냄 → 죽으면 회로를 끔 → 멈춰 있으면 죽이고 끔 → 모르는 이름 → 화면을 꺼도 끝까지 → 뒤에 있는 앱
sb() { echo "소리 시험 실패: $*"; cat /tmp/sound.log; FAIL=1; }
st() { [ "$(cat $FAKE/state)$(wc -c < $FAKE/runs)" = "$1" ] || sb "$2: $(cat $FAKE/state)$(wc -c < $FAKE/runs)"; grep "위반:" /tmp/sound.log && sb "$2: 위반"; }
long() { [ "$(stat -c %s $FAKE/out)" -gt 240000 ] || sb "$1: 끝까지 안 남"; }
c "sound bell" 0.6; st on1 냄; sleep 1.6; st off1 "다 냄"; long 냄
c "sound bell" 0.6; c "sound stop" 0.5; st off2 그만; c "sound stop" 0.3; st off2 "안 내는데 그만"
c "sound bell" 0.6; c "sound bell" 0.6; st on4 "새로 냄"; sleep 1.6; st off4 "새로 낸 것이 끝남"; long "새로 냄"
c "sound bell" 0.6; pkill -9 -x sound; sleep 0.5; st off6 "죽은 뒤 끔"
c "sound bell" 0.6; pkill -STOP -x sound; c "sound bell" 1.5; st on7 "멈춘 것을 기다림"; sleep 1.2; st on9 "죽이고 끄고 새로 냄"; sleep 1.6; st off9 끝남
c "sound nope" 0.3; st off9 "모르는 이름"; c "sound off" 0.3; st off9 "off 는 밖에서 못 부름"
c "sound bell" 0.6; c "key power" 1.8; st off10 "화면을 꺼도"; long "화면을 꺼도"; c "key power"
mkdir -p "$O/os/apps/ring"; printf '소리 시험\n' > "$O/os/apps/ring/name"	# 여기서 만든다. 먼저 있으면 홈의 아이콘 자리가 밀린다
gcc -std=gnu11 -D_GNU_SOURCE -g -static -o "$O/os/apps/ring/app" "$H/test/ring.c" "$H/ui.c" -lm || FAIL=1
c "launch ring"; c "key home" 1.1; st on11 "뒤에 있는 앱"; sleep 1.6; st off11 "뒤에 있는 앱 끝"
# 타이머(1분을 1초로, 종은 두 번까지): 멈추면 안 울림 → 앱이 뒤에 있고 화면이 꺼져도 끝나면 화면을 켜고 울림 → 버튼에 꺼짐 → 아무도 안 끄면 스스로 끄고 화면도 끔 → 그만
F0=$FAIL; tm() { echo "타이머 시험 실패: $*"; cat "$S/wm.log"; FAIL=1; }
black() { c "shot $S/m0.ppm" 0.3; [ "$(tail -c 460800 "$S/m0.ppm" | tr -d '\0' | wc -c)" = 0 ]; }
stay() { [ "$(grep -c '^clock: 깊은 잠 막음' "$S/wm.log") $(grep -c '^clock: 깊은 잠 막지 않음' "$S/wm.log")" = "$1" ] || tm "$2: 깊은 잠 막기"; }
c "launch clock"; tap 240 459; c "shot $S/m1-set.ppm"; tap 122 348; tap 122 348; c "shot $S/m2-five.ppm" 0.2; stay "0 0" "시작 전"
tap 160 402; c "shot $S/m3-run.ppm" 0.3; stay "1 0" 시작; tap 237 402; stay "1 1" 멈춤; c "shot $S/m4-pause.ppm"; sleep 5; st off11 "멈췄는데 울림"
tap 237 402; c "key home"; c "key power"; black || tm "화면이 안 꺼짐"; st off11 "일찍 울림"; sleep 3.2; st on12 "뒤에서 안 울림"; black && tm "화면이 안 켜짐"; c "shot $S/m5-ring.ppm" 0.2
c "key next" 0.5; st off12 "버튼에 안 꺼짐"; c "shot $S/m6-stopped.ppm"; black && tm "버튼으로 껐는데 화면도 꺼짐"; stay "2 2" "끈 뒤"
tap 160 402; c "key power"; sleep 5.4; st on13 "화면 끈 채"; black && tm "두 번째에 화면이 안 켜짐"; sleep 8.5; st off14 "스스로 안 끝남"; black || tm "아무도 안 만졌는데 화면이 켜진 채"; stay "3 3" "스스로 끝난 뒤"
c "key power"; c "shot $S/m7-ended.ppm"; tap 160 402; tap 80 459; c "shot $S/m8-tab.ppm"; tap 240 459; tap 80 402; sleep 5; st off14 "그만뒀는데 울림"; stay "4 4" 그만; [ $FAIL = "$F0" ] && echo "타이머 시험 통과"
# 알람: 화면에서 맞추고 켬 → 화면이 꺼져 있어도 때가 되면 켜고 울림 → 버튼에 꺼짐 → 매일이면 다음 날로 → 스스로 끝남 → 너무 늦었으면 안 울림 → 앱이 죽어도 다시 떠서 울림
F0=$FAIL; am() { echo "알람 시험 실패: $*"; cat /tmp/clock.alarm "$S/wm.log"; FAIL=1; }
al() { [ "$(cut -d' ' -f1-4 /tmp/clock.alarm)" = "$1" ] || am "$2: $(cat /tmp/clock.alarm)"; }
at() { [ "$(cut -d' ' -f5 /tmp/clock.alarm)" = "$(date -d "$1" +%s)" ] || am "$2: $(cat /tmp/clock.alarm)"; }
due() { A=$(cut -d' ' -f5 /tmp/clock.alarm); }
when() { sleep "$(python3 -c "import time; print(max(0, $A + 0.9 - time.time()))")"; }	# 종은 1.8초 난다. 시키고 몇 초 뒤가 아니라 울릴 때에서 0.9초 뒤에 본다
relaunch() { echo "$1" > /tmp/clock.alarm; pkill -x -f clock; sleep 0.4; c "launch clock"; tap 160 459; }	# 맞춘 것을 파일로 넣고 앱을 새로 띄운다
c "launch clock"; tap 160 459; c "shot $S/n1-off.ppm" 0.2; tap 237 240; tap 46 288; tap 274 288; tap 198 288; al "0 8 1 0" "시각 바꾸기"
tap 160 336; tap 160 402; al "1 8 1 1" 켬; h=$(date +%H%M); at "$([ "${h#0}" -lt 801 ] && echo today || echo tomorrow) 08:01" "다음 차례"; c "shot $S/n2-on.ppm" 0.2; tap 80 459; c "shot $S/n3-tab.ppm" 0.2; tap 160 459
grep -q '^clock: [0-9]*초 뒤에 깨우기' "$S/wm.log" || am "화면 관리자에 안 맡김"; [ "$(cat /tmp/wm.wake)" = clock ] || am "맡긴 앱을 안 적음"
tap 160 402; al "0 8 1 1" 끔; grep -q '^clock: 깨우기 없음' "$S/wm.log" || am "안 거둠"; [ -s /tmp/wm.wake ] && am "거뒀는데 적혀 있음"; stay "4 4" "알람은 깊은 잠을 막지 않는다"
r=$(date -d '+3 hours' '+%-H %-M'); relaunch "1 $r 1 $(($(date +%s) + 5))"; due; c "key home"; c "key power"; black || am "화면이 안 꺼짐"; st off14 "일찍 울림"; when; st on15 "안 울림"; black && am "화면이 안 켜짐"; c "shot $S/n4-ring.ppm" 0.2; stay "5 4" "울리는 동안"
c "key next" 0.5; st off15 "버튼에 안 꺼짐"; al "1 $r 1" "매일이면 켜진 채"; [ "$(cut -d' ' -f5 /tmp/clock.alarm)" -gt "$(($(date +%s) + 9000))" ] || am "다음 차례로 안 넘어감"; stay "5 5" "끈 뒤"
relaunch "1 $r 0 $(($(date +%s) + 4))"; due; c "key power"; when; st on16 "한 번짜리"; sleep 9; st off17 "스스로 안 끝남"; black || am "화면이 켜진 채"; al "0 $r 0" "한 번이면 꺼짐"; c "key power"; c "shot $S/n5-ended.ppm"; black && am "버튼에 안 켜짐"
relaunch "1 $r 0 $(($(date +%s) - 700))"; sleep 1; st off17 "늦었는데 울림"; al "0 $r 0" "늦은 것"; c "shot $S/n6-late.ppm"
relaunch "1 $r 0 $(($(date +%s) + 16))"; due; c "key home" 10.5; pkill -9 -x -f clock; when; st on18 "죽은 뒤 안 울림"; c "key next" 0.5; st off18 "다시 뜬 것이 안 꺼짐"
[ $FAIL = "$F0" ] && echo "알람 시험 통과"
# 화면을 막 켰으면 0.6초 쉬었다 낸다. 그사이 그만두면 안 낸다
c "key power" 0.3; c "key power" 0.05; c "sound bell" 0.3; st off18 "화면을 켜자마자 냄"; sleep 0.6; st on19 "늦춘 소리가 안 남"; sleep 1.8; st off19 "늦춘 소리 끝"
c "key power" 0.3; c "key power" 0.05; c "sound bell" 0.1; c "sound stop" 1.2; st off19 "그만뒀는데 냄"
# 전광판: 결과 폴더에 board.txt 가 있으면 카드를 하나씩 넘기며 뜬다(꾸민 값은 os/apps/board/board-demo.sh)
if [ -f "$O/board.txt" ]; then
	cp "$O/board.txt" /tmp/board.txt; c "launch board" 1.2
	for i in $(seq -w 1 "$(grep -c ^CARD "$O/board.txt")"); do c "shot $S/b$i.ppm" 0.3; c "key next" 0.8; done
fi
# 전광판이 와이파이로 값을 받아 오는 것: 앱이 뒤에 있으면 쉼 → 받음 → 깨진 글과 오류는 버림 → 와이파이가 없으면 쉼
cat > /tmp/board-srv.py <<'E'
import http.server, time
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        m = open("/tmp/board-mode").read().strip(); open("/tmp/board-hits", "a").write(m + "\n")
        b = f"TIME\t{int(time.time()) - (100 if m == 'old' else 0)}\nCARD\t{m}\nP\t와이파이로 받은 글\n".encode()
        s.send_response(500 if m == "err" else 200); s.end_headers(); s.wfile.write(b[:-3] if m == "cut" else b"<html>\n" if m == "html" else b)
    def log_message(s, *a): pass
http.server.HTTPServer(("127.0.0.1", 8436), H).serve_forever()
E
no() { echo "전광판 시험 실패: $*"; cat /tmp/board-hits; FAIL=1; }
got() { grep -q "^CARD	$1$" /tmp/board.txt || no "$2"; }
: > /tmp/board-hits; echo old > /tmp/board-mode; python3 /tmp/board-srv.py & B=$!
sudo ip link add wlan0 type dummy; sudo ip addr add 10.9.0.2/24 dev wlan0; sudo ip link set wlan0 up; sudo ip route add default via 10.9.0.1 dev wlan0 metric 9999
printf 'TIME\t1\nCARD\tusb\nP\tx\n' > /tmp/board.txt; echo "http://127.0.0.1:8436/x" > /tmp/board.url
c "key home" 1.5; [ -s /tmp/board-hits ] && no "뒤에 있는데 받음"
c "launch board" 2; got old "못 받음"; c "shot $S/b-wifi.ppm"
for m in cut html err; do echo $m > /tmp/board-mode; sleep 11; grep -q "^$m$" /tmp/board-hits || no "$m: 다시 안 물음"; got old "$m 을 받아들임"; done
echo new > /tmp/board-mode; sleep 11; got new "다시 못 받음"; n=$(wc -l < /tmp/board-hits); sleep 11; [ "$(wc -l < /tmp/board-hits)" = "$n" ] || no "1분이 안 됐는데 또 받음"
sudo ip link del wlan0; printf 'TIME\t1\nCARD\tusb\nP\tx\n' > /tmp/board.txt; sleep 11; got usb "와이파이가 없는데 받음"
kill $B; rm -f /tmp/board.url /tmp/board.new /tmp/board-*; [ $FAIL = 0 ] && echo "전광판 받기 시험 통과"
kill -0 $W && echo "화면 관리자 살아 있음"; ps -o rss=,args= --ppid $W
c "sound bell" 0.6; c quit; wait $W; echo "wm 끝 코드 $?"; cat "$S/wm.log"
# 열쇠가 있으면 화면 관리자가 뜰 때 와이파이도 저절로 켜진다(열쇠가 없을 때 꺼진 채 시작하는 것은 위의 '처음')
echo "1 $r 1 $(($(date +%s) + 9000))" > /tmp/clock.alarm; echo clock > /tmp/wm.wake
n=$(wc -l < /tmp/wifi-runs); WM_HEADLESS=1 /os/wm 2> "$S/wm2.log" & W=$!
sleep 1.2; is start "다시 뜬 직후"; [ "$(wc -l < /tmp/wifi-runs)" = "$n" ] || bad "시작 화면 동안 띄움"; sleep 2.6; is on-52 "켤 때 저절로"; c quit; wait $W; echo "wm 다시 끝 코드 $?"; grep -q "^clock: [89][0-9]*초 뒤에 깨우기" "$S/wm2.log" || am "다시 떴는데 알람을 잊음"; rm -f /tmp/clock.alarm /tmp/wm.wake
[ "$(tail -1 /tmp/wifi-runs)" = 끔 ] || bad "화면 관리자가 끝나도 남음"; [ $FAIL = 0 ] && echo "와이파이 시험 통과"
st off20 "화면 관리자가 끝나도 남음"; [ $FAIL = 0 ] && echo "소리 시험 통과"
sudo umount /os; rm -f "$O/os/apps/crash/app" "$O/os/apps/crash/name"; rmdir "$O/os/apps/crash"; rm -f "$O/os/apps/ring/app" "$O/os/apps/ring/name"; rmdir "$O/os/apps/ring"; exit $FAIL
