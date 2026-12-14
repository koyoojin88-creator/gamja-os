#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 3GS 가 iOS 로 켜지기를 기다렸다가 터치 펌웨어 설정(mtprops)과 부팅 기록을 USB SSH 로 꺼낸다. 폰에는 아무것도 쓰지 않는다.
# 꺼낸 것은 애플 파일이라 밖에 나눠 주지 않는다. 결과: dl/ios-mt/
# 폰은 탈옥돼 있고 OpenSSH 가 깔려 있어야 한다. IPROXY(libusbmuxd)와 SSH 키 자리는 환경 변수로 바꾼다.
R="$(cd "$(dirname "$0")/.." && pwd)"; O="$R/dl/ios-mt"; mkdir -p "$O"
IPROXY="${IPROXY:-$(command -v iproxy || echo "$R/../kit/bin/macos/iproxy")}"; KEY="${KEY:-$HOME/.ssh/iphone3gs_rsa}"
end=$(( $(date +%s) + 1800 ))
until ioreg -p IOUSB -l -w0 | grep -qE '"idProduct" = 4756$'; do
  [ "$(date +%s)" -lt "$end" ] || { echo "30분 안에 iOS 로 켜지지 않았다"; exit 1; }
  sleep 2
done
echo "$(date +%T) iOS 로 켜짐"
"$IPROXY" 2222:22 >/dev/null 2>&1 & P=$!
trap 'kill $P 2>/dev/null' EXIT
S="ssh -p 2222 -i $KEY -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$HOME/.ssh/known_hosts_iphone3gs -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa -o KexAlgorithms=+diffie-hellman-group14-sha1 root@127.0.0.1"
n=0
until $S true 2>"$O/ssh.err"; do
  n=$((n + 1)); [ $n -lt 60 ] || { echo "SSH 가 안 된다"; cat "$O/ssh.err"; exit 1; }
  sleep 4
done
echo "$(date +%T) SSH 됨"
$S 'ls -l /usr/share/firmware/multitouch/ /usr/share/firmware/ 2>&1; ls -d /System/Library/Extensions/*ultitouch* 2>&1; which ioreg dmesg syslog' | tee "$O/list.txt"
$S 'tar cf - /usr/share/firmware/multitouch /System/Library/Extensions/*ultitouch* 2>/dev/null' > "$O/mt.tar"
$S 'dmesg 2>/dev/null' > "$O/dmesg.txt"
ls -l "$O"; echo "$(date +%T) 끝"
