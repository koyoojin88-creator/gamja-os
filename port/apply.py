#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""커널 소스에 3GS(S5L8920) 지원을 넣는다. 여러 번 돌려도 같은 결과가 된다.

  python3 apply.py <커널 소스> <port 폴더>

- drivers/clocksource/timer-s5l8920.c 와 Kconfig·Makefile 항목(S5L8920_TIMER)
- drivers/phy/phy-s5l8920-usb.c 와 Kconfig·Makefile 항목(PHY_S5L8920_USB)
- drivers/gpio/gpio-s5l8920.c 와 Kconfig·Makefile 항목(GPIO_S5L8920)
- drivers/cpuidle/cpuidle-s5l8920.c 와 Kconfig·Makefile 항목(ARM_S5L8920_CPUIDLE)
- drivers/usb/dwc2/params.c 에 이 칩의 설정값("apple,s5l8920-otg")
- arch/arm/mach-s5l8920/Kconfig(ARCH_S5L8920)와 arch/arm/Kconfig 의 source 줄
끝나면 원본 대비 바뀐 것을 port/patches/ 에 패치로 남긴다(커널 소스가 git 이어야 한다).
"""
import pathlib
import shutil
import subprocess
import sys

K = pathlib.Path(sys.argv[1])
P = pathlib.Path(sys.argv[2])

TIMER_KCONFIG = """
config S5L8920_TIMER
	bool "Apple S5L8920 timer" if COMPILE_TEST
	select TIMER_OF
	help
	  64-bit tick counter and one-shot event timer of the Apple S5L8920
	  SoC (iPhone 3GS).
"""

PHY_KCONFIG = """
config PHY_S5L8920_USB
	tristate "Apple S5L8920 USB 2.0 PHY"
	depends on ARCH_S5L8920 || COMPILE_TEST
	depends on OF && HAS_IOMEM
	select GENERIC_PHY
	help
	  USB device PHY of the Apple S5L8920 SoC (iPhone 3GS).

"""

GPIO_KCONFIG = """
config GPIO_S5L8920
	bool "Apple S5L8920 GPIO"
	depends on ARCH_S5L8920 || COMPILE_TEST
	depends on OF && HAS_IOMEM
	select GPIOLIB_IRQCHIP
	help
	  GPIO pins and pin interrupts of the Apple S5L8920 SoC (iPhone 3GS).

"""

CPUIDLE_KCONFIG = """
config ARM_S5L8920_CPUIDLE
	bool "CPU Idle Driver for the Apple S5L8920"
	depends on ARCH_S5L8920 && !ARM64
	select ARM_CPU_SUSPEND
	select CPU_PM
	help
	  Cut the power of the CPU core while idle on the Apple S5L8920
	  (iPhone 3GS). The L2 cache stays on.

"""

# 폭 16비트·INCR8 은 openiBoot usb-synopsys 가 쓰는 값이다. 스위치 셋은 기기에서 어느 쪽이 되는지 가리려고 둔다.
# /init 이 /sys/module/dwc2/parameters/ 에 써 넣고 드라이버를 다시 붙인다.
DWC2_PARAMS = """static bool s5l_pio = true;
module_param(s5l_pio, bool, 0644);
MODULE_PARM_DESC(s5l_pio, "Apple S5L8920: use PIO instead of DMA");

static bool s5l_single;
module_param(s5l_single, bool, 0644);
MODULE_PARM_DESC(s5l_single, "Apple S5L8920: single AHB transfers instead of INCR8");

static void dwc2_set_s5l8920_params(struct dwc2_hsotg *hsotg)
{
	struct dwc2_core_params *p = &hsotg->params;

	p->otg_caps.hnp_support = false;
	p->otg_caps.srp_support = false;
	p->power_down = DWC2_POWER_DOWN_PARAM_NONE;
	p->no_clock_gating = true;
	p->lpm = false;
	p->phy_utmi_width = 16;
	p->ahbcfg = (s5l_single ? GAHBCFG_HBSTLEN_SINGLE : GAHBCFG_HBSTLEN_INCR8)
		    << GAHBCFG_HBSTLEN_SHIFT;
	p->g_dma_desc = false;
	if (s5l_pio)
		p->g_dma = false;
}

"""

# 리눅스는 첫 요청을 받을 자리를 한 번만 걸어 두고, 맥이 USB 를 리셋해도 "이미 걸려 있다"며 그대로 둔다.
# openiBoot 는 리셋 때마다 다시 건다. 이 칩이 리셋 때 그 자리를 지우면 첫 요청을 못 받으므로 다시 걸게 한다.
DWC2_REARM = """static bool s5l_rearm = true;
module_param(s5l_rearm, bool, 0644);
MODULE_PARM_DESC(s5l_rearm, "Queue the EP0 setup request again after every bus reset");

