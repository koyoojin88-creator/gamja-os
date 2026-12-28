#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 흉내 칩(fake.c)으로 와이파이 프로그램을 시험한다. 가상머신 안에서 돈다. 인자: [시험 이름 ...](없으면 모두)
# 시험마다 /tmp 와 네트워크를 따로 두고 한꺼번에 돌린다. 신호는 어디로도 나가지 않는다. 1분쯤 걸린다.
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"
ALL="tools basic inet lease busy drop again cut stall held deaf refuse absent fuzz1 fuzz2 fuzz3"

if [ "${1:-}" != --one ]; then
	B=$(mktemp -d -p /var/tmp); chmod 755 "$B"; trap 'sudo rm -rf "$B"' EXIT
	for p in wifi wl; do
		gcc -std=gnu11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$B/$p" "$H/$p.c" "$H/chip.c" "$H/test/fake.c" || exit 1
	done
	gcc -std=gnu11 -D_GNU_SOURCE -DSECOND=20 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$B/wifi-fast" "$H/wifi.c" "$H/chip.c" "$H/test/fake.c" || exit 1
	python3 -I - "$B" <<-'P'
		import os, random, struct, sys
		b = sys.argv[1]; random.seed(1)
		open(b + "/fw.bin", "wb").write(random.randbytes(200123))
		open(b + "/nvram.bin", "wb").write(b"boardtype=1\0macaddr=02:00:00:00:00:07\0")
		open(b + "/key.bin", "wb").write(struct.pack("<I32s", 4, b"test") + bytes((i * 7 + 1) & 255 for i in range(32)))
	P
	for t in ${*:-$ALL}; do sudo unshare -m bash "$0" --one "$t" "$B" > "$B/$t.out" 2>&1 & done; wait
	bad=0
	for t in ${*:-$ALL}; do cat "$B/$t.out"; grep -q "^통과 $t" "$B/$t.out" || bad=1; done
	[ $bad = 0 ] && echo "모두 통과" || echo "실패가 있음"
	exit $bad
fi

T=$2 B=$3 N=wt$2 A=wa$2; export FAKE_AP=/run/netns/$A
mount -t tmpfs none /tmp
for n in $N $A; do
	ip netns add $n; ip -n $n link set lo up
	ip netns exec $n sysctl -qw net.ipv6.conf.all.disable_ipv6=1 net.ipv6.conf.default.disable_ipv6=1
done
W=; end() { [ -n "$W" ] && kill -9 $W 2>/dev/null; ip netns pids $A | xargs -r kill 2>/dev/null; ip netns del $N; ip netns del $A; }
trap end EXIT
fail() { echo "실패 $T: $*"; tail -n "${LINES_:-40}" /tmp/log; exit 1; }
until_() { local n=$(($1 * 10)); shift; while ! "$@" >/dev/null 2>&1; do [ $((n--)) -gt 0 ] || return 1; sleep 0.1; done; }
P=wifi; X=; begin() { ip netns exec $N "$B/$P" "$B/fw.bin" "$B/nvram.bin" "$B/key.bin" $X > /tmp/log 2>&1 & W=$!; until_ 10 test -p /tmp/fake.cmd || fail "안 뜸"; }
f() { echo "$*" > /tmp/fake.cmd; }
up() { [ "$(ip netns exec $N cat /sys/class/net/wlan0/carrier)" = 1 ]; }
down() { ! up; }
addr() {	# 공유기 쪽과 폰 쪽에 고정 주소를 준다
	until_ 10 ip -n $A link show ap0 || fail "ap0 없음"
	ip -n $A addr add 10.9.0.1/24 dev ap0; ip -n $A link set ap0 up
	until_ 10 up || fail "안 붙음"
	ip -n $N addr add 10.9.0.2/24 dev wlan0
}
png() { ip netns exec $N ping -q -W 1 "$@" 10.9.0.1 | tee /tmp/ping | grep -q " 0% packet loss"; }
joins() { grep -c "[0-9] 붙음(" /tmp/log; }
boots() { grep -c "흉내: 켬" /tmp/log; }
quit_() { kill -TERM $W; wait $W; local r=$?; W=; [ $r = "${1:-0}" ] || fail "끝 코드 $r"; }
begin_() { begin; addr; png -c 3 -i 0.1 || fail "첫 핑"; }

