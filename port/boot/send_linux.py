#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Send out/3gs-linux.bin to a 3GS in Recovery (patched iBSS, after Trognon's boot.sh) and jump to it.

Runs from the ipwndfu checkout (PYTHONPATH=.). Only a device whose serial has CPID:8920 is used.
The patched iBSS maps 'run' to 0x41000001, where send_data put our blob. Linux never comes back,
so the 'run' control transfer is expected to time out: that is not an error here.
"""
import hashlib, os, sys, time
import usb.core, usb.backend.libusb1
import recovery

def acquire_3gs(timeout=15):
    backend = usb.backend.libusb1.get_backend(find_library=recovery._find_library)
    end = time.time() + timeout
    while time.time() < end:
        for d in usb.core.find(find_all=True, idVendor=0x5AC, idProduct=0x1281, backend=backend):
            try:
                if 'CPID:8920' in (d.serial_number or ''):
                    return d
            except (usb.core.USBError, ValueError):
                pass
        time.sleep(0.1)
    sys.exit('no iPhone 3GS (CPID:8920) in Recovery 0x1281')

blob = open(sys.argv[1], 'rb').read()
print('blob %d bytes sha256 %s' % (len(blob), hashlib.sha256(blob).hexdigest()))
dev = acquire_3gs()
t = time.time()
recovery.send_data(dev, blob)
print('sent in %.1fs, issuing run' % (time.time() - t), flush=True)
try:
    recovery.send_command(dev, 'run')
    print('run returned (unexpected for Linux, look at the screen)')
except usb.core.USBError as e:
    print('run: %s (expected: the iBSS no longer answers once Linux runs)' % e)
# libusb_exit() can wait forever once the device is gone (2026-12-13, darwin_exit), and a process
# that still holds the old device may keep macOS from attaching the new one. Skip the cleanup.
sys.stdout.flush()
os._exit(0)
