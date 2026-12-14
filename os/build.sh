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
	$CC $F -o "$D/wm" "$H/wm.c" "$H/ui.c" -lm
	for a in "$H"/apps/*/; do
		n=$(basename "$a"); mkdir -p "$D/apps/$n"
		$CC $F -o "$D/apps/$n/app" "$a/app.c" "$H/ui.c" -lm
		cp "$a/name" "$D/apps/$n/"
	done
	cp "$H/run" "$D/"; chmod 755 "$D/run"
	cp "$O/assets/font.bin" "$O/assets/logo" "$D/"; cp -r "$O/assets/apps/." "$D/apps/"
done
du -sh "$O/arm/os"; find "$O/arm/os" -type f | sort | xargs ls -l | awk '{print $5, $9}'
