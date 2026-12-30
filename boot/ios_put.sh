#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 꼬리표를 붙인 부팅 묶음을 자기 3GS 의 iOS 시스템 영역에 두 벌 넣는다(맥). 폰의 저장 칩에 쓰는 것은 iOS 다.
#   sh boot/ios_put.sh look            넣기 전 상태만 본다
#   sh boot/ios_put.sh put 묶음         /gamja/a 와 /gamja/b 로 넣고 되읽어 sha1 을 견준다. 이미 있으면 멈춘다
#   sh boot/ios_put.sh check 묶음       든 것을 되읽어 견주기만 한다
#   sh boot/ios_put.sh remove          두 파일과 폴더를 지운다(되돌리기)
#   sh boot/ios_put.sh halt            iOS 를 바르게 닫고 전원을 끈다
# 묶음에는 이 폰의 비밀값과 애플 펌웨어가 들어 있을 수 있다. 자기 폰에만 넣는다.
# USB 가 안 잡히면 HOST=<폰의 와이파이 주소> 를 앞에 붙인다.
set -u
umask 077
R="$(cd "$(dirname "$0")/.." && pwd)"; O="$R/out/boot"
case "${1:-}" in look | put | check | remove | halt) ;; *) sed -n '3,10p' "$0"; exit 1 ;; esac
. "$R/touch/ios-reg/ssh.sh"
D=/gamja

same() { # 폰의 파일이 맥의 것과 같은가
	[ "$($S2 "openssl sha1 < $D/$1" | sed 's/.*= *//')" = "$SUM" ] || die "$D/$1 이 맥의 것과 다르다"
	echo "$D/$1: sha1 이 같다"
}
load() {
	[ -f "${1:-}" ] || die "묶음을 적는다"
	python3 -I "$R/boot/pack.py" check "$1" || die "꼬리표를 붙인 묶음이 아니다"
	SUM=$(openssl sha1 < "$1" | sed 's/.*= *//'); SIZE=$(wc -c < "$1" | tr -d ' ')
}
look() { $S2 mount | grep ' on / '; $S2 'df -k /' | tail -1; $S2 "ls -la $D 2>&1"; }

case "$1" in
look) look ;;
put)
	load "${2:-}"
	$S2 "[ ! -e $D ]" || die "$D 가 이미 있다. 먼저 check 나 remove 를 한다"
	free=$($S2 'df -k /' | awk 'END { print $4 }')
	case "$free" in '' | *[!0-9]*) die "빈 자리를 읽지 못했다" ;; esac
	[ $((SIZE * 2 / 1024 + 20480)) -lt "$free" ] || die "빈 자리가 모자란다(${free}KB)"
	$S2 "mkdir -m 700 $D" || die "$D 를 만들지 못했다"
	for f in a b; do
		$S2 "umask 077; cat > $D/$f.part && sync" < "$2" || die "$f 를 보내지 못했다. remove 로 지운다"
		same "$f.part"
		$S2 "mv $D/$f.part $D/$f && chmod 600 $D/$f && sync" || die "$f 의 이름을 바꾸지 못했다"
	done
	same a; same b; look ;;
check) load "${2:-}"; same a; same b; look ;;
remove) $S2 "rm -f $D/a $D/b $D/a.part $D/b.part; rmdir $D; sync; ls -d $D 2>&1" ;;
halt) $S2 'sync; sync; halt' ;;
esac
