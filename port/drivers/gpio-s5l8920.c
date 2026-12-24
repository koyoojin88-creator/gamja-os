// SPDX-License-Identifier: GPL-2.0
/*
 * Apple S5L8920 (iPhone 3GS) GPIO 와 핀 인터럽트.
 *
 * 블록 0x83000000. 핀 하나에 32비트 낱말 하나(포트 x 8 + 핀)이고 인터럽트 설정도 그 안에 있다.
 *  - 비트 0: 값
 *  - 비트 1~3: 0 들어옴, 2 내보냄, 4 높으면·6 낮으면·8 올라갈 때·A 내려갈 때·C 바뀔 때마다 인터럽트
 *  - 비트 4: 인터럽트 막기
 *  - 비트 5·6: 다른 부품이 쓰는 핀, 비트 9: 값 읽기
 *  - 나머지(당겨 두는 저항으로 보이는 7·8 포함)는 뜻을 확인하지 않았다. iBSS 가 둔 대로 둔다.
 * +0x800 부터 낱말 일곱 개가 울린 핀이다(핀 32개씩). 1 을 쓰면 지워진다. 모든 핀이 VIC 94번 한 줄로 온다.
 * 뜻은 iOS 6.1.6 의 AppleS5L8920XGPIOIC 에서 읽었다. 오름(8)과 내림(A)은 거기 적힌 순서로 정한 것이고 써 보지 않았다.
 * 옛 칩(S5L8900)의 핀 인터럽트 회로 0x39A00000 은 이 칩에 없다.
 * 깊은 잠에서는 SoC 전원이 끊겨 핀 설정이 사라진다. 잠들기 전에 핀 낱말을 모두 적어 두고 깨면 그대로 되쓴다(syscore).
 */
#include <linux/gpio/driver.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/syscore_ops.h>

#define PIN(n)		((n) * 4)
#define STATUS(g)	(0x800 + (g) * 4)
#define NPINS		(0x2e * 8)
#define NGROUPS		7
#define NIRQS		(NGROUPS * 32)	/* 포트 1B 까지. 그 뒤 핀은 인터럽트가 없고 비트의 뜻도 모른다 */

#define P_DATA		BIT(0)
#define P_MODE		GENMASK(3, 1)
#define  M_OUT		0x2
#define  M_HIGH		0x4
#define  M_LOW		0x6
#define  M_RISE		0x8
#define  M_FALL		0xa
#define  M_BOTH		0xc
#define  M_OTHER	0xe
#define P_MASKED	BIT(4)
#define P_FUNC		GENMASK(6, 5)
#define P_READ		BIT(9)

struct s5l_gpio {
	struct gpio_chip gc;
	void __iomem *base;
	raw_spinlock_t lock;
};

static void s5l_gpio_rmw(struct s5l_gpio *g, unsigned int pin, u32 clear, u32 set)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&g->lock, flags);
	writel((readl(g->base + PIN(pin)) & ~clear) | set, g->base + PIN(pin));
	raw_spin_unlock_irqrestore(&g->lock, flags);
}

static int s5l_gpio_get(struct gpio_chip *gc, unsigned int pin)
{
	struct s5l_gpio *g = gpiochip_get_data(gc);

	return readl(g->base + PIN(pin)) & P_DATA;
}

static int s5l_gpio_set(struct gpio_chip *gc, unsigned int pin, int value)
{
	s5l_gpio_rmw(gpiochip_get_data(gc), pin, P_DATA, value ? P_DATA : 0);
	return 0;
}

static int s5l_gpio_get_direction(struct gpio_chip *gc, unsigned int pin)
{
	struct s5l_gpio *g = gpiochip_get_data(gc);

	return (readl(g->base + PIN(pin)) & P_MODE) == M_OUT ?
		GPIO_LINE_DIRECTION_OUT : GPIO_LINE_DIRECTION_IN;
}