case $T in
tools)
	for c in ask country join; do
		k=; [ $c = join ] && k=$B/key.bin
		ip netns exec $N "$B/wl" $c "$B/fw.bin" "$B/nvram.bin" $k > /tmp/log 2>&1 || fail "wl $c 끝 코드 $?"
		cat /tmp/log >> /tmp/all
	done
	ip netns exec $N "$B/wl" ram > /tmp/log 2>&1 || fail "wl ram"; cat /tmp/all >> /tmp/log
	grep "되풀이 \|가만히\|붙었다\|끊겼다" /tmp/log ;;
basic)
	begin
	until_ 10 ip -n $A link show ap0; ip -n $A addr add 10.9.0.1/24 dev ap0; ip -n $A link set ap0 up
	printf 'start 10.9.0.50\nend 10.9.0.60\ninterface ap0\nlease_file /tmp/leases\npidfile /tmp/d.pid\noption subnet 255.255.255.0\noption router 10.9.0.1\n' > /tmp/d.conf; touch /tmp/leases
	ip netns exec $A busybox udhcpd -f /tmp/d.conf > /tmp/d.log 2>&1 &
	until_ 10 up || fail "안 붙음"
	printf '#!/bin/sh\n[ "$1" = bound ] && ip addr add $ip/24 dev $interface\nexit 0\n' > /tmp/s; chmod 755 /tmp/s
	ip netns exec $N busybox udhcpc -i wlan0 -n -q -s /tmp/s > /tmp/c.log 2>&1 || fail "주소를 못 받음 $(cat /tmp/c.log)"
	png -c 300 -i 0.01 || fail "핑 $(cat /tmp/ping)"; tail -1 /tmp/ping
	png -c 100 -i 0.01 -s 1472 -M do || fail "큰 핑 $(cat /tmp/ping)"
	# 양쪽으로 8MB 씩 한꺼번에
	head -c 8000000 /dev/urandom > /tmp/x
	ip netns exec $A busybox nc -l -p 5000 < /tmp/x > /tmp/y & S=$!; sleep 0.3
	t=$(date +%s%N); ip netns exec $N timeout 60 python3 -I -c '
import socket, threading
s = socket.create_connection(("10.9.0.1", 5000)); d = open("/tmp/x", "rb").read(); g = bytearray()
def r():
    while len(g) < len(d): g.extend(s.recv(65536))
h = threading.Thread(target=r); h.start(); s.sendall(d); h.join(); s.shutdown(1); raise SystemExit(g != d)' || fail "8MB 를 주고받기"
	wait $S; cmp /tmp/x /tmp/y || fail "보낸 것이 다름"; echo "8MB 씩 양쪽 $((($(date +%s%N) - t) / 1000000))ms, 같음"
	c0=$(awk '{print $14+$15}' /proc/$W/stat); sleep 5; c1=$(awk '{print $14+$15}' /proc/$W/stat); echo "가만히 5초에 CPU $((c1 - c0))0ms"
	[ $((c1 - c0)) -le 1 ] || fail "가만히 있는데 CPU 를 씀"
	ip netns exec $N "$B/wifi" "$B/fw.bin" "$B/nvram.bin" "$B/key.bin" > /tmp/two 2>&1; [ $? = 1 ] || fail "두 번째 프로그램을 막지 못함"
	[ "$(boots)$(joins)" = 11 ] || fail "도중에 끊김"
	quit_; ip -n $N link show wlan0 >/dev/null 2>&1 && fail "wlan0 이 남음" ;;
