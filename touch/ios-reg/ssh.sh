# SPDX-License-Identifier: GPL-3.0-or-later
# iOS 로 켜진 3GS 에 USB 로 SSH 를 여는 공통 부분. fetch_ios.sh 들이 읽어 들인다(R 과 O 를 먼저 정해 둔다).
# 끝나면 "$S2 '명령'" 으로 폰에서 명령을 돌릴 수 있고, reg <등록부 경로> 가 장치 등록부를 XML 로 찍는다.
# USB 가 안 잡히면 HOST 에 폰의 와이파이 주소를 준다. 이때는 전에 저장해 둔 폰의 열쇠와 맞을 때만 붙는다.
HOST="${HOST:-}"
KEY="${KEY:-$HOME/.ssh/iphone3gs_rsa}"
IPROXY="${IPROXY:-$(command -v iproxy || echo "$R/../kit/bin/macos/iproxy")}"
die() { echo "$*" >&2; exit 1; }
[ -n "$HOST" ] || [ -x "$IPROXY" ] || die "iproxy 가 없다. libusbmuxd 를 깔거나 IPROXY 로 자리를 알려 준다"
W="$(mktemp -d /tmp/gamja.XXXXXX)"; P=; M="$W/s"
PORT=$(python3 -I -c 'import socket; s = socket.socket(); s.bind(("", 0)); print(s.getsockname()[1])')   # 비어 있는 포트
NEW=accept-new
if [ -n "$HOST" ]; then PORT=22 NEW=yes; fi
S="ssh -p $PORT -o HostKeyAlias=iphone3gs -o StrictHostKeyChecking=$NEW -o ControlPath=$M -o ConnectTimeout=8 -o UserKnownHostsFile=$HOME/.ssh/known_hosts_iphone3gs -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa -o KexAlgorithms=+diffie-hellman-group14-sha1,diffie-hellman-group1-sha1"
trap '$S -O exit root@${HOST:-127.0.0.1} 2>/dev/null; [ -n "$P" ] && kill $P 2>/dev/null; rm -rf "$W"' EXIT
trap 'exit 1' INT TERM
mkdir -p "$O"

sh "$R/touch/ios-reg/build.sh" "$W" || die "읽기 프로그램을 짓지 못했다(Xcode 가 있어야 한다)"

if [ -z "$HOST" ]; then
echo "3GS 가 iOS 로 켜져 USB 로 붙기를 기다린다(30분까지)"
end=$(( $(date +%s) + 1800 ))
until ioreg -p IOUSB -l -w0 | grep -qE '"idProduct" = 4756$'; do
  [ "$(date +%s)" -lt "$end" ] || die "30분 안에 iOS 로 켜지지 않았다"
  sleep 2
done
"$IPROXY" "$PORT:22" >/dev/null 2>&1 & P=$!
sleep 1; kill -0 $P 2>/dev/null || die "iproxy 가 바로 끝났다"
fi
if [ -f "$KEY" ]; then A="-i $KEY -o BatchMode=yes"; tries=60; else A=; tries=3; fi
n=0
until $S $A -o ControlMaster=yes -o ControlPersist=300 root@${HOST:-127.0.0.1} true 2>"$W/err"; do   # 켜진 직후에는 sshd 가 늦게 뜬다
  n=$((n + 1)); [ $n -lt $tries ] || die "SSH 가 안 된다: $(cat "$W/err")"
  sleep 4
done
S2="$S root@${HOST:-127.0.0.1}"
echo "SSH 됨"

reg() {	# 작은 읽기 프로그램을 /tmp 에 잠깐 올렸다가 지운다
	$S2 'cat > /tmp/regdump && chmod 755 /tmp/regdump && ldid -S /tmp/regdump' < "$W/regdump" || die "읽기 프로그램을 올리지 못했다. 폰에 ldid 가 있는지 본다"
	$S2 "/tmp/regdump $1; e=\$?; rm -f /tmp/regdump; exit \$e"
}
