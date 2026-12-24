// SPDX-License-Identifier: GPL-2.0
/*
 * Apple S5L8920 (iPhone 3GS): 쉴 때 CPU 전원을 끊는다.
 *
 * 0xBF100078 의 비트 4 를 세우고 wfi 를 하면 전원 관리 회로가 CPU 와 L1 캐시의 전원을 끊는다. 인터럽트가 오면 CPU 는
 * 물리 주소 0 번부터 새로 시작한다. L2 캐시와 메모리, 타이머, 인터럽트 컨트롤러는 켜진 채다.
 * 주소 0 번에 무엇이 보이는지는 0xBF100000 의 아래 두 비트가 정한다. 1 이면 부트로더가 쓰던 SRAM, 2 이면 메모리의 맨 앞
 * (0x40000000)이다. iBSS 가 1 로 두고 넘기므로 2 로 바꾸고, 그 자리에 아래 시작 코드를 둔다.
 * 뜻과 순서는 iOS 6.1.6 커널과 AppleS5L8920X 드라이버에서 읽었다.
 *
 * CPU 상태를 저장하고 되살리는 일은 리눅스의 cpu_suspend 가 한다. 시작 코드는 cpu_suspend 가 모르는 L2 설정(L2ACTLR)만
 * 되돌리고 cpu_resume_arm 으로 간다.
 *
 * 시험: /sys/kernel/debug/s5l8920-cpuidle/try 에 jump 를 쓰면 전원은 끊지 않고 캐시와 MMU 를 끈 뒤 시작 코드로 뛴다.
 * off 를 쓰면 전원을 한 번 끊는다. 읽으면 횟수가 나온다. 쉴 때 저절로 쓰는 것은 기본으로 꺼져 있다
 * (/sys/devices/system/cpu/cpu0/cpuidle/state1/disable 에 0 을 쓰면 켜진다).
 *
 * 깊은 잠(CONFIG_SUSPEND, echo mem > /sys/power/state)은 아래 '깊은 잠' 절에 있다.
 */
#include <linux/cpu.h>
#include <linux/cpu_pm.h>
#include <linux/cpuidle.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/stringify.h>
#include <linux/spinlock.h>
#include <linux/suspend.h>
#include <linux/memblock.h>
#include <linux/vmalloc.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <asm/cp15.h>
#include <asm/cacheflush.h>
#include <asm/cpuidle.h>
#include <asm/proc-fns.h>
#include <asm/sections.h>
#include <asm/suspend.h>
#include <asm/mach/time.h>
#include <asm/system_misc.h>

#define REMAP_MASK	0x3
#define REMAP_DRAM	0x2
#define CPU_OFF		BIT(4)

/* 주소 0 번에서 도는 코드. MMU 와 캐시가 꺼져 있고 위치에 상관없이 돈다. 끝의 세 낱말이 struct s5l_vec 이다 */
asm(
"	.pushsection .rodata, \"a\"\n"
"	.arm\n"
"	.align	5\n"
"s5l_vec_code:\n"
"	b	1f\n"
"	.rept	7\n"			/* 다른 예외는 올 일이 없다. 오면 그 자리에 선다 */
"	b	.\n"
"	.endr\n"
"1:	mrc	p15, 0, r4, c1, c0, 1\n"
"	bic	r4, r4, #0x12\n"	/* L2 를 끈 채로 설정을 바꾼다. 다시 켜는 것은 cpu_v7_do_resume 이다 */
"	mcr	p15, 0, r4, c1, c0, 1\n"
"	isb\n"
"	adr	r4, 2f\n"
"	ldmia	r4, {r5, r6, r7}\n"
"	add	r7, r7, #1\n"
"	str	r7, [r4, #8]\n"
"	dsb\n"
"	mcr	p15, 1, r5, c9, c0, 2\n"
"	isb\n"
"	bx	r6\n"
"2:	.word	0, 0, 0\n"
"s5l_vec_end:\n"
"	.popsection\n"
);
extern const char s5l_vec_code[], s5l_vec_end[];

struct s5l_vec {
	u32 l2actlr;
	u32 resume;
	u32 count;			/* 시작 코드가 돈 횟수 */
};

static void __iomem *remap, *power;
static void *page;
static size_t page_len;
static struct s5l_vec *vec;
static phys_addr_t page_phys;
static unsigned int jumps, offs, refused;

/* 여기 왔을 때 L1 은 __cpu_suspend_save 가 이미 비웠다. 그 뒤에 더러워지는 것은 버려도 되는 스택뿐이다 */
static int __cpuidle s5l_off(unsigned long arg)
{
	cpu_do_idle();
	return 1;			/* 인터럽트가 먼저 와서 전원이 끊기지 않았다 */
}

static int s5l_jump(unsigned long arg)
{
	soft_restart(page_phys);
	return 1;
}

/* 인터럽트를 막고 cpu_pm_enter 를 한 다음에 부른다. 전원이 끊겼다 돌아오면 0 */
static int __cpuidle s5l_power_down(void)
{
	int r;

	/* 횟수를 읽느라 캐시에 남은 것을 내보낸다. 시작 코드는 메모리에 바로 쓴다 */
	__cpuc_flush_dcache_area(page, page_len);
	if ((readl_relaxed(remap) & REMAP_MASK) != REMAP_DRAM)
		writel((readl_relaxed(remap) & ~REMAP_MASK) | REMAP_DRAM, remap);
	writel(readl_relaxed(power) | CPU_OFF, power);
	readl(power);
	r = cpu_suspend(0, s5l_off);
	writel(readl_relaxed(power) & ~CPU_OFF, power);
	return r;
}

/*
 * 깊은 잠에서 깨어나면 CPU 스위치(0xBF100078)의 CPU_OFF 가 서 있을 수 있다(12-20·21 시험의 짐작).
 * 그 채로 WFI 를 하면 CPU 가 꺼지고 주소 0 의 시작 코드로 엉뚱하게 돌아간다. 스위치에는 쓰지 않고
 * (깨어난 직후 쓰면 멈췄다) 그때만 WFI 를 건너뛴다. 횟수와 본 값은 debugfs hib 에 나온다.
 */
static u32 idle_skip, idle_seen;

static bool s5l_off_armed(void)
{
	u32 v = readl_relaxed(power);

	if (!(v & CPU_OFF))
		return false;
	idle_skip++;
	idle_seen = v;
	return true;
}

static void s5l_pm_idle(void)
{
	if (!s5l_off_armed())
		cpu_do_idle();
}

static int __cpuidle s5l_wfi(struct cpuidle_device *dev, struct cpuidle_driver *drv, int index)
{
	if (!s5l_off_armed())
		cpu_do_idle();
	return index;
}

static int __cpuidle s5l_enter(struct cpuidle_device *dev, struct cpuidle_driver *drv, int index)
{
	int r;

	if (cpu_pm_enter()) {
		ct_cpuidle_enter();
		cpu_do_idle();
		ct_cpuidle_exit();
		return 0;
	}
	ct_cpuidle_enter();
	r = s5l_power_down();
	ct_cpuidle_exit();
	cpu_pm_exit();
	if (r)
		refused++;
	else
		offs++;
	return index;
}