inet)	# 받은 주소로 공유기 너머(10.8.0.1)의 이름 서버와 웹 서버까지 간다. 이름도 숫자도 가짜이고 밖으로 나가지 않는다
	: > /tmp/resolv; mount --bind /tmp/resolv /etc/resolv.conf || fail "이름 서버 파일"
	begin
	until_ 10 ip -n $A link show ap0; ip -n $A addr add 10.9.0.1/24 dev ap0; ip -n $A link set ap0 up; ip -n $A addr add 10.8.0.1/32 dev lo
	printf 'start 10.9.0.50\nend 10.9.0.60\ninterface ap0\nlease_file /tmp/leases\npidfile /tmp/d.pid\noption subnet 255.255.255.0\noption router 10.9.0.1\noption dns 10.8.0.1\noption lease 20\n' > /tmp/d.conf; touch /tmp/leases
	ip netns exec $A busybox udhcpd -f /tmp/d.conf > /tmp/d.log 2>&1 &
	mkdir /tmp/www; head -c 20000 /dev/urandom | base64 > /tmp/www/text
	ip netns exec $A busybox httpd -f -p 10.8.0.1:80 -h /tmp/www &
	ip netns exec $A python3 -I -c '
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("10.8.0.1", 53))
while True:
    q, a = s.recvfrom(512); e = 12
    while q[e]: e += q[e] + 1
    e += 5; ok = q[e - 4:e - 2] == b"\0\1"
    s.sendto(q[:2] + b"\x81\x80\0\1" + (b"\0\1" if ok else b"\0\0") + b"\0" * 4 + q[12:e] + (b"\xc0\x0c\0\1\0\1\0\0\0\x3c\0\4" + bytes([10, 8, 0, 1]) if ok else b""), a)' &
	until_ 10 up || fail "안 붙음"
	ip netns exec $N busybox udhcpc -f -i wlan0 -t 6 -T 1 -s "$H/udhcpc.sh" > /tmp/c.log 2>&1 & c=$!
	until_ 10 grep -q "주소 받음(bound)" /tmp/c.log || fail "주소를 못 받음 $(cat /tmp/c.log)"
	[ "$(cat /etc/resolv.conf)" = "nameserver 10.8.0.1" ] || fail "이름 서버 $(cat /etc/resolv.conf)"
	get() { ip netns exec $N busybox wget -q -T 5 -O /tmp/got http://text.test/text && cmp /tmp/got /tmp/www/text; }
	get || fail "글을 못 받음"
	ip netns exec $N ip monitor addr > /tmp/mon & m=$!
	until_ 15 grep -q "주소 받음(renew)" /tmp/c.log || fail "기간을 늘리지 못함 $(cat /tmp/c.log)"
	kill $m; grep -q "Deleted.*10\.9\." /tmp/mon && fail "기간을 늘리며 주소를 지움"
	get || fail "기간을 늘린 뒤 글을 못 받음"
	f drop; until_ 3 down; until_ 15 up || fail "다시 못 붙음"; get || fail "다시 붙은 뒤 글을 못 받음"
	kill $c; quit_; grep "주소 받음" /tmp/c.log | sort | uniq -c
	[ "$(cat /tmp/wifi.state)" = "on -40 " ] || fail "상태 $(cat /tmp/wifi.state)" ;;
lease)	# 감자 OS 에서처럼 프로그램이 udhcpc 를 띄운다. 다시 붙을 때 주소를 지우지 않고, 장치가 사라지면 새로 받고, 끝나면 함께 끝난다
	: > /tmp/resolv; mount --bind /tmp/resolv /etc/resolv.conf || fail "이름 서버 파일"
	mkdir /tmp/bin; ln -s "$(command -v busybox)" /tmp/bin/udhcpc; PATH=/tmp/bin:$PATH; X="$H/udhcpc.sh"; begin
	until_ 10 ip -n $A link show ap0; ip -n $A addr add 10.9.0.1/24 dev ap0; ip -n $A link set ap0 up
	printf 'start 10.9.0.50\nend 10.9.0.60\ninterface ap0\nlease_file /tmp/leases\npidfile /tmp/d.pid\noption subnet 255.255.255.0\noption router 10.9.0.1\n' > /tmp/d.conf; touch /tmp/leases
	ip netns exec $A busybox udhcpd -f /tmp/d.conf > /tmp/d.log 2>&1 &
	is() { [ "$(tr -d " " < /tmp/wifi.state)" = "$1" ]; }; dh() { pgrep -P $W udhcpc; }
	until_ 15 grep -q "주소 받음(bound)" /tmp/log || fail "주소를 못 받음"; until_ 3 is on-40 || fail "상태 $(cat /tmp/wifi.state)"; png -c 3 -i 0.1 || fail "핑"
	d=$(dh); ip netns exec $N ip monitor addr > /tmp/mon & m=$!
	f drop; until_ 3 is wait2 || fail "끊긴 상태 $(cat /tmp/wifi.state)"; until_ 15 grep -q "주소 받음(renew)" /tmp/log || fail "다시 붙어 묻지 않음"; png -c 3 -i 0.1 || fail "다시 붙은 뒤 핑"
	kill $m; grep -q "Deleted.*10\.9\." /tmp/mon && fail "다시 붙으며 주소를 지움"; [ "$d" = "$(dh)" ] || fail "udhcpc 가 바뀜"
	ip -n $N link del wlan0; until_ 20 sh -c '[ $(grep -c "주소 받음(bound)" /tmp/log) = 2 ]' || fail "장치가 사라진 뒤 주소를 못 받음"; png -c 3 -i 0.1 || fail "새 장치로 핑"
	d=$(dh); quit_; kill -0 $d 2>/dev/null && fail "udhcpc 가 남음"; grep -c "주소 받음" /tmp/log ;;
