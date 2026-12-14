#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 시험 도구와 펌웨어·보정값을 폰의 /tmp/touch 에 올린다(linux/ 에서 부른다)
set -e
cd "$(dirname "$0")/.."
python3 -I port/boot/sh3gs.py 'mkdir -p /tmp/touch'
python3 -I port/boot/sh3gs.py --push out/touch/tp /tmp/tp x
for f in n88-touch.fw proxcal.bin cal.bin; do python3 -I port/boot/sh3gs.py --push dl/ios-mt/$f /tmp/touch/$f; done