static struct cpuidle_driver s5l_idle_driver = {
	.name = "s5l8920",
	.owner = THIS_MODULE,
	.states = {
		{
			.enter			= s5l_wfi,
			.exit_latency		= 1,
			.target_residency	= 1,
			.name			= "WFI",
			.desc			= "WFI, skipped if CPU_OFF is set",
		},
		{
			.enter			= s5l_enter,
			.exit_latency		= 300,	/* 어림값이다. 재고 고친다 */
			.target_residency	= 2000,
			.flags			= CPUIDLE_FLAG_RCU_IDLE | CPUIDLE_FLAG_OFF,
			.name			= "OFF",
			.desc			= "CPU power off, L2 on",
		},
	},
	.safe_state_index = 0,
	.state_count = 2,
};

static ssize_t try_write(struct file *f, const char __user *u, size_t n, loff_t *pos)
{
	unsigned long flags;
	bool jump;
	char s[8] = "";
	int r;

	if (copy_from_user(s, u, min(n, sizeof(s) - 1)))
		return -EFAULT;
	jump = sysfs_streq(s, "jump");
	if (!jump && !sysfs_streq(s, "off"))
		return -EINVAL;

	local_irq_save(flags);
	r = cpu_pm_enter();
	if (!r) {
		if (jump) {
			__cpuc_flush_dcache_area(page, page_len);
			r = cpu_suspend(0, s5l_jump);
		} else {
			r = s5l_power_down();
		}
		cpu_pm_exit();
	}
	if (r)
		refused++;
	else if (jump)
		jumps++;
	else
		offs++;
	local_irq_restore(flags);
	return r ? -EAGAIN : n;
}

static int try_show(struct seq_file *m, void *v)
{
	seq_printf(m, "vector %u jump %u off %u refused %u l2actlr %08x remap %x power %x\n",
		   READ_ONCE(vec->count), jumps, offs, refused, vec->l2actlr,
		   readl(remap), readl(power));
	return 0;
}

static int try_open(struct inode *i, struct file *f)
{
	return single_open(f, try_show, NULL);
}

static const struct file_operations try_fops = {
	.owner = THIS_MODULE,
	.open = try_open,
	.read = seq_read,
	.write = try_write,
	.llseek = seq_lseek,
	.release = single_release,
};

#ifdef CONFIG_SUSPEND
/*
 * ---- 깊은 잠(전원 칩 hib) ----
 * iOS 6.1.6 이 잠들 때(gIOPlatformQuiesceActionKey 를 받은 AppleD1755PMU 와 성능 제어기의 잠 도우미)와 같은 값을 같은 순서로
 * 전원 칩과 메모리 제어기에 쓴다. 전원 칩이 SoC 전원을 끊고 메모리만 자가 갱신으로 남긴다. 전원 버튼이 오면 부트롬 → NOR 의
 * LLB 가 전원 칩 0x6f 쪽지와 0x02 비트 7 을 보고 메모리를 지우지 않고 켠 뒤, 0x80 'XSOM'·0x84 'PSUS'·0x90 잠 표시를 견줘
 * MMU 를 끈 채 주소 0 으로 뛴다. 그 자리가 위의 시작 코드이고, 거기서 cpu_resume 으로 돌아온다.
 * 잠 표시는 기기마다 다른 16바이트라 코드에 넣지 않는다. debugfs 의 marker 에 써 넣어야 잠든다.
 * 전원 칩은 i2c0 의 0x74 이고, 커널에 드라이버가 없어 GPIO 4.0·4.1 을 손으로 흔든다(사용자 쪽 os/touch.c 와 같은 순서).
 * 잠드는 동안 사용자 쪽 프로그램은 얼어 있다. 손 흔들기 중간에 얼지 않게 잠드는 쪽이 /tmp/pmu.lock 을 쥐고 잠든다.
 */
#define HIB_GPIO	0x83000000
#define HIB_MCU		0xBFC00000	/* 메모리 제어기. +0x10 이 갱신 주기(아래 14비트), 비트 14 가 자가 갱신 */
#define HIB_TICK	0xBF100200	/* 24MHz 카운터의 아래 32비트 */
#define HIB_TAIL	0x4fffc000	/* 메모리 맨 끝 16KB. iOS 의 잠 도우미가 읽고 간다 */
#define PIN_SCL		0x80		/* 핀 4.0 */
#define PIN_SDA		0x84		/* 핀 4.1 */
#define TICK_US		24

static void __iomem *hib_gpio, *hib_mcu, *hib_tick, *hib_tail;
static u8 hib_marker[16];
static bool hib_have_marker;
static unsigned int hib_tries, hib_woke, hib_abort;
static int hib_woke_6f = -1;
/*
 * 시험용(12-20 v27). dry 1: 전원 칩·메모리 제어기를 건드리지 않고 3초 뒤 되돌아온다.
 * dry 2: 메모리 제어기 두 번 쓰기까지 하고(전원 칩 hib 와 0x6f 는 빼고) 3초 뒤 되돌아온다.
 * cp: 복귀 길에서 지난 단계 수. 단계마다 화면 뒷불을 한 번 번쩍인다(USB 가 안 돌아와도 눈으로 센다).
 */
static u32 hib_dry, hib_cp;
static int hib_bright = -1;
/*
 * 깨어날 때는 iBSS 가 아니라 LLB 만 돈다. 클럭 블록(0xBF100000)을 잠들기 전과 깨어난 직후에 떠 두고(debugfs pmgr),
 * 클럭 스위치(0x78 + 4×번호)는 아래 목록만 잠들기 전 값으로 되돌린다. LLB 는 0x0A(SPI1, 전원 칩과 터치)를 꺼 둔 채,
 * 쓰지 않는 0x18·0x1D·0x1E·0x1F 를 켠 채 넘겨준다. 함께 꺼지는 0x08(USB)은 PHY 드라이버가, 0x19·0x1B·0x2B·0x2F(화면)는
 * 화면 관리자(os/lcd.c)가 자기 순서로 켠다. 0 번(CPU)과 0x24·0x25 는 건드리지 않는다.
 */
#define HIB_PMGR	0xBF100000
#define PMGR_N		(0x300 / 4)
static const u8 hib_gate_no[] = { 0x0a, 0x18, 0x1d, 0x1e, 0x1f };
static void __iomem *hib_pmgr;
static u32 hib_pm_old[PMGR_N], hib_pm_new[PMGR_N];
static bool hib_pm_have;
static unsigned int hib_gate_fix, hib_gate_bad;	/* 되돌린 수, 되읽어 다른 수 */
/*
 * 1 이면 클럭 스위치를 되돌린다. v29 에서 1~0x31 번을 모두 되돌리자 깨어난 뒤 첫 단계에서 멈췄다(12-20 14:15).
 * 목록을 줄인 것은 진짜 잠에서 다섯을 모두 되돌리고 깨어났다(12-25 00:16). 건식 잠에서는 LLB 가 남기는 상태를 흉내 낸 뒤 되돌린다.
 */