static int s5l_gpio_direction_input(struct gpio_chip *gc, unsigned int pin)
{
	struct s5l_gpio *g = gpiochip_get_data(gc);
	u32 mode = readl(g->base + PIN(pin)) & P_MODE;

	/* 인터럽트 설정이 되어 있으면 그대로 둔다. 그것도 들어오는 핀이다 */
	if (mode == M_OUT || mode == M_OTHER)
		mode = 0;
	s5l_gpio_rmw(g, pin, P_MODE | P_FUNC, mode | P_READ);
	return 0;
}

static int s5l_gpio_direction_output(struct gpio_chip *gc, unsigned int pin, int value)
{
	s5l_gpio_rmw(gpiochip_get_data(gc), pin, P_MODE | P_FUNC | P_DATA,
		     M_OUT | P_MASKED | P_READ | (value ? P_DATA : 0));
	return 0;
}

static void s5l_gpio_irq_ack(struct irq_data *d)
{
	struct s5l_gpio *g = gpiochip_get_data(irq_data_get_irq_chip_data(d));
	irq_hw_number_t pin = irqd_to_hwirq(d);

	writel(BIT(pin % 32), g->base + STATUS(pin / 32));
}

static void s5l_gpio_irq_mask(struct irq_data *d)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);

	s5l_gpio_rmw(gpiochip_get_data(gc), irqd_to_hwirq(d), 0, P_MASKED);
	gpiochip_disable_irq(gc, irqd_to_hwirq(d));
}

static void s5l_gpio_irq_unmask(struct irq_data *d)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);

	gpiochip_enable_irq(gc, irqd_to_hwirq(d));
	/* 높낮이로 오는 것은 부품이 손을 뗀 뒤에 지워야 남지 않는다 */
	if (irqd_is_level_type(d))
		s5l_gpio_irq_ack(d);
	s5l_gpio_rmw(gpiochip_get_data(gc), irqd_to_hwirq(d), P_MASKED, 0);
}

static int s5l_gpio_irq_set_type(struct irq_data *d, unsigned int type)
{
	struct s5l_gpio *g = gpiochip_get_data(irq_data_get_irq_chip_data(d));
	u32 mode;

	if (irqd_to_hwirq(d) >= NIRQS)
		return -EINVAL;
	switch (type) {
	case IRQ_TYPE_LEVEL_HIGH:	mode = M_HIGH; break;
	case IRQ_TYPE_LEVEL_LOW:	mode = M_LOW; break;
	case IRQ_TYPE_EDGE_RISING:	mode = M_RISE; break;
	case IRQ_TYPE_EDGE_FALLING:	mode = M_FALL; break;
	case IRQ_TYPE_EDGE_BOTH:	mode = M_BOTH; break;
	default:
		return -EINVAL;
	}
	s5l_gpio_rmw(g, irqd_to_hwirq(d), P_MODE | P_FUNC, mode | P_READ);
	s5l_gpio_irq_ack(d);
	irq_set_handler_locked(d, type & IRQ_TYPE_LEVEL_MASK ?
			       handle_level_irq : handle_edge_irq);
	return 0;
}

static const struct irq_chip s5l_gpio_irq_chip = {
	.name		= "s5l8920-gpio",
	.irq_ack	= s5l_gpio_irq_ack,
	.irq_mask	= s5l_gpio_irq_mask,
	.irq_unmask	= s5l_gpio_irq_unmask,
	.irq_set_type	= s5l_gpio_irq_set_type,
	.flags		= IRQCHIP_IMMUTABLE,
	GPIOCHIP_IRQ_RESOURCE_HELPERS,
};

static void s5l_gpio_irq_handler(struct irq_desc *desc)
{
	struct gpio_chip *gc = irq_desc_get_handler_data(desc);
	struct s5l_gpio *g = gpiochip_get_data(gc);
	struct irq_chip *parent = irq_desc_get_chip(desc);
	int i, bit;

	chained_irq_enter(parent, desc);
	for (i = 0; i < NGROUPS; i++) {
		unsigned long up = readl(g->base + STATUS(i));

		for_each_set_bit(bit, &up, 32) {
			unsigned int pin = i * 32 + bit;

			/* 받을 곳이 없는 핀은 막는다. 두면 끝없이 울린다 */
			if (generic_handle_domain_irq(gc->irq.domain, pin)) {
				s5l_gpio_rmw(g, pin, 0, P_MASKED);
				writel(BIT(bit), g->base + STATUS(i));
			}
		}
	}
	chained_irq_exit(parent, desc);
}

