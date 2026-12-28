#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Wait up to 30 min for a device in DFU (05ac:1227), then run boot.sh. boot.sh itself refuses anything but a 3GS.
# Optional argument: absolute path of the bundle to boot (default out/3gs-linux.bin).
# Exit 10 from boot.sh means "in DFU but not pwned": retried while the device is still in DFU.
L="$(cd "$(dirname "$0")/../.." && pwd)"
LOG="$L/boot-$(date +%m%d-%H%M%S).log"; echo "log $LOG"
pid() { ioreg -p IOUSB -l -w0 | grep -oE '"idProduct" = (4647|4737|4756)$' | grep -oE '[0-9]+$' | tr '\n' ' '; }
last=none; end=$(( $(date +%s) + 1800 )); tries=0
while [ "$(date +%s)" -lt "$end" ]; do
  now="$(pid)"
  [ "$now" = "$last" ] || { echo "$(date +%T) usb: ${now:-none} (4756 iOS, 4737 recovery, 4647 DFU)" | tee -a "$LOG"; last="$now"; }
  case "$now" in *4647*)
    sleep 2; tries=$((tries + 1)); st=0
    "$L/port/boot/boot.sh" ${1:+"$1"} >"$LOG.try$tries" 2>&1 || st=$?
    cat "$LOG.try$tries" | tee -a "$LOG"
    echo "$(date +%T) try $tries: boot exit $st" | tee -a "$LOG"
    if [ "$st" -ne 10 ] || [ "$tries" -ge 5 ]; then exit "$st"; fi ;;
  esac
  sleep 1
done
echo "no DFU within 30 min"; exit 1
