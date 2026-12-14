#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 3GS 화면을 떠서 PNG 로 저장한다(맥에서 실행). 인자: 저장할 파일
L="$(cd "$(dirname "$0")/.." && pwd)"
python3 -I "$L/port/boot/sh3gs.py" --timeout 60 'echo "shot /tmp/shot.ppm" > /tmp/wm.cmd; sleep 1; gzip -c /tmp/shot.ppm | base64' |
	python3 -c 'import sys,base64,gzip,io; from PIL import Image; Image.open(io.BytesIO(gzip.decompress(base64.b64decode(sys.stdin.read())))).save(sys.argv[1])' "$1"