#ifdef CONFIG_PM_SLEEP
static u32 s5l_gpio_saved[NPINS];

static int s5l_gpio_suspend(void *data)
{
	struct s5l_gpio *g = data;

	for (int i = 0; i < NPINS; i++)
		s5l_gpio_saved[i] = readl(g->base + PIN(i));
	return 0;
}

static void s5l_gpio_resume(void *data)
{
	struct s5l_gpio *g = data;

	for (int i = 0; i < NPINS; i++)
		writel(s5l_gpio_saved[i], g->base + PIN(i));
	for (int i = 0; i < NGROUPS; i++)
		writel(~0, g->base + STATUS(i));
}

static const struct syscore_ops s5l_gpio_syscore_ops = {
	.suspend = s5l_gpio_suspend,
	.resume = s5l_gpio_resume,
};
static struct syscore s5l_gpio_syscore = { .ops = &s5l_gpio_syscore_ops };
#endif

static int s5l_gpio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct gpio_irq_chip *girq;
	struct s5l_gpio *g;
	int irq, i, open = 0;

	g = devm_kzalloc(dev, sizeof(*g), GFP_KERNEL);
	if (!g)
		return -ENOMEM;
	raw_spin_lock_init(&g->lock);
	g->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(g->base))
		return PTR_ERR(g->base);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	g->gc.label = "s5l8920-gpio";
	g->gc.parent = dev;
	g->gc.owner = THIS_MODULE;
	g->gc.base = -1;
	g->gc.ngpio = NPINS;
	g->gc.get = s5l_gpio_get;
	g->gc.set = s5l_gpio_set;
	g->gc.get_direction = s5l_gpio_get_direction;
	g->gc.direction_input = s5l_gpio_direction_input;
	g->gc.direction_output = s5l_gpio_direction_output;

	girq = &g->gc.irq;
	gpio_irq_chip_set_chip(girq, &s5l_gpio_irq_chip);
	girq->parent_handler = s5l_gpio_irq_handler;
	girq->num_parents = 1;
	girq->parents = devm_kcalloc(dev, 1, sizeof(*girq->parents), GFP_KERNEL);
	if (!girq->parents)
		return -ENOMEM;
	girq->parents[0] = irq;
	girq->default_type = IRQ_TYPE_NONE;
	girq->handler = handle_bad_irq;

	/* 앞에서 켜 둔 핀 인터럽트를 모두 막는다. 막혀 있는 핀에는 쓰지 않는다 */
	for (i = 0; i < NIRQS; i++) {
		if (!(readl(g->base + PIN(i)) & P_MASKED)) {
			s5l_gpio_rmw(g, i, 0, P_MASKED);
			open++;
		}
	}
	for (i = 0; i < NGROUPS; i++)
		writel(~0, g->base + STATUS(i));
	dev_info(dev, "%d pins, masked %d left open\n", NPINS, open);
#ifdef CONFIG_PM_SLEEP
	s5l_gpio_syscore.data = g;
	register_syscore(&s5l_gpio_syscore);
#endif

	return devm_gpiochip_add_data(dev, &g->gc, g);
}

static const struct of_device_id s5l_gpio_of_match[] = {
	{ .compatible = "apple,s5l8920-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, s5l_gpio_of_match);

static struct platform_driver s5l_gpio_driver = {
	.probe = s5l_gpio_probe,
	.driver = {
		.name = "s5l8920-gpio",
		.of_match_table = s5l_gpio_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(s5l_gpio_driver);

MODULE_DESCRIPTION("Apple S5L8920 GPIO and pin interrupts");
MODULE_LICENSE("GPL");
