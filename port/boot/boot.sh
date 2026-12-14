#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 3GS in DFU -> limera1n -> patched iBSS (Recovery) -> send out/3gs-linux.bin -> run. RAM only.
# Uses Trognon's boot.sh (pinned ipwndfu 0e28932 + Trognon patch) from tools/ipwndfu.
set -eu
L="$(cd "$(dirname "$0")/../.." && pwd)"
export IPWNDFU="${IPWNDFU:-$L/tools/ipwndfu}"
export TROGNON_LIBUSB_PATH="${TROGNON_LIBUSB_PATH:-$L/tools/pylib/libusb_package/libusb-1.0.dylib}"
BLOB="${1:-$L/out/3gs-linux.bin}"
if [ "${SKIP_PWN:-0}" != 1 ]; then
  "${TROGNON:-$L/ref/trognon}/tools/boot.sh" </dev/null
fi
cd "$IPWNDFU"
PYTHONPATH=. python3 "$L/port/boot/send_linux.py" "$BLOB"
# USB 셸이 뜨면 폰 시계를 맥에 맞춘다(폰의 배터리 시계는 아직 읽지 못한다)
python3 -I "$L/port/boot/sh3gs.py" --wait 60 "date -u -s @$(date +%s) >/dev/null; uname -a; uptime; cat /tmp/wm.log; pidof wm" \
  || echo "USB shell not available (see the phone screen)"
