// SPDX-License-Identifier: GPL-2.0
/*
 * Apple S5L8920 (iPhone 3GS) timer.
 *
 * 타이머 블록(0xBF100000)의 두 가지를 쓴다.
 *  - +0x200/+0x204: 64비트로 계속 올라가는 틱 카운터, 24MHz. 시간 기준(clocksource)과 sched_clock 으로 쓴다.
 *  - +0x208: 이벤트 타이머의 남은 틱, +0x220: 1 을 쓰면 시작, 2 를 쓰면 멈추고 인터럽트를 받은 것으로 한다.
 *    끝나면 VIC0 6번 인터럽트가 온다. 한 번짜리(oneshot)로만 쓴다.
 * 레지스터 자리와 뜻은 openiBoot 소스에서 알아냈다. 이벤트 타이머 인터럽트와 틱 24MHz 는
 * 2026-12-13 기기에서 확인했다(맥 126.04초 동안 폰 126.04초).
 */
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/sched_clock.h>

#define TICKS_LO	0x200
#define TICKS_HI	0x204
#define EV_COUNT	0x208
#define EV_CTRL		0x220
#define EV_START	1
#define EV_STOP		2

static void __iomem *s5l_base;

static u64 notrace s5l_read_ticks(void)
{
	u32 hi, lo, hi2;

	/* 아래 32비트를 읽는 사이 위 32비트가 넘어가면 다시 읽는다 */
	do {
		hi = readl_relaxed(s5l_base + TICKS_HI);
		lo = readl_relaxed(s5l_base + TICKS_LO);
		hi2 = readl_relaxed(s5l_base + TICKS_HI);
	} while (hi != hi2);
	return ((u64)hi << 32) | lo;
}

static u64 s5l_cs_read(struct clocksource *cs)
{
	return s5l_read_ticks();
}

static struct clocksource s5l_cs = {
	.name	= "s5l8920-ticks",
	.rating	= 300,
	.read	= s5l_cs_read,
	.mask	= CLOCKSOURCE_MASK(64),
	.flags	= CLOCK_SOURCE_IS_CONTINUOUS,
};

static int s5l_set_next_event(unsigned long delta, struct clock_event_device *evt)
{
	/* 먼저 멈춘다. 돌고 있는 타이머에 새 값을 쓰면, 시작을 쓰기 전에 0 이 된 알람의 인터럽트가 사라져
	 * 타이머가 영영 멈춘다(2026-12-15 클럭을 절반으로 낮춘 기기에서 15초에 한 번꼴로 봤다). */
	writel(EV_STOP, s5l_base + EV_CTRL);
	writel(delta, s5l_base + EV_COUNT);
	writel(EV_START, s5l_base + EV_CTRL);
	return 0;
}

static int s5l_shutdown(struct clock_event_device *evt)
{
	writel(EV_STOP, s5l_base + EV_CTRL);
	return 0;
}

static struct clock_event_device s5l_ce = {
	.name			= "s5l8920-event",
	.features		= CLOCK_EVT_FEAT_ONESHOT,
	.rating			= 300,
	.set_next_event		= s5l_set_next_event,
	.set_state_shutdown	= s5l_shutdown,
	.set_state_oneshot	= s5l_shutdown,
	.tick_resume		= s5l_shutdown,
};

static irqreturn_t s5l_timer_irq(int irq, void *dev_id)
{
	struct clock_event_device *evt = dev_id;

	writel(EV_STOP, s5l_base + EV_CTRL);	/* 받았다고 알린다 */
	evt->event_handler(evt);
	return IRQ_HANDLED;
}

static int __init s5l8920_timer_init(struct device_node *np)
{
	u32 rate = 24000000;
	int irq, ret;

	s5l_base = of_iomap(np, 0);
	if (!s5l_base) {
		pr_err("s5l8920-timer: cannot map registers\n");
		return -ENXIO;
	}
	of_property_read_u32(np, "clock-frequency", &rate);

	irq = irq_of_parse_and_map(np, 0);
	if (!irq) {
		pr_err("s5l8920-timer: no interrupt\n");
		return -EINVAL;
	}

	writel(EV_STOP, s5l_base + EV_CTRL);

	sched_clock_register(s5l_read_ticks, 64, rate);
	ret = clocksource_register_hz(&s5l_cs, rate);
	if (ret)
		return ret;

	ret = request_irq(irq, s5l_timer_irq, IRQF_TIMER, "s5l8920-timer", &s5l_ce);
	if (ret)
		return ret;

	s5l_ce.cpumask = cpu_possible_mask;
	s5l_ce.irq = irq;
	clockevents_config_and_register(&s5l_ce, rate, 0x10, 0xffffffff);

	pr_info("s5l8920-timer: %u Hz, irq %d\n", rate, irq);
	return 0;
}
TIMER_OF_DECLARE(s5l8920, "apple,s5l8920-timer", s5l8920_timer_init);