static u32 hib_gates = 1;

static void hib_gate_restore(bool fake)
{
	int i;

	hib_gate_fix = hib_gate_bad = 0;
	for (i = 0; fake && i < ARRAY_SIZE(hib_gate_no); i++) {
		void __iomem *g = hib_pmgr + 0x78 + 4 * hib_gate_no[i];

		writel(hib_gate_no[i] == 0x0a ? readl(g) & ~0xf : readl(g) | 0xf, g);
	}
	for (i = 0; i < PMGR_N; i++)
		hib_pm_new[i] = readl(hib_pmgr + 4 * i);
	hib_pm_have = true;
	for (i = 0; hib_gates && i < ARRAY_SIZE(hib_gate_no); i++) {
		int w = 0x78 / 4 + hib_gate_no[i];
		u32 v = (hib_pm_new[w] & ~0xf) | (hib_pm_old[w] & 0xf);

		if (v == hib_pm_new[w])
			continue;
		writel(v, hib_pmgr + 4 * w);
		hib_gate_fix++;
		if ((readl(hib_pmgr + 4 * w) ^ v) & 0xf)
			hib_gate_bad++;
	}
	dsb();
}

/* 잠들기 전 값을 두었다가 깨면 되돌린다. 0x6f 는 LLB 가 깨어날 때 0x40 으로 고쳐 쓴다 */
static const u8 hib_reg[] = { 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x10, 0x12, 0x13, 0x16, 0x24,
			      0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x6f };
static int hib_old[ARRAY_SIZE(hib_reg)];
static u32 hib_say;		/* 1 이면 단계마다 뒷불을 번쩍인다(시험). 18초쯤 더 걸린다 */
static u32 hib_check;		/* 1 이면 잠 앞뒤로 메모리를 견준다(시험) */
static u32 hib_t[4];		/* 24MHz 카운터: 잠들기 직전, 커널로 돌아온 때, 인터럽트를 켠 때, 프로그램을 녹인 뒤 */
static u8 hib_gpio_q[8];		/* 잠든 동안의 전원 칩 GPIO 0x50~0x57 */
static bool hib_rev4;

static int hib_old_of(u8 r)
{
	for (int i = 0; i < ARRAY_SIZE(hib_reg); i++)
		if (hib_reg[i] == r)
			return hib_old[i];
	return -1;
}

static void hib_wait(u32 ticks)
{
	u32 t = readl(hib_tick);

	while (readl(hib_tick) - t < ticks)
		cpu_relax();
}

static void hib_pin_in(u32 off)  { writel((readl(hib_gpio + off) & ~0x27E) | 0x210, hib_gpio + off); }
static void hib_pin_lo(u32 off)  { writel((readl(hib_gpio + off) & ~0x27F) | 0x212, hib_gpio + off); }
#define H	hib_wait(20 * TICK_US)
static void i2c_st(void) { hib_pin_in(PIN_SDA); hib_pin_in(PIN_SCL); H; hib_pin_lo(PIN_SDA); H; hib_pin_lo(PIN_SCL); H; }
static void i2c_sp(void) { hib_pin_lo(PIN_SDA); H; hib_pin_in(PIN_SCL); H; hib_pin_in(PIN_SDA); H; }
static void i2c_w(int b)
{
	if (b)
		hib_pin_in(PIN_SDA);
	else
		hib_pin_lo(PIN_SDA);
	H; hib_pin_in(PIN_SCL); H; hib_pin_lo(PIN_SCL); H;
}
static int i2c_r(void)
{
	int b;

	hib_pin_in(PIN_SDA); H; hib_pin_in(PIN_SCL); H;
	b = readl(hib_gpio + PIN_SDA) & 1;
	hib_pin_lo(PIN_SCL); H;
	return b;
}
static int i2c_byte(int v)
{
	for (int i = 7; i >= 0; i--)
		i2c_w(v >> i & 1);
	return !i2c_r();
}

static int pmu_rd(int r)
{
	int ok, v = 0;

	i2c_st();
	ok = i2c_byte(0xE8);		/* 차례가 중요해 한 줄에 & 로 잇지 않는다 */
	ok &= i2c_byte(r);
	i2c_st();
	ok &= i2c_byte(0xE9);
	for (int i = 0; i < 8; i++)
		v = v << 1 | i2c_r();
	i2c_w(1);
	i2c_sp();
	hib_wait(200 * TICK_US);
	return ok ? v : -1;
}

static int pmu_wr(int r, int v)
{
	int ok;

	i2c_st();
	ok = i2c_byte(0xE8);
	ok &= i2c_byte(r);
	ok &= i2c_byte(v & 0xff);
	i2c_sp();
	hib_wait(200 * TICK_US);
	return ok;
}

/*
 * 전원 칩의 시계: 0x4c~0x4f 가 1초에 하나씩 오르는 32비트 수다(iOS 의 AppleD1755PMURTC 가 읽는 자리). 잠든 동안에도 가므로
 * 커널이 잠 앞뒤로 읽어 잔 시간을 시각에 더한다. 읽기만 한다. 읽는 사이에 올라갔을 수 있어 첫 칸을 다시 읽어 견준다.
 */
static void s5l_persistent_clock(struct timespec64 *ts)
{
	ts->tv_sec = 0;
	ts->tv_nsec = 0;
	if (!hib_pmgr)
		return;
	for (int n = 0; n < 4; n++) {
		int a = pmu_rd(0x4c), b = pmu_rd(0x4d), c = pmu_rd(0x4e), d = pmu_rd(0x4f);

		if (a < 0 || b < 0 || c < 0 || d < 0 || pmu_rd(0x4c) != a)
			continue;
		ts->tv_sec = (u32)d << 24 | c << 16 | b << 8 | a;
		return;
	}
}

static int __init s5l_clock_init(void)
{
	return register_persistent_clock(s5l_persistent_clock);
}
arch_initcall(s5l_clock_init);

/*
 * 메모리를 자가 갱신에 직접 넣는다. 제어기가 ARM PL340 과 같다고 보고 쓴다: +0 상태(1 돎, 2 멈춤, 3 잠), +4 명령(3 멈춤, 1 잠, 2 깨움, 0 돎).
 * LLB 도 초기화 끝에 명령 0 을 쓰고 상태가 1 이 되기를 기다린다. 잠든 동안에는 메모리를 못 읽으니 코드는 I-캐시에서만 돈다:
 * 첫 바퀴는 쓰지 않고 지나가며 코드와 주소 변환을 캐시에 올리고, 둘째 바퀴에 쓴다. ticks 가 지나면 깨워서 돌아온다.
 */