busy)	# 집 공유기에서는 2초마다 남의 글이 온다. 글이 끊이지 않아도 신호 세기를 묻고 상태를 바꾼다
	is() { [ "$(tr -d " " < /tmp/wifi.state)" = "$1" ]; }
	begin; addr; ip netns exec $A ping -q -i 0.5 10.9.0.2 > /dev/null & sleep 1
	until_ 12 is on-40 || fail "상태 $(cat /tmp/wifi.state)"
	f rssi -70; until_ 14 is on-70 || fail "글이 오는 동안 신호 세기를 다시 묻지 않음 $(cat /tmp/wifi.state)"
	png -c 5 -i 0.05 || fail "핑"; [ "$(boots)$(joins)" = 11 ] || fail "도중에 끊김"; quit_ ;;
drop)
	begin_
	for i in 1 2 3; do f drop; until_ 3 down || fail "끊긴 것을 모름"; until_ 15 up || fail "다시 못 붙음"; png -c 5 -i 0.05 || fail "다시 붙은 뒤 핑"; done
	n=$(joins)$(boots); f odd; sleep 0.5; png -c 20 -i 0.02 || fail "엉뚱한 글 뒤 핑"; [ "$n" = "$(joins)$(boots)" ] || fail "엉뚱한 글에 끊김"
	rx() { ip netns exec $N cat /sys/class/net/wlan0/statistics/rx_packets; }
	n=$(rx); f slow 10; f drop; until_ 5 down; until_ 30 up || fail "늦은 답에 못 붙음"; f slow 0
	[ $(($(rx) - n)) -ge 600 ] || fail "답을 기다리는 동안 온 자료를 잃음: $(($(rx) - n))"	# 명령 열다섯 남짓마다 마흔 개
	png -c 5 -i 0.05 || fail "늦은 답 뒤 핑"; quit_
	grep -q "버린 글 21$" /tmp/log || fail "엉뚱한 글 21개를 다 버리지 않음" ;;
again)	# 스스로 끊기를 되풀이한다. 쉬는 시간이 1, 2, 4, 8, 16초로 늘고 8초부터는 칩을 껐다 켠다
	export WIFI_DROP=1; begin; addr; until_ 50 sh -c '[ $(grep -c "[0-9] 붙음(" /tmp/log) = 6 ]' || fail "여섯 번 못 붙음"
	png -c 3 -i 0.05 || fail "핑"; [ "$(boots)" = 3 ] || fail "켠 횟수 $(boots)"; quit_ ;;
cut)
	begin_
	f cut; until_ 3 down || fail "깨진 머리를 모름"; until_ 15 up || fail "다시 못 붙음"; png -c 5 -i 0.05 || fail "핑"
	f long; until_ 3 down || fail "긴 글을 모름"; until_ 15 up || fail "다시 못 붙음"
	f failx 1; until_ 3 down || fail "끊긴 전송을 모름"; until_ 15 up || fail "다시 못 붙음"; png -c 5 -i 0.05 || fail "핑"
	ip -n $N link del wlan0; until_ 20 up || fail "wlan0 을 다시 못 만듦"; ip -n $N addr add 10.9.0.2/24 dev wlan0; png -c 5 -i 0.05 || fail "핑"
	[ "$(boots)" = 5 ] || fail "켠 횟수 $(boots)"; quit_ ;;
