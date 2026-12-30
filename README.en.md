# Gamja OS

A small operating system for the iPhone 3GS (2009). It ports the Linux kernel to the phone's S5L8920 chip and adds
a screen manager and apps written from scratch. *Gamja* (감자) is Korean for potato. The first version is
**Gamja OS 1.0 French Fries**; every version is named after a potato dish.

Write-ups:

- [Two days to Gamja OS on an iPhone 3GS](https://koyoojin.pages.dev/posts/two-days-to-gamja-os), from the first boot to opening an app by touch.
- [Finding the power that leaked with the screen off](https://koyoojin.pages.dev/posts/screen-off-power), from 157 mA down to 48 mA.
- [Putting an iPhone 3GS to sleep for nine hours](https://koyoojin.pages.dev/posts/one-night-of-deep-sleep), cutting power to all but memory and measuring about 0.7 mA over one night.

[한국어](README.md)

![Screens captured in a virtual machine: splash, timer, device status, two desk-board cards](docs/img/screens.png)

These screens were captured in a virtual machine. The values on the desk board are made up.

## What works

As of 2026-12-26. This is an early hobby project and does not replace a daily phone.

| Feature | State |
|---|---|
| Linux 7.3.8 boot, timer, display | works |
| Home and volume buttons | works |
| Power button turning the screen off and on | works. The backlight, the display pipeline and the touch chip are switched off too. While the cable is unplugged the USB PHY is off as well, and the CPU drops to half speed at a lower voltage (battery draw 142 mA → 32 mA) |
| Deep sleep (everything but memory powered off) | the phone falls asleep by itself once the screen is off and the cable is out. One night (9 h 17 min) averaged about 0.7 mA and it woke with the power button. It is on only in a bundle built with that phone's own sleep marker ([docs/sleep.md](docs/sleep.md)) |
| Modem (phone and data) | turned off at start. The bootloader leaves it on, and it drew 46 mA from the battery all the time (with the screen off, 157 mA → 112 mA, before the unused clocks and the display pipeline were turned off) |
| Clocks of unused blocks (SPI, audio, serial, NAND) | turned off at start, saves 5–6 mA |
| USB to a computer (serial shell, file push) | works |
| Home screen, clock with a timer and an alarm (the alarm wakes the phone from deep sleep), device status, desk board, drawing pad, Wi-Fi app | works |
| Touch | works, one finger only. Needs [touch firmware taken from your own phone](#touch-firmware) |
| Battery | charge, voltage, current, temperature and charging state are read and shown in the device status app |
| Setting the clock at start | works, from the values iOS left in the power chip. The boot and deploy scripts on the computer set it again |
| Wi-Fi | joins a home access point (WPA2) and fetches pages at about 1.1 MB/s. It joins by itself once the access point key is on the phone; it rests while the screen is off and is back a little over 3 seconds after the screen comes on. Needs [firmware taken from your own phone](#wi-fi-firmware). There is no web browser |
| Sound | test tones through the earphones, left/right and volume correct; the timer ends with a quiet chime, which any app can play with `app_sound("bell")`; the music app plays MP3 files sent from the Mac |
| Bluetooth, camera, calls | no |
| Charging while Linux runs | works from a computer (450 mA USB limit, +267 mA into the battery at 92%). A wall charger is recognised by its data line voltages and the limit is raised to 450 mA in steps. Of two chargers tried, one charges; the other could not hold the load, and the power chip dropped back to 100 mA, which does not charge |

Nothing is written to the phone's storage. Everything lives in RAM, so a power cycle brings iOS back, and every boot
needs a computer and a cable. The one exception is the experiment that boots Gamja OS from the NAND chip ([docs/nand-boot.md](docs/nand-boot.md)): there, the running iOS writes two files to its own system partition.

Run on a 3GS on 2026-12-14, with the apps used by touch. A boot image that includes the touch firmware also boots;
touch was ready 1.7 seconds after the kernel started.

<img src="docs/img/first-boot.jpg" width="260" alt="Linux boot text and the penguin on an iPhone 3GS">

The 3GS screen at the second boot, 2026-12-13. Reflections and smudges were edited out.

## How it fits together

```
apps (home, clock, status, ...)    separate processes; draw into a surface, report the changed lines
screen manager (os/wm.c)           starts apps, routes buttons and touch, shows the front app
Wi-Fi (wifi/wifi.c)                drives the chip directly and provides wlan0; started and stopped by the screen manager
sound (sound/sound.c)              runs only while a sound plays; turns the audio hardware on and off
Linux 7.3.8 + 3GS support (port/)  timer and USB PHY drivers, dwc2 settings, device tree
loader (port/loader/shim.S)        flushes caches, turns the MMU off, jumps to the kernel
patched iBSS                       booted in RAM by Trognon and ipwndfu
```

Hardware notes are in [docs/hardware.md](docs/hardware.md) and the sleep/wake design is in [docs/sleep.md](docs/sleep.md), the design and tests of the Wi-Fi program are in [docs/wifi.md](docs/wifi.md), the sound program is described in [docs/sound.md](docs/sound.md), and booting from the NAND chip is covered in [docs/nand-boot.md](docs/nand-boot.md), and the host-free (NOR) boot study is in [docs/untether.md](docs/untether.md) (all Korean). Code comments are in Korean too.

## Build

Assets need Python with Pillow. Everything else builds on Linux; an Ubuntu 26.04 arm64 VM was used.

```sh
sudo apt install build-essential gcc-arm-linux-gnueabihf binutils-arm-linux-gnueabihf \
  bc bison flex libssl-dev libelf-dev cpio python3 device-tree-compiler xz-utils git rsync kmod
```

Unpack [Linux 7.3.8](https://kernel.org) and [busybox 1.38.0](https://busybox.net) into `~/src`
(or set `KERNEL` and `BUSYBOX`). Run `git init && git add -A && git commit -m base` once in the kernel tree.

```sh
python3 os/mkassets.py out/os/assets   # glyphs, icons, logo
bash os/build.sh "$PWD/out/os"         # screen manager and apps
bash os/test/run.sh "$PWD/out/os"      # optional headless run, needs sudo; see out/os/test/shots/
bash port/build.sh                     # kernel, device tree, loader -> out/3gs-linux.bin
```

## Touch firmware

The touch chip needs firmware at every power-up. It belongs to Apple and is not here; take it from iOS on your own phone.
Skip this and the buttons still work.

The phone must be jailbroken with OpenSSH and ldid (Link Identity Editor in Cydia). The Mac needs Xcode and
iproxy ([libusbmuxd](https://github.com/libimobiledevice/libusbmuxd)).

```sh
sh touch/fetch_ios.sh                  # with the phone running iOS on USB -> dl/ios-mt/
```

Tried on one 3GS running iOS 6.1.6 (2026-12-14).

Then run `os/build.sh` and `port/build.sh` again. A boot image built this way contains Apple firmware: do not share it.

## Wi-Fi firmware

The Wi-Fi chip's firmware and the phone's own settings are not here either. With the same setup as for touch, take them
from your own phone's iOS. Skip this and everything but Wi-Fi works.

```sh
sh wifi/fetch_ios.sh                   # with the phone booted into iOS → dl/ios-wifi/
```

Then run `os/build.sh` and `port/build.sh` again. The Wi-Fi password is never stored on the phone. The computer turns it
into a key, and you send that over USB after every boot.

```sh
python3 -I wifi/key.py                 # asks for the name and password → out/wifi/key.bin
sh wifi/send_key.sh                    # sends it to the running phone; add off to delete it
```

## Run on a 3GS

⚠️ Only on your own phone, and one you can afford to lose. No warranty.

1. Put [Trognon](https://github.com/SebE585/trognon) in `ref/trognon` and [ipwndfu](https://github.com/axi0mX/ipwndfu),
   patched as Trognon describes, in `tools/ipwndfu`. Other places: set `TROGNON`, `IPWNDFU`, `TROGNON_LIBUSB_PATH`.
2. The iBSS that ipwndfu asks for belongs to Apple and is not here. Extract it from an iOS 4.3.5 restore file as ipwndfu explains.
3. Put the phone in DFU and run `port/boot/boot.sh`. The exploit does not always work the first time; start again from DFU.
4. Tap an icon to open it. Without touch firmware, choose with the volume buttons and open with the home button.

`port/boot/sh3gs.py` (macOS) sends shell commands over USB, and `os/deploy.sh` replaces the screen manager and apps in
about ten seconds without a reboot. After building a new kernel, `os/kexec.sh` switches to it over USB in about 15 seconds,
without going through DFU again. It still runs from RAM only.

## Credits

- [Trognon](https://github.com/SebE585/trognon): the way to a patched iBSS on the 3GS, button pins, register values read on a device
- [openiBoot](https://github.com/iDroid-Project/openiBoot): S5L8920 addresses and registers, the iPhone 3G touch protocol
- [ipwndfu](https://github.com/axi0mX/ipwndfu): limera1n
- [Pretendard](https://github.com/orioncactus/pretendard): the screen font
- [minimp3](https://github.com/lieff/minimp3): MP3 decoding
- Linux and busybox

Code and documents were written together with Claude (Anthropic).

## License

GPL-2.0-only for the kernel side, GPL-3.0-or-later for the system and apps, OFL-1.1 for the font, CC0 for minimp3 (MP3 decoding). See [LICENSE](LICENSE).

Not affiliated with Apple Inc. "iPhone" is a trademark of Apple Inc., used only to name the compatible device.
This repository contains no Apple firmware, fonts or software.

© 2026 고유진