/* 기다림마다 1ms 를 넘기면 비트(1 멈춤, 2 잠, 4 깨움, 8 돎)를 세우고 다음으로 간다. 멈춤이 안 되면 재우지 않는다. 비트 8~15 는 단계마다 읽은 상태 */
u32 s5l_mem_sleep(void __iomem *mcu, void __iomem *tick, u32 ticks);
asm(
"	.pushsection .text\n"
"	.arm\n"
"	.align	6\n"
"	.global	s5l_mem_sleep\n"
"	.type	s5l_mem_sleep, %function\n"	/* 없으면 Thumb 커널이 ARM 으로 바꾸지 않고 뛴다(v42 가 멈춘 까닭으로 봄) */
"s5l_mem_sleep:\n"
"	push	{r4-r10, lr}\n"
"	mov	r4, #0\n"
"	mov	r8, #0\n"
"	mov	r9, #0\n"
"	mov	r3, #0\n"
"	dsb\n"
"9:	cmp	r4, #0\n"
"	mov	r10, #3\n"
"	strne	r10, [r0, #4]\n"
"	and	r7, r8, #2\n"
"	ldr	r5, [r1]\n"
"1:	ldr	r12, [r0]\n"
"	and	r6, r12, r8\n"
"	cmp	r6, r7\n"
"	beq	2f\n"
"	ldr	r6, [r1]\n"
"	sub	r6, r6, r5\n"
"	cmp	r6, #0x6000\n"
"	blo	1b\n"
"	orr	r9, r9, #1\n"
"2:	and	r12, r12, #3\n"
"	orr	r9, r9, r12, lsl #8\n"
"	bics	r10, r4, r9\n"
"	mov	r10, #1\n"
"	strne	r10, [r0, #4]\n"
"	ldr	r5, [r1]\n"
"1:	ldr	r12, [r0]\n"
"	and	r6, r12, r8\n"
"	cmp	r6, r8\n"
"	beq	2f\n"
"	ldr	r6, [r1]\n"
"	sub	r6, r6, r5\n"
"	cmp	r6, #0x6000\n"
"	blo	1b\n"
"	orr	r9, r9, #2\n"
"2:	and	r12, r12, #3\n"
"	orr	r9, r9, r12, lsl #10\n"
"	ldr	r5, [r1]\n"
"3:	ldr	r6, [r1]\n"
"	sub	r6, r6, r5\n"
"	cmp	r6, r3\n"
"	blo	3b\n"
"	bics	r10, r4, r9\n"
"	mov	r10, #2\n"
"	strne	r10, [r0, #4]\n"
"	ldr	r5, [r1]\n"
"1:	ldr	r12, [r0]\n"
"	and	r6, r12, r8\n"
"	cmp	r6, r7\n"
"	beq	2f\n"
"	ldr	r6, [r1]\n"
"	sub	r6, r6, r5\n"
"	cmp	r6, #0x6000\n"
"	blo	1b\n"
"	orr	r9, r9, #4\n"
"2:	and	r12, r12, #3\n"
"	orr	r9, r9, r12, lsl #12\n"
"	cmp	r4, #0\n"
"	mov	r10, #0\n"
"	strne	r10, [r0, #4]\n"
"	and	r7, r8, #1\n"
"	ldr	r5, [r1]\n"
"1:	ldr	r12, [r0]\n"
"	and	r6, r12, r8\n"
"	cmp	r6, r7\n"
"	beq	2f\n"
"	ldr	r6, [r1]\n"
"	sub	r6, r6, r5\n"
"	cmp	r6, #0x6000\n"
"	blo	1b\n"
"	orr	r9, r9, #8\n"
"2:	and	r12, r12, #3\n"
"	orr	r9, r9, r12, lsl #14\n"
"	cmp	r4, #0\n"
"	moveq	r9, #0\n"
"	mov	r4, #1\n"
"	mov	r8, #3\n"
"	mov	r3, r2\n"
"	beq	9b\n"
"	mov	r0, r9\n"
"	pop	{r4-r10, pc}\n"
"	.align	6\n"
"	.popsection\n");
static u32 hib_sr_us = 100, hib_sr_res;	/* dry 3 에서 재울 시간, 돌아온 값 */
static u32 hib_sr = 1;	/* 전원 칩에 잠을 시킨 바로 뒤 메모리를 직접 재운다. 0 이면 iOS 순서만 쓰는데, 그때는 메모리가 상했다 */

/*
 * cpu_suspend 가 CPU 상태를 메모리에 적은 뒤 부른다. 인터럽트는 막혀 있다. 돌아오지 않으면 성공이다.
 * 15초 안에 전원이 안 끊기면 바꾼 것을 되돌리고 1 을 돌려준다.
 */
static int s5l_hib(unsigned long arg)
{
	unsigned long cr = get_cr();
	u32 refresh = readl(hib_mcu + 0x10), x = refresh & 0x3fff;
	int i, r10 = hib_old_of(0x10), r0d = hib_old_of(0x0d);

	/*
	 * 전원이 끊기면 캐시에만 있던 것은 사라진다. D 캐시를 끄고 L2 까지 모두 메모리로 내보낸다. 이 뒤로는 메모리에 바로 쓴다.
	 * 끄기와 비우기 사이에 메모리를 건드리면 안 된다(스택도). 캐시에 남은 옛 줄이 비울 때 메모리로 나가 방금 쓴 것을 덮는다.
	 * v26 은 끈 뒤 flush_cache_all() 을 불러 그 안의 스택 쌓기가 덮여 멈췄다(12-20). v7_exit_coherency_flush 에서
	 * ACTLR 만 뺐다. Cortex-A8 의 ACTLR 비트 6 은 SMP 비트가 아니다. v7_flush_dcache_all 은 스택을 쓰지 않는다.
	 */
	asm volatile(
	".arch	armv7-a\n\t"
	"mrc	p15, 0, r0, c1, c0, 0\n\t"
	"bic	r0, r0, #" __stringify(CR_C) "\n\t"
	"mcr	p15, 0, r0, c1, c0, 0\n\t"
	"isb\n\t"
	"bl	v7_flush_dcache_all\n\t"
	"dsb"
	: : : "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r9", "r10", "ip", "lr", "memory", "cc");

	if (hib_dry == 1)
		goto wait;
	if (hib_dry == 2)
		goto mcu;
	if (hib_dry == 3) {	/* 메모리만 sr_us 만큼 재웠다 깨운다 */
		hib_sr_res = s5l_mem_sleep(hib_mcu, hib_tick, hib_sr_us * TICK_US);
		set_cr(cr);
		return 1;
	}
	pmu_wr(0x12, 0x00);		/* ldo-suspend-defaults 00 40 */
	pmu_wr(0x13, 0x40);
	pmu_wr(0x09, 0xc0);		/* 깨울 사건 가리개(1 이 막음): menu·hold·ringer·usb·firewire·acc 를 연다 */
	pmu_wr(0x0a, 0xff);
	pmu_wr(0x0b, 0xbf);
	pmu_wr(0x0c, 0xae);
	for (i = 0; i < 8; i++)
		pmu_wr(0x50 + i, hib_gpio_q[i]);
	for (i = 1; i <= 4; i++)	/* 쌓인 사건을 읽어 비운다 */
		pmu_rd(i);
	pmu_wr(0x10, r10 | 4);
	pmu_wr(0x16, 4);
	pmu_wr(0x10, r10 & ~4);
	if (hib_rev4)
		pmu_wr(0x24, hib_old_of(0x24) | 0x80);
	pmu_wr(0x6f, 0x80);		/* LLB 에게 남기는 쪽지 */
	pmu_wr(0x0d, (r0d & 0xc9) | 0x26);	/* 'pmu go hib' */
	if (hib_sr) {
		hib_sr_res = s5l_mem_sleep(hib_mcu, hib_tick, 15 * 1000 * 1000 * TICK_US);
		goto undo;
	}

mcu:
	/* 잠 도우미: 8배 잦은 갱신으로 800us, 그 뒤 자가 갱신 비트 */
	writel(x >> 3, hib_mcu + 0x10);
	hib_wait(800 * TICK_US);
	writel(x | 0x4000, hib_mcu + 0x10);
	hib_wait(10 * TICK_US);
	for (i = 0; i < 4; i++) {
		(void)readl(hib_tail + i * 0x1000);
		(void)*(volatile u32 *)(page + i * 0x1000);	/* 메모리 맨 앞 16KB(선형 매핑) */
	}
	dsb();
wait:
	hib_wait((hib_dry ? 3 : 15) * 1000 * 1000 * TICK_US);

undo:
	/* 전원이 안 끊겼다. 되돌린다(나머지 칸은 부른 쪽이 되돌린다) */
	if (hib_dry != 1)
		writel(refresh, hib_mcu + 0x10);
	if (!hib_dry) {
		pmu_wr(0x6f, hib_old_of(0x6f));
		pmu_wr(0x0d, r0d);
	}
	set_cr(cr);
	return 1;
}

