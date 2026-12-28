#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 우리 시스템(화면 관리자·앱)을 폰용과 시험용으로 짓는다. Lima 가상머신 안에서 돈다. 인자: 결과 폴더
#   $1/arm/os  폰에 올릴 것,  $1/test/os  가상머신에서 화면 없이 돌려 볼 것
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; O="$1"; W=~/build/os
mkdir -p "$W/inc"; [ -e "$W/inc/drm" ] || cp -r /usr/include/drm "$W/inc/"
F="-std=gnu11 -D_GNU_SOURCE -O2 -static -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -I$W/inc"
for t in arm test; do
	if [ $t = arm ]; then CC="arm-linux-gnueabihf-gcc -mcpu=cortex-a8 -mfpu=neon -ffast-math -s"; else CC="gcc -g -fsanitize=undefined -fno-sanitize-recover"; fi
	D="$O/$t/os"; mkdir -p "$D"
	$CC $F -pthread -o "$D/wm" "$H/wm.c" "$H/battery.c" "$H/cpu.c" "$H/lcd.c" "$H/net.c" "$H/sleep.c" "$H/sound.c" "$H/touch.c" "$H/ui.c" -lm
	$CC $F -o "$D/power" "$H/power.c" "$H/battery.c" "$H/touch.c"
	$CC $F -o "$D/kexec" "$H/kexec.c"
	for a in "$H"/apps/*/; do
		n=$(basename "$a"); mkdir -p "$D/apps/$n"
		$CC $F -o "$D/apps/$n/app" "$a/app.c" "$H/battery.c" "$H/net.c" "$H/touch.c" "$H/ui.c" -lm -ffunction-sections -Wl,--gc-sections
		cp "$a/name" "$D/apps/$n/"
	done
	# 터치 펌웨어는 쓰는 사람이 자기 폰에서 꺼낸 것이다(touch/fetch_ios.sh). 없으면 버튼으로만 쓴다
	T="$H/../dl/ios-mt"; if [ $t = arm ] && [ -f "$T/n88-touch.fw" ]; then mkdir -p "$D/touch"; cp "$T/n88-touch.fw" "$T/proxcal.bin" "$T/cal.bin" "$D/touch/"; fi
	# 와이파이 펌웨어와 이 폰의 설정값도 쓰는 사람이 꺼낸다(wifi/fetch_ios.sh). 없으면 앱이 "파일이 없어요"로 보인다. 공유기 열쇠는 넣지 않는다(wifi/send_key.sh)
	mkdir -p "$D/wifi"; cp "$H/../wifi/udhcpc.sh" "$D/wifi/"; W_="$H/../dl/ios-wifi"
	if [ $t = arm ]; then
		$CC $F -o "$D/sound" "$H/../sound/sound.c" "$H/../sound/mp3.c" "$H/../sound/hw.c" -lm
		$CC $F -o "$D/wifi/wifi" "$H/../wifi/wifi.c" "$H/../wifi/chip.c" "$H/../wifi/bus.c" "$H/touch.c"
		[ ! -f "$W_/fw.bin" ] || install -m 600 "$W_/fw.bin" "$W_/nvram.bin" "$D/wifi/"
	fi
	cp "$H/run" "$D/"; chmod 755 "$D/run"
	cp "$O/assets/font.bin" "$O/assets/logo" "$D/"; cp -r "$O/assets/apps/." "$D/apps/"
done
du -sh "$O/arm/os"; find "$O/arm/os" -type f | sort | xargs ls -l | awk '{print $5, $9}'
