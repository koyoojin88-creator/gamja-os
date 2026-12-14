#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 자기 3GS 의 iOS 에서 터치 펌웨어와 보정값을 꺼낸다(맥). 결과: dl/ios-mt/{n88-touch.fw,cal.bin,proxcal.bin}
# 꺼낸 것은 애플 파일이라 밖에 나눠 주지 않는다.
#   폰: 탈옥돼 있고 OpenSSH 와 ldid(Cydia 의 Link Identity Editor)가 있어야 한다. iOS 6.1.6 에서 해 봤다.
#   맥: Xcode, iproxy(libusbmuxd). iproxy 자리는 IPROXY, SSH 키는 KEY 로 바꾼다. 키가 없으면 폰의 root 비밀번호를 한 번 묻는다.
# 폰에는 작은 읽기 프로그램(ios-reg/)을 /tmp 에 잠깐 올렸다가 지운다. 그 밖에는 읽기만 한다.
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"; O="$R/dl/ios-mt"; KEY="${KEY:-$HOME/.ssh/iphone3gs_rsa}"
IPROXY="${IPROXY:-$(command -v iproxy || echo "$R/../kit/bin/macos/iproxy")}"
die() { echo "$*" >&2; exit 1; }
[ -x "$IPROXY" ] || die "iproxy 가 없다. libusbmuxd 를 깔거나 IPROXY 로 자리를 알려 준다"
W="$(mktemp -d /tmp/gamja.XXXXXX)"; P=; M="$W/s"
PORT=$(python3 -I -c 'import socket; s = socket.socket(); s.bind(("", 0)); print(s.getsockname()[1])')   # 비어 있는 포트
S="ssh -p $PORT -o HostKeyAlias=iphone3gs -o StrictHostKeyChecking=accept-new -o ControlPath=$M -o ConnectTimeout=8 -o UserKnownHostsFile=$HOME/.ssh/known_hosts_iphone3gs -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa -o KexAlgorithms=+diffie-hellman-group14-sha1,diffie-hellman-group1-sha1"
trap '$S -O exit root@127.0.0.1 2>/dev/null; [ -n "$P" ] && kill $P 2>/dev/null; rm -rf "$W"' EXIT
trap 'exit 1' INT TERM
mkdir -p "$O"

sh "$R/touch/ios-reg/build.sh" "$W" || die "읽기 프로그램을 짓지 못했다(Xcode 가 있어야 한다)"

echo "3GS 가 iOS 로 켜져 USB 로 붙기를 기다린다(30분까지)"
end=$(( $(date +%s) + 1800 ))
until ioreg -p IOUSB -l -w0 | grep -qE '"idProduct" = 4756$'; do
  [ "$(date +%s)" -lt "$end" ] || die "30분 안에 iOS 로 켜지지 않았다"
  sleep 2
done
"$IPROXY" "$PORT:22" >/dev/null 2>&1 & P=$!
sleep 1; kill -0 $P 2>/dev/null || die "iproxy 가 바로 끝났다"
if [ -f "$KEY" ]; then A="-i $KEY -o BatchMode=yes"; tries=60; else A=; tries=3; fi
n=0
until $S $A -o ControlMaster=yes -o ControlPersist=300 root@127.0.0.1 true 2>"$W/err"; do   # 켜진 직후에는 sshd 가 늦게 뜬다
  n=$((n + 1)); [ $n -lt $tries ] || die "SSH 가 안 된다: $(cat "$W/err")"
  sleep 4
done
S2="$S root@127.0.0.1"
echo "SSH 됨"

$S2 'cat /usr/share/firmware/multitouch/N88.mtprops' > "$W/N88.mtprops" || die "N88.mtprops 를 읽지 못했다"
$S2 'cat > /tmp/regdump && chmod 755 /tmp/regdump && ldid -S /tmp/regdump' < "$W/regdump" || die "읽기 프로그램을 올리지 못했다. 폰에 ldid 가 있는지 본다"
$S2 '/tmp/regdump IODeviceTree:/arm-io/spi1/multi-touch; e=$?; rm -f /tmp/regdump; exit $e' > "$W/reg.xml" || die "보정값을 읽지 못했다"
python3 -I "$R/touch/extract.py" "$W" || exit 1
cp "$W/N88.mtprops" "$W/reg.xml" "$W/n88-touch.fw" "$W/cal.bin" "$W/proxcal.bin" "$O/"
echo "됐다: $O. 이제 os/build.sh 를 돌리면 시스템에 같이 들어간다"