/* 뒷불을 한 번 켰다 끈다(on_ms 켬, 0.6초 끔). 잠들기 전 hib 도구가 뒷불을 꺼 둔다 */
static void hib_flash_ms(unsigned int on_ms)
{
	hib_cp++;
	if (!hib_say)
		return;
	if (hib_bright >= 0)
		pmu_wr(0x25, hib_bright);	/* 깨어난 뒤 LLB 가 밝기를 바꿨을 수 있어 잠들기 전 값으로 */
	pmu_wr(0x26, 5);
	hib_wait(on_ms * 1000 * TICK_US);
	pmu_wr(0x26, 4);
	hib_wait(600 * 1000 * TICK_US);
}
static void hib_flash(void) { hib_flash_ms(400); }

/* 시험: 인터럽트가 켜진 채 0.2초 기다리는 동안 jiffies 가 늘면 타이머 인터럽트가 온다 */
static int hib_jiffies = -1;

/*
 * 시험(v41): 잠든 동안 메모리가 상했는지 본다. 64KB 칸마다 합을 내어 cpu_suspend 바로 앞과 뒤를 견준다.
 * 그 사이에 원래 바뀌는 것(커널 자료 구역, 지금 스택, 맨 앞 칸, 화면·램 기록 자리)은 뺀다. debugfs 의 mem 에 다른 칸을 적는다.
 */
#define MEM_BASE	0x40000000
#define MEM_BLK		0x10000
#define MEM_N		(0xfc00000 / MEM_BLK)
static u32 hib_sum[MEM_N];
static u16 hib_bad[64];
static unsigned int hib_nbad;
static bool hib_mem_have;
static const u16 hib_mcu_off[] = { 0x0c, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x24, 0x28, 0x2c, 0x30, 0x34, 0x38, 0x3c, 0x40, 0x44, 0x48, 0x4c, 0x50 };
static u32 hib_mcu_v[2][ARRAY_SIZE(hib_mcu_off)];
static void hib_pulse(unsigned int on_ms, unsigned int off_ms);

/* 앞 48MB 는 사본을 위쪽 메모리에 두고, 달라진 낱말의 주소와 앞뒤 값을 적는다. 사본이 상했으면 거꾸로 견준다 */
#define MEM_COPY	768
#define MEM_DIFF	256
static u32 *hib_copy[MEM_COPY];
static struct { u32 pa, was, now; } hib_diff[MEM_DIFF];
static unsigned int hib_ndiff, hib_down, hib_up, hib_unfixed;

static bool hib_mem_skip(unsigned int n)
{
	phys_addr_t lo = MEM_BASE + n * MEM_BLK, hi = lo + MEM_BLK;
	int i;

	if (!n || !memblock_is_map_memory(lo))
		return true;
	if (lo < __pa_symbol(_end) && hi > __pa_symbol(_sdata))
		return true;
	for (i = 0; i < THREAD_SIZE; i += PAGE_SIZE) {
		void *sp = current->stack + i;
		phys_addr_t pa = is_vmalloc_addr(sp) ? PFN_PHYS(vmalloc_to_pfn(sp)) : __pa(sp);

		if (pa >= lo && pa < hi)
			return true;
	}
	return false;
}

static noinline u32 hib_block_sum(unsigned int n)
{
	const u32 *q = phys_to_virt(MEM_BASE + n * MEM_BLK), *e = q + MEM_BLK / 4;
	u32 s = n;

	for (; q < e; q += 4)
		s = rol32(rol32(rol32(rol32(s, 1) + q[0], 1) + q[1], 1) + q[2], 1) + q[3];
	return s;
}

static void hib_diff_block(const u32 *was, const u32 *now)
{
	int i;

	for (i = 0; i < MEM_BLK / 4; i++) {
		if (was[i] == now[i])
			continue;
		hib_down += hweight32(was[i] & ~now[i]);
		hib_up += hweight32(now[i] & ~was[i]);
		if (hib_ndiff < MEM_DIFF) {
			hib_diff[hib_ndiff].pa = __pa(now + i);
			hib_diff[hib_ndiff].was = was[i];
			hib_diff[hib_ndiff].now = now[i];
		}
		hib_ndiff++;
	}
}

static void hib_mem_before(void)
{
	int i;

	for (i = 0; i < MEM_COPY; i++)
		if (hib_copy[i] && !hib_mem_skip(i))
			memcpy(hib_copy[i], phys_to_virt(MEM_BASE + i * MEM_BLK), MEM_BLK);
	for (i = 0; i < MEM_N; i++)
		if (!hib_mem_skip(i))
			hib_sum[i] = hib_block_sum(i);
	for (i = 0; i < ARRAY_SIZE(hib_mcu_off); i++)
		hib_mcu_v[0][i] = readl(hib_mcu + hib_mcu_off[i]);
}

