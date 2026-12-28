#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 시험에 쓰는 MP3 셋을 만든다(맥에서 실행, ffmpeg 가 있어야 한다). 왼쪽 500Hz, 오른쪽 1000Hz 삐 소리다.
set -euo pipefail
cd "$(dirname "$0")"
g() { ffmpeg -v error -y -f lavfi -i "aevalsrc=$2:s=$3:d=$4" -c:a libmp3lame -b:a "$5" -map_metadata -1 -id3v2_version 0 -write_xing 0 -fflags +bitexact -flags:a +bitexact "$1.mp3"; }
L="0.5*sin(2*PI*500*t)"; R="0.5*sin(2*PI*1000*t)"
g 44k "$L|$R" 44100 2.5 64k
g 48k "$L|$R" 48000 1.5 64k
g 22k "$L" 22050 1.5 32k
