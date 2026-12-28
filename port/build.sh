#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# 3GS 리눅스 묶음 빌드.
#   리눅스(또는 가상머신)에서 돈다. 먼저 os/mkassets.py 와 os/build.sh 를 돌려 둔다.
#   커널과 busybox 소스 자리는 KERNEL, BUSYBOX 로 바꾼다. 커널 소스는 git 이어야 한다(바뀐 것을 패치로 남긴다).
#   깊은 잠을 쓰려면 그 폰의 잠 표시 16바이트를 out/sleepkey/sleep-marker.bin 에 둔다(다른 자리면 SLEEP_MARKER). 없으면 깊은 잠 없이 묶는다.
#   잠 표시는 묶음에만 들어간다. 그 묶음은 남에게 주지 않는다.
# 결과: out/3gs-linux.bin (로더+장치 트리+zImage), 같은 폴더에 zImage·3gs.dtb·kernel.config 사본.
set -euo pipefail
M="$(cd "$(dirname "$0")/.." && pwd)"
P=$M/port
O=$M/out
K="${KERNEL:-$HOME/src/linux-7.3.8}"
B="${BUSYBOX:-$HOME/src/busybox-1.38.0}"
W=~/build
X=arm-linux-gnueabihf-
J=$(nproc)
mkdir -p "$W" "$O"
step() { echo "== $*"; }

step "1. 커널에 3GS 지원 넣기"
python3 "$P/apply.py" "$K" "$P"

step "2. busybox (정적 빌드)"
if [ ! -f "$B/busybox" ]; then
	cd "$B"
	make -s defconfig >/dev/null
	sed -i -e 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' .config
	set +o pipefail; yes "" | make -s oldconfig >/dev/null; set -o pipefail   # yes 가 SIGPIPE 로 끝나는 것은 실패가 아니다
	make -s -j"$J" CROSS_COMPILE=$X > "$W/busybox.log" 2>&1 || { tail -30 "$W/busybox.log"; exit 1; }
	make -s busybox.links CROSS_COMPILE=$X >/dev/null
fi
file "$B/busybox" | cut -d, -f1-2

[ -x "$O/os/arm/os/wm" ] || { echo "먼저 os/build.sh 로 시스템을 짓는다"; exit 1; }
step "3. initramfs 목록"
{
	for d in /bin /sbin /usr /usr/bin /usr/sbin /dev /proc /sys /tmp /root /etc; do echo "dir $d 755 0 0"; done
	echo "nod /dev/console 600 0 0 c 5 1"
	echo "nod /dev/tty0 600 0 0 c 4 0"
	echo "file /bin/busybox $B/busybox 755 0 0"
	echo "file /init $P/rootfs/init 755 0 0"
	echo "file /etc/os-release $P/rootfs/os-release 644 0 0"
	# 우리 시스템(os/build.sh 가 먼저 지어 둔 것)
	( cd "$O/os/arm" && find os -type d | sed 's|.*|dir /& 755 0 0|' && find os -type f | while read -r f; do
		if [ -x "$f" ]; then m=755; else case "$f" in os/wifi/*) m=600 ;; *) m=644 ;; esac; fi
		echo "file /$f $O/os/arm/$f $m 0 0"
	done )
	while read -r a; do
		[ "$a" = "/bin/busybox" ] && continue
		echo "slink $a /bin/busybox 777 0 0"
	done < "$B/busybox.links"
} > "$W/initramfs.list"
wc -l < "$W/initramfs.list"

step "4. 커널 설정"
cd "$K"
make -s ARCH=arm allnoconfig
ARCH=arm scripts/kconfig/merge_config.sh -m -O . .config "$P/configs/s5l8920.config" >/dev/null
scripts/config --set-str INITRAMFS_SOURCE "$W/initramfs.list"
make -s ARCH=arm olddefconfig
miss=0
for s in ARCH_S5L8920 S5L8920_TIMER ARM_VIC DRM_SIMPLEDRM FRAMEBUFFER_CONSOLE BLK_DEV_INITRD DEVTMPFS VT_CONSOLE AUTO_ZRELADDR COMPAT_32BIT_TIME FUTEX POSIX_TIMERS USB_DWC2 USB_DWC2_PERIPHERAL PHY_S5L8920_USB USB_G_SERIAL GPIO_S5L8920 KEYBOARD_GPIO INPUT_EVDEV CPU_IDLE ARM_S5L8920_CPUIDLE ARM_CPU_SUSPEND CPU_PM DEVMEM KEXEC SUSPEND PM_SLEEP STRICT_KERNEL_RWX INITRAMFS_COMPRESSION_ZSTD NET INET TUN UIO_PDRV_GENIRQ; do
	grep -q "^CONFIG_$s=y" .config || { echo "설정 빠짐: $s"; miss=1; }
done
grep -q '^# CONFIG_SMP is not set' .config || { echo "SMP 가 켜져 있음"; miss=1; }
grep -q '^CONFIG_ARM_VIC_NR=3' .config || { echo "VIC 가 셋이 아님"; miss=1; }
[ $miss = 0 ] || exit 1

step "5. 커널 빌드"
make -s ARCH=arm CROSS_COMPILE=$X -j"$J" zImage > "$W/kernel.log" 2>&1 || { grep -E "error|Error" "$W/kernel.log" | head -30; tail -20 "$W/kernel.log"; exit 1; }
grep -i warning "$W/kernel.log" | grep -i s5l8920 || true
ls -l arch/arm/boot/zImage
# 풀린 커널과 BSS 가 0x41000000 을 넘으면 켜질 때 그 자리의 장치 트리를 지운다(로더 배치는 pack.py)
end=$(awk '$3 == "_end" { print $1 }' System.map)
[ -n "$end" ] && [ $((16#$end)) -le $((16#c1000000)) ] || { echo "커널이 자리를 넘는다: _end ${end:-모름}, 한도 c1000000"; exit 1; }
echo "_end $end (한도 c1000000)"

step "6. 장치 트리·로더"
dtc -q -I dts -O dtb -o "$W/3gs.dtb" "$P/dts/s5l8920-iphone3gs.dts"
${X}gcc -march=armv7-a -mfpu=neon -c -o "$W/shim.o" "$P/loader/shim.S"
${X}ld -Ttext=0x41000000 -o "$W/shim.elf" "$W/shim.o"
${X}objcopy -O binary "$W/shim.elf" "$W/shim.bin"

step "7. 묶기"
MARK="${SLEEP_MARKER:-$O/sleepkey/sleep-marker.bin}"
[ -n "${SLEEP_MARKER:-}" ] || [ -f "$MARK" ] || MARK=
python3 "$P/loader/pack.py" "$W/shim.bin" "$W/3gs.dtb" arch/arm/boot/zImage "$O/3gs-linux.bin" ${MARK:+"$MARK"}
cp arch/arm/boot/zImage "$W/3gs.dtb" "$O/"
cp .config "$O/kernel.config"
sha256sum "$O/3gs-linux.bin"