static void hib_mem_after(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(hib_mcu_off); i++)
		hib_mcu_v[1][i] = readl(hib_mcu + hib_mcu_off[i]);
	hib_nbad = hib_unfixed = 0;
	for (i = 0; i < MEM_N; i++) {
		if (hib_mem_skip(i) || hib_sum[i] == hib_block_sum(i))
			continue;
		if (hib_nbad < ARRAY_SIZE(hib_bad))
			hib_bad[hib_nbad] = i;
		hib_nbad++;
		if (i >= MEM_COPY || !hib_copy[i])
			hib_unfixed++;
	}
	hib_ndiff = hib_down = hib_up = 0;
	for (i = 0; i < MEM_COPY; i++) {
		u32 *q = phys_to_virt(MEM_BASE + i * MEM_BLK);

		if (!hib_copy[i] || hib_mem_skip(i))
			continue;
		if (hib_block_sum(i) == hib_sum[i]) {
			hib_diff_block(q, hib_copy[i]);
			continue;
		}
		hib_diff_block(hib_copy[i], q);
		memcpy(q, hib_copy[i], MEM_BLK);	/* 상한 칸을 되돌린다. 커널 코드 자리도 있어 시험판은 STRICT_KERNEL_RWX 를 끈다 */
		if (hib_block_sum(i) != hib_sum[i])
			hib_unfixed++;
	}
	flush_cache_all();	/* 되돌린 코드가 I-캐시에도 보이게 */
	hib_mem_have = true;
}

static void hib_copy_get(void)
{
	struct page *pg, *next;
	LIST_HEAD(low);
	int i;

	/* 사본은 앞 48MB 밖에 둔다. 안에 두면 사본의 사본이 떠져 되돌릴 때 엉킨다(v44) */
	for (i = 1; i < MEM_COPY; i++) {
		while (!hib_copy[i]) {
			pg = alloc_pages(GFP_KERNEL | __GFP_NOWARN, get_order(MEM_BLK));
			if (!pg)
				break;
			if (page_to_phys(pg) < MEM_BASE + MEM_COPY * MEM_BLK)
				list_add(&pg->lru, &low);
			else
				hib_copy[i] = page_address(pg);
		}
	}
	list_for_each_entry_safe(pg, next, &low, lru)
		__free_pages(pg, get_order(MEM_BLK));
}

static void hib_copy_put(void)
{
	int i;

	for (i = 0; i < MEM_COPY; i++) {
		free_pages((unsigned long)hib_copy[i], get_order(MEM_BLK));
		hib_copy[i] = NULL;
	}
}

static int mem_show(struct seq_file *m, void *v)
{
	int i;

	if (!hib_mem_have)
		return 0;
	seq_printf(m, "bad %u of %u\n", hib_nbad, MEM_N);
	seq_printf(m, "words %u down %u up %u unfixed %u\n", hib_ndiff, hib_down, hib_up, hib_unfixed);
	for (i = 0; i < hib_ndiff && i < MEM_DIFF; i++)
		seq_printf(m, "w %08x %08x -> %08x\n", hib_diff[i].pa, hib_diff[i].was, hib_diff[i].now);
	for (i = 0; i < hib_nbad && i < ARRAY_SIZE(hib_bad); i++)
		seq_printf(m, "%08x\n", MEM_BASE + hib_bad[i] * MEM_BLK);
	for (i = 0; i < ARRAY_SIZE(hib_mcu_off); i++)
		seq_printf(m, "mcu %02x %08x -> %08x\n", hib_mcu_off[i], hib_mcu_v[0][i], hib_mcu_v[1][i]);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mem);

/* 깨어난 직후 CPU 스위치(0xBF100078). LLB 가 '쉬면 전원 끊기'를 켜 두면 첫 WFI 에서 CPU 가 꺼진다 */
static int hib_light;	/* 잠들기 전 뒷불(0x26) */
static u32 hib_cpu_old, hib_cpu_new, hib_poll, hib_cpufix;	/* cpufix 0 그대로, 1 CPU_OFF 만 내림, 2 옛 값 통째로 */

static int s5l_suspend_enter(suspend_state_t state)
{
	int i, r, r07, rev;

	if (!hib_have_marker)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(hib_reg); i++)
		if ((hib_old[i] = pmu_rd(hib_reg[i])) < 0)
			return -EIO;
	r07 = pmu_rd(0x07);
	rev = pmu_rd(0x00);
	hib_bright = pmu_rd(0x25);
	hib_light = pmu_rd(0x26);
	if (r07 < 0 || rev < 0)
		return -EIO;
	hib_rev4 = (rev & 0xf) == 4;
	/* gpio-quiesce-defaults(iOS 장치 트리): 핀마다 마스크·값. AppleD1755PMU e6bbc 와 같은 셈 */
	for (i = 0; i < 8; i++) {
		static const u8 q[16] = { 0x00, 0x00, 0x00, 0x00, 0xff, 0x18, 0x00, 0x00,
					  0xc0, 0xc0, 0xff, 0xf8, 0xc0, 0xc0, 0xe0, 0xe0 };
		int m = q[2 * i], set = q[2 * i] & q[2 * i + 1];

		if ((m & 0xe0) == 0xc0 && (set & 0xc0) == 0xc0) {
			m |= 0x20;
			if (r07 & BIT(i))
				set |= 0x20;
		}
		hib_gpio_q[i] = (hib_old_of(0x50 + i) & ~m) | set;
	}

	memcpy(page + 0x80, "XSOMPSUS", 8);
	memcpy(page + 0x90, hib_marker, 16);
	if ((readl_relaxed(remap) & REMAP_MASK) != REMAP_DRAM)
		writel((readl_relaxed(remap) & ~REMAP_MASK) | REMAP_DRAM, remap);
	hib_tries++;

	for (i = 0; i < PMGR_N; i++)
		hib_pm_old[i] = readl(hib_pmgr + 4 * i);

	/* 0: 잠 직전. 짧게 한 번(0.15초). 이것이 보이면 커널이 장치들을 재우고 여기까지 왔다 */
	if (hib_say) {
		pmu_wr(0x26, 5);
		hib_wait(150 * 1000 * TICK_US);
		pmu_wr(0x26, 4);
		hib_wait(600 * 1000 * TICK_US);
	}

	if (hib_check)
		hib_mem_before();
	hib_t[0] = readl(hib_tick);
	r = cpu_suspend(0, s5l_hib);
	hib_t[1] = readl(hib_tick);

	if (!r) {
		/* 무엇보다 먼저: LLB 가 남긴 클럭 블록을 떠 두고, 클럭 스위치를 잠들기 전으로 */
		hib_gate_restore(false);
		hib_cpu_old = hib_pm_old[0x78 / 4];
		hib_cpu_new = hib_pm_new[0x78 / 4];
		if (hib_cpufix == 1 && (hib_cpu_new & CPU_OFF))
			writel(hib_cpu_new & ~CPU_OFF, power);
		else if (hib_cpufix == 2 && hib_cpu_new != hib_cpu_old)
			writel(hib_cpu_old, power);
		dsb();
	} else if (hib_dry && hib_gates) {
		hib_gate_restore(true);
	}
	if (hib_check)
		hib_mem_after();
	if (r) {
		hib_abort++;
	} else {
		hib_woke++;
		hib_woke_6f = pmu_rd(0x6f);
	}
	for (i = 0; i < ARRAY_SIZE(hib_reg); i++)
		pmu_wr(hib_reg[i], hib_old[i]);
	if (hib_bright >= 0)		/* 밝기와 뒷불은 LLB 가 바꿨을 수 있다 */
		pmu_wr(0x25, hib_bright);
	if (hib_light == 4 || hib_light == 5)
		pmu_wr(0x26, hib_light);
	memset(page + 0x80, 0, 0x20);
	/* 1: cpu_suspend 에서 돌아와 전원 칩 값을 되돌림. CPU 스위치가 바뀌어 있었으면 2초 */
	hib_flash_ms(!r && hib_cpu_new != hib_cpu_old ? 2000 : 400);
	return r ? -EBUSY : 0;
}

