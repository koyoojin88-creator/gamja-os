#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 공유기가 준 주소를 wlan0 에 넣는다. busybox udhcpc 가 부른다: udhcpc -i wlan0 -s /경로/udhcpc.sh
# 주소, 밖으로 나가는 길, 이름 서버만 받는다. 공유기가 보낸 다른 값(이름, 부팅 파일 따위)은 쓰지 않고, 주소를 기록에 찍지 않는다.
case "$1" in
deconfig)
	ip addr flush dev "$interface"
	: > /etc/resolv.conf ;;
bound|renew)
	# 기간만 늘어난 것이면 주소를 건드리지 않는다. 지웠다 넣으면 열려 있던 연결이 끊길 수 있다
	if ! ip addr show dev "$interface" | grep -q "inet $ip/"; then
		ip addr flush dev "$interface"
		ip addr add "$ip/${mask:-24}" dev "$interface" || exit 1
	fi
	for r in $router; do ip route replace default via "$r" dev "$interface" && break; done
	for d in $dns; do echo "nameserver $d"; done > /etc/resolv.conf
	echo "주소 받음($1), 기간 ${lease:-모름}초" ;;
esac
exit 0
