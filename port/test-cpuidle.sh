#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# 쉴 때 CPU 전원을 끊는 드라이버(drivers/cpuidle-s5l8920.c)를 QEMU 의 Cortex-A8 보드(cubieboard, 메모리가 0x40000000 부터)에서 예행한다.
#   캐시와 MMU 를 끄고 시작 코드로 뛰었다 돌아오는 것(jump)과, 전원이 끊기지 않고 wfi 에서 그냥 돌아오는 것(refused)을 본다.
#   QEMU 는 캐시를 흉내 내지 않고 전원도 끊지 않으므로, 전원을 끊었다 깨어나는 것은 폰에서만 볼 수 있다.
#   전원 스위치 두 개는 남는 메모리(0x58000000)로 대신한다. qemu-system-arm 이 있어야 한다.
set -euo pipefail
P="$(cd "$(dirname "$0")" && pwd)"
K="${KERNEL:-$HOME/src/linux-7.3.8}"; T=~/build/qemu; W=$T/linux; X=arm-linux-gnueabihf-
mkdir -p "$T/port"
[ -d "$W" ] || git -C "$K" worktree add -q --detach "$W" HEAD
cp -r "$P/." "$T/port/"
python3 "$T/port/apply.py" "$W" "$T/port"
${X}gcc -static -O2 -mcpu=cortex-a8 -mfpu=neon -Wall -o "$T/init" "$P/test-cpuidle.c"
printf 'dir /dev 755 0 0\ndir /sys 755 0 0\nnod /dev/console 600 0 0 c 5 1\nfile /init %s 755 0 0\n' "$T/init" > "$T/initramfs.list"
cat > "$T/q.config" <<'C'
CONFIG_ARCH_SUNXI=y
CONFIG_MACH_SUN4I=y
CONFIG_TTY=y
CONFIG_PRINTK=y
CONFIG_SERIAL_8250=y
CONFIG_SERIAL_8250_CONSOLE=y
CONFIG_SERIAL_8250_DW=y
CONFIG_SERIAL_OF_PLATFORM=y
CONFIG_USE_OF=y
CONFIG_COMMON_CLK=y
CONFIG_SUN4I_INTC=y
CONFIG_RESET_CONTROLLER=y
CONFIG_PINCTRL=y
C
cd "$W"
make -s ARCH=arm allnoconfig
ARCH=arm scripts/kconfig/merge_config.sh -m -O . .config "$P/configs/s5l8920.config" "$T/q.config" >/dev/null
scripts/config --set-str INITRAMFS_SOURCE "$T/initramfs.list" -d DRM -d USB_SUPPORT -d KERNEL_LZ4
make -s ARCH=arm olddefconfig
cat > arch/arm/boot/dts/allwinner/s5l-test.dts <<'D'
#include "sun4i-a10-cubieboard.dts"
/ {
	reserved-memory {
		#address-cells = <1>; #size-cells = <1>; ranges;
		reset_page: reset@40000000 { reg = <0x40000000 0x1000>; };
	};
	cpu-power { compatible = "apple,s5l8920-cpuidle"; reg = <0x58000000 4>, <0x58001000 4>; memory-region = <&reset_page>; };
};
D
make -s ARCH=arm CROSS_COMPILE=$X -j"$(nproc)" zImage allwinner/s5l-test.dtb > "$T/kernel.log" 2>&1 || { grep -iE 'error' "$T/kernel.log" | head; tail -5 "$T/kernel.log"; exit 1; }
# 이 보드는 QEMU 에서 재부팅을 못 하므로 결과 줄이 나오면 끈다
: > "$T/run.log"
timeout 170 qemu-system-arm -M cubieboard -m 512M -nographic -no-reboot -net none -kernel arch/arm/boot/zImage -dtb arch/arm/boot/dts/allwinner/s5l-test.dtb \
	-append "console=ttyS0,115200 mem=256M panic=-1 ${1:-}" < /dev/null > "$T/run.log" 2>&1 &
q=$!
while kill -0 $q 2>/dev/null && ! grep -aqE "^(모두 맞음|틀림)|Kernel panic" "$T/run.log"; do sleep 0.5; done
kill $q 2>/dev/null || true
wait $q 2>/dev/null || true
tail -15 "$T/run.log"
grep -aq '^모두 맞음' "$T/run.log"