/* 2: syscore 복원(VIC·GPIO·시간) 뒤, 인터럽트를 켠 다음. 타이머 인터럽트가 안 오면 2초 길게 번쩍인다 */
static void s5l_suspend_wake(void)
{
	unsigned long j = jiffies;

	hib_t[2] = readl(hib_tick);
	if (!hib_cp || !hib_say)
		return;
	hib_wait(200 * 1000 * TICK_US);
	hib_jiffies = jiffies - j;
	hib_flash_ms(hib_jiffies ? 400 : 2000);
	{	/* 메모리 검사 결과: 1 그대로, 2 몇 칸 다름, 3 열 칸 넘게 다름 */
		int i, n = !hib_nbad ? 1 : hib_nbad < 10 ? 2 : 3;

		hib_wait(2500 * 1000 * TICK_US);
		for (i = 0; i < n; i++)
			hib_pulse(300, 600);
		hib_wait(2500 * 1000 * TICK_US);
	}
	/* 3: 깨어난 뒤 처음으로 다른 일(커널 스레드)에 CPU 를 넘겨 본다. 여기서 멈추면 장치 복원이 아니라 누군가 도는 일이 범인이다 */
	msleep(100);
	hib_flash();
}

/* 3·4: 이 장치의 noirq·early 복원(dpm_resume_noirq·dpm_resume_early 안) */
static int s5l_idle_resume_noirq(struct device *dev)
{
	return 0;
}

/*
 * 시험(v38): 장치마다 noirq 복원 단계를 적는다. 차례 복원(10 표시 뒤)이 3초 안에 끝나지 않으면
 * 타이머가 뒷불로 알린다: 멈춘 장치 순번(십의 자리 긴 번쩍, 일의 자리 짧은 번쩍) · 쉼 · 단계 · 쉼 · 덜 끝난 비동기 수.
 * 순번과 장치 이름은 건식 잠 뒤 debugfs devs 로 본다.
 */
#define HIB_DEVS 192
static struct { struct device *dev; void *cb; u8 step, async; unsigned long j1, j4; } hib_devs[HIB_DEVS];
static int hib_devn, hib_cur = -1;
static bool hib_rec;
static DEFINE_SPINLOCK(hib_devs_lock);
static struct timer_list hib_watch;
static unsigned int hib_watch_n;

void pm_debug_dev(struct device *dev, int step, bool async, void *cb);
void pm_debug_dev(struct device *dev, int step, bool async, void *cb)
{
	unsigned long fl;
	int i;

	if (!hib_rec)
		return;
	spin_lock_irqsave(&hib_devs_lock, fl);
	for (i = hib_devn - 1; i >= 0 && hib_devs[i].dev != dev; i--)
		;
	if (i < 0 && hib_devn < HIB_DEVS) {
		i = hib_devn++;
		hib_devs[i].dev = dev;
		hib_devs[i].async = async;
	}
	if (i >= 0) {
		hib_devs[i].step = step;
		if (step == 1)
			hib_devs[i].j1 = jiffies;
		if (step == 4)
			hib_devs[i].j4 = jiffies;
		if (cb)
			hib_devs[i].cb = cb;
		if (!async)
			hib_cur = i;
	}
	spin_unlock_irqrestore(&hib_devs_lock, fl);
}

static void hib_pulse(unsigned int on_ms, unsigned int off_ms)
{
	pmu_wr(0x26, 5);
	hib_wait(on_ms * 1000 * TICK_US);
	pmu_wr(0x26, 4);
	hib_wait(off_ms * 1000 * TICK_US);
}

static void hib_watch_fn(struct timer_list *t)
{
	int i, n = hib_cur + 1, st = hib_cur >= 0 ? hib_devs[hib_cur].step : 0, busy = 0;

	for (i = 0; i < hib_devn; i++)
		if (hib_devs[i].async && hib_devs[i].step < 4)
			busy++;
	hib_watch_n++;
	if (hib_bright >= 0)
		pmu_wr(0x25, hib_bright);
	for (i = 0; i < n / 10; i++)
		hib_pulse(1200, 600);
	for (i = 0; i < n % 10; i++)
		hib_pulse(300, 600);
	hib_wait(2500 * 1000 * TICK_US);
	for (i = 0; i < st; i++)
		hib_pulse(300, 600);
	hib_wait(2500 * 1000 * TICK_US);
	for (i = 0; i < busy; i++)
		hib_pulse(300, 600);
}

/* 3·4·5: dpm_resume_noirq 안(장치 noirq 복원 끝, resume_device_irqs 뒤, 깨우기 인터럽트 풀기 뒤). 시험용 */
void pm_debug_mark(int n);
void pm_debug_mark(int n)
{
	if (n == 10 && hib_cp && hib_say)
		mod_timer(&hib_watch, jiffies + 3 * HZ);	/* v38 과 같게. 깨어나는 것을 본 판이 이것뿐이다 */
	if (n == 11)
		timer_delete(&hib_watch);
	if (hib_cp)
		hib_flash();
}

