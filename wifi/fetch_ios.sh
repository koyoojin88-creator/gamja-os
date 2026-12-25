#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 자기 3GS 의 iOS 에서 와이파이 칩의 펌웨어와 설정을 꺼낸다(맥). 결과: dl/ios-wifi/{fw.bin,nvram.bin} 과 원본
# 꺼낸 것은 애플 파일이고 nvram.bin 에는 이 폰만의 무선 주소가 들어 있다. 밖에 나눠 주지 않는다. 권한은 600 으로 둔다.
# 필요한 것과 폰에 하는 일은 touch/fetch_ios.sh 와 같다. USB 가 안 잡히면 HOST=<폰의 와이파이 주소> 를 앞에 붙인다.
set -u
umask 077
R="$(cd "$(dirname "$0")/.." && pwd)"; O="$R/dl/ios-wifi"
. "$R/touch/ios-reg/ssh.sh"

$S2 'cd /usr/share/firmware && tar cf - wifi' > "$W/wifi.tar" || die "펌웨어 폴더를 읽지 못했다"
reg IODeviceTree:/arm-io/sdio > "$W/sdio.xml" || die "무선 주소와 보정값을 읽지 못했다"
python3 -I "$R/wifi/extract.py" "$W" || exit 1
cp "$W/wifi.tar" "$W/sdio.xml" "$W/fw.bin" "$W/nvram.bin" "$O/"
echo "됐다: $O"
