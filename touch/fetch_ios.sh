#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 자기 3GS 의 iOS 에서 터치 펌웨어와 보정값을 꺼낸다(맥). 결과: dl/ios-mt/{n88-touch.fw,cal.bin,proxcal.bin}
# 꺼낸 것은 애플 파일이라 밖에 나눠 주지 않는다.
#   폰: 탈옥돼 있고 OpenSSH 와 ldid(Cydia 의 Link Identity Editor)가 있어야 한다. iOS 6.1.6 에서 해 봤다.
#   맥: Xcode, iproxy(libusbmuxd). iproxy 자리는 IPROXY, SSH 키는 KEY 로 바꾼다. 키가 없으면 폰의 root 비밀번호를 한 번 묻는다.
# 폰에는 작은 읽기 프로그램(ios-reg/)을 /tmp 에 잠깐 올렸다가 지운다. 그 밖에는 읽기만 한다.
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"; O="$R/dl/ios-mt"
. "$R/touch/ios-reg/ssh.sh"

$S2 'cat /usr/share/firmware/multitouch/N88.mtprops' > "$W/N88.mtprops" || die "N88.mtprops 를 읽지 못했다"
reg IODeviceTree:/arm-io/spi1/multi-touch > "$W/reg.xml" || die "보정값을 읽지 못했다"
python3 -I "$R/touch/extract.py" "$W" || exit 1
cp "$W/N88.mtprops" "$W/reg.xml" "$W/n88-touch.fw" "$W/cal.bin" "$W/proxcal.bin" "$O/"
echo "됐다: $O. 이제 os/build.sh 를 돌리면 시스템에 같이 들어간다"