static void kill_all_requests(struct dwc2_hsotg *hsotg,
			      struct dwc2_hsotg_ep *ep, int result);

"""

MACH_KCONFIG = """# SPDX-License-Identifier: GPL-2.0-only
config ARCH_S5L8920
	bool "Apple S5L8920 (iPhone 3GS)"
	depends on ARCH_MULTI_V7
	select ARM_VIC
	select S5L8920_TIMER
	help
	  Apple S5L8920 SoC used in the iPhone 3GS (iPhone2,1).
	  Boots tethered from a patched iBSS; the display is the
	  framebuffer the boot chain left running.

# 이 칩은 VIC 가 셋이고 핀 인터럽트가 셋째로 온다. 기본값 2 에서는 셋째가 조용히 빠진다.
config ARM_VIC_NR
	int
	default 3 if ARCH_S5L8920
"""


def edit(path, marker, fn):
    s = path.read_text()
    if marker in s:
        return False
    path.write_text(fn(s))
    return True


shutil.copy(P / "drivers/timer-s5l8920.c", K / "drivers/clocksource/timer-s5l8920.c")

edit(K / "drivers/clocksource/Kconfig", "config S5L8920_TIMER",
     lambda s: s[:s.rindex("endmenu")] + TIMER_KCONFIG.lstrip("\n") + "\n" + s[s.rindex("endmenu"):])
edit(K / "drivers/clocksource/Makefile", "timer-s5l8920.o",
     lambda s: s.rstrip("\n") + "\nobj-$(CONFIG_S5L8920_TIMER)\t\t+= timer-s5l8920.o\n")

shutil.copy(P / "drivers/phy-s5l8920-usb.c", K / "drivers/phy/phy-s5l8920-usb.c")
edit(K / "drivers/phy/Kconfig", "config PHY_S5L8920_USB",
     lambda s: s.replace("config PHY_SNPS_EUSB2\n", PHY_KCONFIG.lstrip("\n") + "config PHY_SNPS_EUSB2\n", 1))
edit(K / "drivers/phy/Makefile", "phy-s5l8920-usb.o",
     lambda s: s.replace("obj-$(CONFIG_PHY_SNPS_EUSB2)", "obj-$(CONFIG_PHY_S5L8920_USB)\t\t+= phy-s5l8920-usb.o\nobj-$(CONFIG_PHY_SNPS_EUSB2)", 1))

shutil.copy(P / "drivers/gpio-s5l8920.c", K / "drivers/gpio/gpio-s5l8920.c")
edit(K / "drivers/gpio/Kconfig", "config GPIO_S5L8920",
     lambda s: s.replace("config GPIO_FTGPIO010\n", GPIO_KCONFIG.lstrip("\n") + "config GPIO_FTGPIO010\n", 1))
edit(K / "drivers/gpio/Makefile", "gpio-s5l8920.o",
     lambda s: s.replace("obj-$(CONFIG_GPIO_FTGPIO010)", "obj-$(CONFIG_GPIO_S5L8920)\t\t+= gpio-s5l8920.o\nobj-$(CONFIG_GPIO_FTGPIO010)", 1))

shutil.copy(P / "drivers/cpuidle-s5l8920.c", K / "drivers/cpuidle/cpuidle-s5l8920.c")
edit(K / "drivers/cpuidle/Kconfig.arm", "config ARM_S5L8920_CPUIDLE",
     lambda s: s.replace("config ARM_ZYNQ_CPUIDLE\n", CPUIDLE_KCONFIG.lstrip("\n") + "config ARM_ZYNQ_CPUIDLE\n", 1))
edit(K / "drivers/cpuidle/Makefile", "cpuidle-s5l8920.o",
     lambda s: s.replace("obj-$(CONFIG_ARM_ZYNQ_CPUIDLE)", "obj-$(CONFIG_ARM_S5L8920_CPUIDLE)\t+= cpuidle-s5l8920.o\nobj-$(CONFIG_ARM_ZYNQ_CPUIDLE)", 1))

edit(K / "drivers/usb/dwc2/params.c", "dwc2_set_s5l8920_params",
     lambda s: s.replace("const struct of_device_id dwc2_of_match_table[] = {\n",
                         DWC2_PARAMS + "const struct of_device_id dwc2_of_match_table[] = {\n"
                         '\t{ .compatible = "apple,s5l8920-otg", .data = dwc2_set_s5l8920_params },\n', 1))
ENUMDONE = "static void dwc2_hsotg_irq_enumdone(struct dwc2_hsotg *hsotg)\n"
ARM_EP0 = "\t/* ensure after enumeration our EP0 is active */\n\n"


def rearm(s):
    # 함수 앞 설명 주석보다 위에 넣는다
    at = s.rindex("/**\n", 0, s.index(ENUMDONE))
    s = s[:at] + DWC2_REARM + s[at:]
    return s.replace(ARM_EP0, ARM_EP0 + "\tif (s5l_rearm)\n\t\tkill_all_requests(hsotg, hsotg->eps_out[0], -ECONNRESET);\n", 1)


edit(K / "drivers/usb/dwc2/gadget.c", "s5l_rearm", rearm)

# 연결을 끊으면 dwc2 가 PHY 를 끈다. 그 뒤 인터럽트가 와서 꺼진 컨트롤러를 읽는 일이 없게 먼저 막는다(다시 붙일 때 dwc2 가 새로 쓴다).
UDC_STOP = "\tspin_lock_irqsave(&hsotg->lock, flags);\n\n\thsotg->driver = NULL;\n"
edit(K / "drivers/usb/dwc2/gadget.c", "the PHY goes off next",
     lambda s: s.replace(UDC_STOP, "\tspin_lock_irqsave(&hsotg->lock, flags);\n\n"
                         "\t/* the PHY goes off next, no interrupt may touch the core */\n"
                         "\tdwc2_writel(hsotg, 0, GINTMSK);\n\tdwc2_disable_global_interrupts(hsotg);\n\n"
                         "\thsotg->driver = NULL;\n", 1))
# 깊은 잠으로 전원이 끊기면 GUSBCFG 의 '기기 쪽 고정' 비트가 사라지는데, 케이블을 뽑아 연결을 끊어 둔 동안에는 dwc2_resume 이
# 아무 일도 하지 않는다. 붙일 때마다 다시 고정한다.
UDC_START = "\tif (!IS_ERR_OR_NULL(hsotg->uphy))\n\t\totg_set_peripheral(hsotg->uphy->otg, &hsotg->gadget);\n\n\tspin_lock_irqsave(&hsotg->lock, flags);\n\tif (dwc2_hw_is_device(hsotg)) {\n"
edit(K / "drivers/usb/dwc2/gadget.c", "power may have been cut",
     lambda s: s.replace(UDC_START, "\t/* the power may have been cut since the probe: force device mode again */\n"
                         "\tif (hsotg->dr_mode == USB_DR_MODE_PERIPHERAL)\n\t\tdwc2_force_dr_mode(hsotg);\n\n" + UDC_START, 1))
# 시험(12-21): 깊은 잠 복귀 길의 자리 표시. dpm_resume_noirq 안 세 곳에서 부르고, cpuidle 드라이버가 덮어써 뒷불로 알린다.
# 원인을 찾으면 뺀다(뺄 때는 가상머신 커널 소스에서 git checkout drivers/base/power/main.c).
RESUME_NOIRQ = "\tdpm_noirq_resume_devices(state);\n\n\tresume_device_irqs();\n\tdevice_wakeup_disarm_wake_irqs();\n}\n"
edit(K / "drivers/base/power/main.c", "pm_debug_mark",
     lambda s: s.replace("static void dpm_noirq_resume_devices(pm_message_t state)\n",
                         "void pm_debug_mark(int n);\nvoid __weak pm_debug_mark(int n) { }\n\n"
                         "static void dpm_noirq_resume_devices(pm_message_t state)\n", 1)
               .replace(RESUME_NOIRQ, "\tdpm_noirq_resume_devices(state);\n\tpm_debug_mark(1);\n\n"
                        "\tresume_device_irqs();\n\tpm_debug_mark(2);\n\tdevice_wakeup_disarm_wake_irqs();\n"
                        "\tpm_debug_mark(3);\n}\n", 1))
# 장치 noirq 복원 안을 더 나눈다(12-21 v37): 비동기 시작 뒤 10, 차례 복원 뒤 11. async_synchronize_full 뒤가 1 이다
edit(K / "drivers/base/power/main.c", "pm_debug_mark(10)",
     lambda s: s.replace("\t\t\tdpm_async_with_cleanup(dev, async_resume_noirq);\n\t}\n",
                         "\t\t\tdpm_async_with_cleanup(dev, async_resume_noirq);\n\t}\n\tpm_debug_mark(10);\n", 1)
               .replace("\tmutex_unlock(&dpm_list_mtx);\n\tasync_synchronize_full();\n\tdpm_show_time(starttime, state, 0, \"noirq\");\n",
                        "\tmutex_unlock(&dpm_list_mtx);\n\tpm_debug_mark(11);\n\tasync_synchronize_full();\n\tdpm_show_time(starttime, state, 0, \"noirq\");\n", 1))
# 장치마다 noirq 복원 단계를 알린다(12-21 v38): 1 들어옴, 2 윗장치 기다림 끝, 3 콜백 직전, 4 끝
edit(K / "drivers/base/power/main.c", "pm_debug_dev(",
     lambda s: s.replace("static void device_resume_noirq(struct device *dev, pm_message_t state, bool async)\n",
                        "void pm_debug_dev(struct device *dev, int step, bool async, void *cb);\n"
                        "void __weak pm_debug_dev(struct device *dev, int step, bool async, void *cb) { }\n\n"
                        "static void device_resume_noirq(struct device *dev, pm_message_t state, bool async)\n", 1)
               .replace("\tTRACE_DEVICE(dev);\n\tTRACE_RESUME(0);\n\n\tif (dev->power.syscore || dev->power.direct_complete)\n\t\tgoto Out;\n\n\tif (!dev->power.is_noirq_suspended) {",
                        "\tTRACE_DEVICE(dev);\n\tTRACE_RESUME(0);\n\tpm_debug_dev(dev, 1, async, NULL);\n\n\tif (dev->power.syscore || dev->power.direct_complete)\n\t\tgoto Out;\n\n\tif (!dev->power.is_noirq_suspended) {", 1)
               .replace("\tif (!dpm_wait_for_superior(dev, async))\n\t\tgoto Out;\n\n\tskip_resume = dev_pm_skip_resume(dev);\n",
                        "\tif (!dpm_wait_for_superior(dev, async))\n\t\tgoto Out;\n\tpm_debug_dev(dev, 2, async, NULL);\n\n\tskip_resume = dev_pm_skip_resume(dev);\n", 1)
               .replace("Run:\n\terror = dpm_run_callback(callback, dev, state, info);\n\nSkip:\n\tdev->power.is_noirq_suspended = false;\n\nOut:\n\tcomplete_all(&dev->power.completion);\n",
                        "Run:\n\tpm_debug_dev(dev, 3, async, callback);\n\terror = dpm_run_callback(callback, dev, state, info);\n\nSkip:\n\tdev->power.is_noirq_suspended = false;\n\nOut:\n\tcomplete_all(&dev->power.completion);\n\tpm_debug_dev(dev, 4, async, NULL);\n", 1))
for k in ("pm_debug_dev(dev, 1,", "pm_debug_dev(dev, 2,", "pm_debug_dev(dev, 3,", "pm_debug_dev(dev, 4,"):
    if k not in (K / "drivers/base/power/main.c").read_text():
        sys.exit("drivers/base/power/main.c 에 " + k + " 을 못 넣음")
if "pm_debug_mark(3)" not in (K / "drivers/base/power/main.c").read_text() or "pm_debug_mark(11)" not in (K / "drivers/base/power/main.c").read_text():
    sys.exit("drivers/base/power/main.c 에 자리 표시를 못 넣음")

for f, marker in [("drivers/usb/dwc2/gadget.c", "if (s5l_rearm)"), ("drivers/usb/dwc2/gadget.c", "the PHY goes off next"), ("drivers/usb/dwc2/gadget.c", "power may have been cut"), ("drivers/phy/Kconfig", "PHY_S5L8920_USB"), ("drivers/phy/Makefile", "phy-s5l8920-usb.o"),
                  ("drivers/gpio/Kconfig", "GPIO_S5L8920"), ("drivers/gpio/Makefile", "gpio-s5l8920.o"),
                  ("drivers/cpuidle/Kconfig.arm", "ARM_S5L8920_CPUIDLE"), ("drivers/cpuidle/Makefile", "cpuidle-s5l8920.o"),
                  ("drivers/usb/dwc2/params.c", "apple,s5l8920-otg")]:
    if marker not in (K / f).read_text():
        sys.exit(f"{f} 에 붙일 자리를 못 찾음")

mach = K / "arch/arm/mach-s5l8920"
mach.mkdir(exist_ok=True)
(mach / "Kconfig").write_text(MACH_KCONFIG)
anchor = 'source "arch/arm/mach-rpc/Kconfig"\n'
edit(K / "arch/arm/Kconfig", 'source "arch/arm/mach-s5l8920/Kconfig"',
     lambda s: s.replace(anchor, anchor + '\nsource "arch/arm/mach-s5l8920/Kconfig"\n', 1)
     if anchor in s else sys.exit("arch/arm/Kconfig 에 붙일 자리를 못 찾음"))

subprocess.run(["git", "add", "-N", "drivers/clocksource/timer-s5l8920.c", "arch/arm/mach-s5l8920/Kconfig",
                "drivers/phy/phy-s5l8920-usb.c", "drivers/gpio/gpio-s5l8920.c", "drivers/cpuidle/cpuidle-s5l8920.c"],
               cwd=K, check=True)
diff = subprocess.run(["git", "diff"], cwd=K, check=True, capture_output=True, text=True).stdout
(P / "patches").mkdir(exist_ok=True)
(P / "patches/linux-7.3.8-s5l8920.patch").write_text(diff)
print(f"패치 {len(diff.splitlines())}줄 → port/patches/linux-7.3.8-s5l8920.patch")