static int devs_show(struct seq_file *m, void *v)
{
	int i;

	seq_printf(m, "n %d cur %d\n", hib_devn, hib_cur + 1);
	for (i = 0; i < hib_devn; i++)
		seq_printf(m, "%3d %s step %u %-24s %s %ps\n", i + 1, hib_devs[i].async ? "async" : "sync ",
			   hib_devs[i].step, dev_name(hib_devs[i].dev),
			   hib_devs[i].dev->driver ? hib_devs[i].dev->driver->name : "-", hib_devs[i].cb);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(devs);

static int s5l_idle_resume_early(struct device *dev)
{
	if (hib_cp)
		hib_flash();
	return 0;
}

/* 3: 장치들의 noirq·early 복원 뒤 */
static void s5l_suspend_finish(void)
{
	if (hib_cp)
		hib_flash();
}

/* 4: 모든 장치 복원과 프로그램 녹이기 뒤 */
static int s5l_pm_notify(struct notifier_block *nb, unsigned long ev, void *p)
{
	if (ev == PM_SUSPEND_PREPARE) {
		if (hib_check)
			hib_copy_get();
		hib_cp = 0;
		hib_devn = 0;
		hib_cur = -1;
		hib_rec = true;
		if (hib_poll)
			cpu_idle_poll_ctrl(true);	/* 시험: 잠 길 내내 WFI 를 쓰지 않는다 */
	} else if (ev == PM_POST_SUSPEND) {
		int i;

		hib_t[3] = readl(hib_tick);
		hib_rec = false;
		hib_copy_put();
		pr_info("s5l hib: post j=%lu cp %u devn %d watch %u bad %u\n", jiffies, hib_cp, hib_devn, hib_watch_n, hib_nbad);
		for (i = 0; i < hib_devn; i++)
			if (hib_devs[i].j4 != hib_devs[i].j1 || hib_devs[i].step != 4)
				pr_info("s5l hib: dev %d %s step %u j %lu..%lu\n", i + 1, dev_name(hib_devs[i].dev),
					hib_devs[i].step, hib_devs[i].j1, hib_devs[i].j4);
		if (hib_cp)
			hib_flash();
		if (hib_poll)
			cpu_idle_poll_ctrl(false);
	}
	return NOTIFY_OK;
}

static struct notifier_block s5l_pm_nb = { .notifier_call = s5l_pm_notify };

static const struct platform_suspend_ops s5l_suspend_ops = {
	.valid = suspend_valid_only_mem,
	.enter = s5l_suspend_enter,
	.wake = s5l_suspend_wake,
	.finish = s5l_suspend_finish,
};

static ssize_t marker_write(struct file *f, const char __user *u, size_t n, loff_t *pos)
{
	u8 b[16];

	if (n != sizeof(b) || copy_from_user(b, u, sizeof(b)))
		return -EINVAL;
	memcpy(hib_marker, b, sizeof(b));
	hib_have_marker = true;
	memzero_explicit(b, sizeof(b));
	return n;
}

static const struct file_operations marker_fops = {
	.owner = THIS_MODULE,
	.write = marker_write,
};

static int hib_show(struct seq_file *m, void *v)
{
	seq_printf(m, "marker %s tries %u woke %u abort %u woke_6f %d dry %u cp %u jiffies %d\n",
		   hib_have_marker ? "set" : "none", hib_tries, hib_woke, hib_abort, hib_woke_6f,
		   hib_dry, hib_cp, hib_jiffies);
	seq_printf(m, "us before %u back %u irq %u thawed %u\n", hib_t[0] / 24, hib_t[1] / 24, hib_t[2] / 24, hib_t[3] / 24);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(hib);

/* 마지막으로 깨어났을 때 클럭 블록에서 잠들기 전과 다른 칸: 자리 전 후 */
static int pmgr_show(struct seq_file *m, void *v)
{
	if (!hib_pm_have) {
		seq_puts(m, "none\n");
		return 0;
	}
	seq_printf(m, "gates %u gate_fix %u gate_bad %u cpu %08x -> %08x poll %u\n", hib_gates, hib_gate_fix,
		   hib_gate_bad, hib_cpu_old, hib_cpu_new, hib_poll);
	seq_printf(m, "cpufix %u idle_skip %u idle_seen %08x\n", hib_cpufix, idle_skip, idle_seen);
	for (int i = 0; i < PMGR_N; i++)
		if (hib_pm_old[i] != hib_pm_new[i])
			seq_printf(m, "%03x %08x %08x\n", 4 * i, hib_pm_old[i], hib_pm_new[i]);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(pmgr);

static int s5l_hib_probe(struct dentry *dir)
{
	hib_gpio = ioremap(HIB_GPIO, 0x1000);	/* GPIO 드라이버가 이미 차지한 자리라 요청 없이 비춘다 */
	hib_mcu = ioremap(HIB_MCU, 0x1000);
	hib_tick = ioremap(HIB_TICK, 4);
	hib_tail = ioremap(HIB_TAIL, 0x4000);
	hib_pmgr = ioremap(HIB_PMGR, 0x1000);
	if (!hib_gpio || !hib_mcu || !hib_tick || !hib_tail || !hib_pmgr)
		return -ENOMEM;
	debugfs_create_file("marker", 0200, dir, NULL, &marker_fops);
	debugfs_create_file("hib", 0400, dir, NULL, &hib_fops);
	debugfs_create_u32("dry", 0600, dir, &hib_dry);
	debugfs_create_file("pmgr", 0400, dir, NULL, &pmgr_fops);
	debugfs_create_u32("flash", 0600, dir, &hib_say);
	debugfs_create_u32("check", 0600, dir, &hib_check);
	debugfs_create_u32("gates", 0600, dir, &hib_gates);
	debugfs_create_u32("sr", 0600, dir, &hib_sr);
	debugfs_create_u32("sr_us", 0600, dir, &hib_sr_us);
	debugfs_create_x32("sr_res", 0400, dir, &hib_sr_res);
	debugfs_create_u32("poll", 0600, dir, &hib_poll);
	debugfs_create_u32("cpufix", 0600, dir, &hib_cpufix);
	debugfs_create_file("devs", 0400, dir, NULL, &devs_fops);
	debugfs_create_file("mem", 0400, dir, NULL, &mem_fops);
	timer_setup(&hib_watch, hib_watch_fn, 0);
	register_pm_notifier(&s5l_pm_nb);
	suspend_set_ops(&s5l_suspend_ops);
	return 0;
}
static const struct dev_pm_ops s5l_idle_pm_ops = {
	.resume_noirq = s5l_idle_resume_noirq,
	.resume_early = s5l_idle_resume_early,
};
#define S5L_IDLE_PM	(&s5l_idle_pm_ops)
#else
static int s5l_hib_probe(struct dentry *dir) { return 0; }
#define S5L_IDLE_PM	NULL
#endif

static int s5l_idle_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource res;
	struct dentry *dir;
	u32 l2;
	int r;

	remap = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(remap))
		return PTR_ERR(remap);
	power = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(power))
		return PTR_ERR(power);
	r = of_reserved_mem_region_to_resource(dev->of_node, 0, &res);
	if (r)
		return dev_err_probe(dev, r, "no page for the reset code\n");

	page_phys = res.start;
	page = phys_to_virt(page_phys);
	page_len = s5l_vec_end - s5l_vec_code;
	memcpy(page, s5l_vec_code, page_len);
	vec = page + page_len - sizeof(*vec);
	asm("mrc p15, 1, %0, c9, c0, 2" : "=r" (l2));
	vec->l2actlr = l2;
	vec->resume = __pa_symbol(cpu_resume_arm);
	__cpuc_flush_dcache_area(page, page_len);

	dir = debugfs_create_dir("s5l8920-cpuidle", NULL);
	debugfs_create_file("try", 0600, dir, NULL, &try_fops);
	r = s5l_hib_probe(dir);
	if (r)
		dev_warn(dev, "no deep sleep (%d)\n", r);
	arm_pm_idle = s5l_pm_idle;	/* cpuidle 이 멈춘 동안(잠 길)의 쉬기도 같은 검사를 거친다 */
	return cpuidle_register(&s5l_idle_driver, NULL);
}

static const struct of_device_id s5l_idle_of_match[] = {
	{ .compatible = "apple,s5l8920-cpuidle" },
	{ }
};

static struct platform_driver s5l_idle_platform_driver = {
	.probe = s5l_idle_probe,
	.driver = {
		.name = "s5l8920-cpuidle",
		.of_match_table = s5l_idle_of_match,
		.suppress_bind_attrs = true,
		.pm = S5L_IDLE_PM,
	},
};
builtin_platform_driver(s5l_idle_platform_driver);
