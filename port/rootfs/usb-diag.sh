#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# 3GS 리눅스의 첫 프로그램. USB 시리얼(ttyGS0)에 셸을 열고, 화면에는 상태 한 줄만 고쳐 쓴다.
# USB 가 맥에 잡히지 않으면 방법 넷을 차례로 해 보고, 다 안 되면 진단값을 화면에 찍는다(사진으로 본다).
export PATH=/bin:/sbin:/usr/bin:/usr/sbin HOME=/root TERM=linux
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mkdir -p /dev/pts
mount -t devpts devpts /dev/pts 2>/dev/null
mount -t debugfs debugfs /sys/kernel/debug 2>/dev/null
mount -t tmpfs tmpfs /tmp
hostname iphone3gs

USB=86100000.usb
DRV=/sys/bus/platform/drivers/dwc2

echo
echo "  iPhone 3GS  -  Linux $(uname -r)"
echo "  $(sed -n 's/^model name.*: //p' /proc/cpuinfo)"
echo "  mem $(awk '/MemTotal/ { print $2 }' /proc/meminfo) kB"
echo

dmesg -n 4	# 커널 글자가 아래 표를 밀어내지 않게 한다
P=/sys/module/dwc2/parameters
state() { cat /sys/class/udc/*/state 2>/dev/null || echo "no controller"; }
up() { cut -d. -f1 /proc/uptime; }
n() { grep -c "$1" /tmp/log; }

# 화면 한 줄은 40자다. 넘치면 \r 로 고쳐 쓰지 못하고 줄이 쌓인다.
try() {	# 번호 이름 PIO SINGLE 다시걸기
	if [ "$1" != 1 ]; then
		echo $USB > $DRV/unbind
		echo "$3" > $P/s5l_pio
		echo "$4" > $P/s5l_single
		echo "$5" > $P/s5l_rearm
		sleep 1
		echo $USB > $DRV/bind
	fi
	i=0
	while [ $i -lt 12 ]; do
		s=$(state)
		printf '\r%s %s: %-14s up %s ' "$1" "$2" "$s" "$(up)"
		[ "$s" = configured ] && break
		i=$((i + 1))
		sleep 1
	done
	dmesg -c > /tmp/log
	cat /tmp/log >> /tmp/boot.log
	# r 리셋, e 고속 연결, s 첫 요청 도착, c 해석한 요청, a 주소 받음, x 메모리 전송 오류
	printf '\r%s %s r%s e%s s%s c%s a%s x%s      \n' "$1" "$2" "$(n USBRst)" "$(n 'new device')" \
		"$(n 'Setup/Timeout')" "$(n 'ctrl Type')" "$(n 'new address')" "$(n AHBErr)"
	[ "$s" = configured ]
}

r() { devmem 0x86100$1 32 | sed 's/^0x//'; }
dump() {
	sed -n 's/.*: ibss /B /p; s/.*: iBSS gate/P/p' /tmp/boot.log
	echo "id $(r 040) ahb $(r 008) cfg $(r 00c)"
	echo "hw $(r 044) $(r 048) $(r 04c)"
	echo "h4 $(r 050) otg $(r 000)"
	echo "st $(r 014) dcf $(r 800) dct $(r 804)"
	echo "o0 $(r b00) $(r b10) $(r b14)"
	echo "rx $(r 024) tx $(r 028) ds $(r 808)"
	grep -E "DxEPINT|ctrl Type" /tmp/boot.log | sed 's/.*: //' | cut -c1-39 | sort | uniq -c | sort -rn | head -4 | cut -c4-42
}

ok=0
if   try 1 "pio     " 1 0 1; then ok=1
elif try 2 "dma     " 0 0 1; then ok=2
elif try 3 "dma one " 0 1 1; then ok=3
elif try 4 "pio once" 1 0 0; then ok=4
fi
echo $ok > /tmp/usb-method

if [ $ok = 0 ]; then
	dump
	echo "USB FAILED. Please take a photo."
	while true; do sleep 60; done
fi

echo "  USB OK (method $ok)"
echo
# 셸은 연결된 뒤에만 연다. 미리 열어 두면 dwc2 를 떼는 일이 포트가 닫히기를 영원히 기다린다(2026-12-13 첫 시도가 그렇게 멈췄다).
(
	while true; do
		[ -c /dev/ttyGS0 ] && getty -n -l /bin/sh -L 115200 ttyGS0 vt100 2>/dev/null
		sleep 1
	done
) &
while true; do
	printf '\r  usb %-14s up %ss ' "$(state)" "$(up)"
	sleep 5
done