stall)
	begin_; f stall 1; ip netns exec $N ping -q -i 0.05 -c 200 10.9.0.1 > /dev/null &
	until_ 45 down || fail "막힌 것을 모름"; f stall 0; until_ 15 up || fail "다시 못 붙음"; png -c 5 -i 0.05 || fail "핑"; quit_ ;;
held)
	begin_; f held 1; sleep 0.3; ip netns exec $N ping -q -i 0.05 -W 5 -c 20 10.9.0.1 > /tmp/h & h=$!; sleep 2; f held 0; wait $h
	grep -q " 0% packet loss" /tmp/h || fail "기다린 글을 잃음 $(cat /tmp/h)"; [ "$(boots)$(joins)" = 11 ] || fail "끊김"; quit_ ;;
deaf)
	begin_; f deaf 1; until_ 45 down || fail "멈춘 펌웨어를 모름"; f deaf 0; until_ 15 up || fail "다시 못 붙음"; png -c 5 -i 0.05 || fail "핑"
	f deaf 1; sleep 0.2; t=$(date +%s); quit_; [ $(($(date +%s) - t)) -le 3 ] || fail "끝내는 데 오래 걸림" ;;
refuse)
	begin; f badkey 1; wait $W; r=$?; W=; [ $r = 4 ] || fail "틀린 열쇠의 끝 코드 $r"; [ "$(grep -c "못 붙음" /tmp/log)" = 2 ] || fail "두 번이 아님"
	cp /tmp/log /tmp/log1; rm /tmp/fake.cmd; begin; f xz 1; wait $W; r=$?; W=; [ $r = 3 ] || fail "나라가 다른 때의 끝 코드 $r"
	grep -q "[0-9] 붙음(" /tmp/log && fail "나라 없이 붙음"
	cat /tmp/log1 >> /tmp/log; rm /tmp/fake.cmd; begin; addr; f badkey 1; f drop; sleep 12; kill -0 $W || fail "붙어 본 열쇠인데 그만둠"; f badkey 0; until_ 30 up || fail "다시 못 붙음"; quit_ ;;
absent)
	begin; f dead 2; f absent 1; sleep 20; grep "초 뒤 다시" /tmp/log | cut -c16- | tr '\n' ' '; echo
	tail -3 /tmp/log | grep -q "흉내: 끔" || fail "쉬는 동안 켜 둠"
	t=$(date +%s%N); quit_; [ $((($(date +%s%N) - t) / 1000000)) -le 1500 ] || fail "쉬는 동안 신호에 늦음"
	rm /tmp/fake.cmd; begin; f absent 1; sleep 3; f absent 0; until_ 15 up || fail "공유기가 돌아왔는데 못 붙음"; quit_ ;;
fuzz*)
	P=wifi-fast; export FAKE_SEED=${T#fuzz}; begin_; f fuzz $((FAKE_SEED * FAKE_SEED * 3))
	for i in $(seq 1 25); do kill -0 $W 2>/dev/null || fail "죽음"; ip netns exec $N ping -q -f -c 300 -w 1 10.9.0.1 >/dev/null 2>&1; sleep 0.3; done
	f fuzz 0; until_ 80 up || fail "망가뜨리기를 멈췄는데 못 붙음"; sleep 1; until_ 20 png -c 5 -i 0.05 || fail "핑"
	quit_; echo "망가뜨린 글 속에서 켬 $(boots)번, 붙음 $(joins)번, $(grep -o "보낸 글 .*" /tmp/log | tail -1)" ;;
esac
grep -q "위반:\|Sanitizer\|runtime error" /tmp/log && { grep -m5 -A12 "위반:\|Sanitizer\|runtime error" /tmp/log; fail "위반이 있음"; }
grep "흉내: 켬\|흉내: 끔" /tmp/log | tail -1 | grep -q "끔" || fail "켜 둔 채 끝남"
grep -aqi "02:00:00\|test\b" /tmp/log && fail "기록에 이름이나 주소가 있음"
echo "통과 $T"
