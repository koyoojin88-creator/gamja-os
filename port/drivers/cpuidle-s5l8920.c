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
 */
#include <linux/cpu_pm.h>
#include <linux/cpuidle.h>
#include <linux/debugfs.h>
#include <linux/io.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>
#include <asm/cpuidle.h>
#include <asm/proc-fns.h>
#include <asm/suspend.h>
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
		ARM_CPUIDLE_WFI_STATE,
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

static int s5l_idle_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource res;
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

	debugfs_create_file("try", 0600, debugfs_create_dir("s5l8920-cpuidle", NULL), NULL, &try_fops);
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
	},
};
builtin_platform_driver(s5l_idle_platform_driver);
