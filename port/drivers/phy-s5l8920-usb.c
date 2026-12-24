// SPDX-License-Identifier: GPL-2.0
/*
 * Apple S5L8920 (iPhone 3GS) USB 2.0 device PHY.
 *
 * iBSS 가 우리를 USB 로 받았으니 부팅 때 PHY 와 클럭은 이미 켜져 있다. 켜져 있으면 iBSS 가 둔 값을 그대로 쓴다.
 * 케이블을 뽑은 동안 PHY 를 끄면 배터리에서 나가는 전류가 11mA 준다(2026-12-16 기기에서 잼). 끄고 켜는 순서는 iOS 6.1.6 과 같다.
 * 클럭은 꺼도 더 줄지 않아 켜 둔다. 꺼진 채 레지스터를 건드리면 멈출 수 있어서다.
 * 다음 커널로 갈아탈 때는 iBSS 가 그랬듯 켜서 넘긴다. 끄는 코드가 없던 옛 커널은 PHY 를 켤 줄 모른다.
 * 블록 자리(0x86000000)와 클럭 게이트 번호는 openiBoot 소스에서 알아냈다.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>

/* 부팅 기록에 남기는 PHY 레지스터 */
#define PHY_PWR		0x00
#define PHY_CLK		0x04
#define PHY_RST		0x08
#define PHY_UNK1C	0x1c
#define PHY_UNK44	0x44

#define GATE_ON			0xf
#define PWR_ON			0x6
#define PWR_OFF			0x19
#define TUNE			0xe3f	/* iBSS 가 쓰는 값 */

struct s5l_usbphy {
	struct device *dev;
	void __iomem *base;
	void __iomem *gate;
	bool lost;	/* 깊은 잠으로 전원이 끊겼다. 레지스터 값을 믿지 않는다 */
};

static void s5l_usbphy_show(struct s5l_usbphy *p, const char *when)
{
	dev_info(p->dev, "%s gate %x pwr %x clk %x rst %x 1c %x 44 %x\n", when,
		 readl(p->gate), readl(p->base + PHY_PWR),
		 readl(p->base + PHY_CLK), readl(p->base + PHY_RST),
		 readl(p->base + PHY_UNK1C), readl(p->base + PHY_UNK44));
}

/*
 * iBSS 는 이 컨트롤러로 우리 커널을 받았으므로 그때 쓴 값이 정답지다.
 * dwc2 가 리셋하기 전에 읽어 둔다(dma 는 iBSS 가 쓴 버퍼 주소).
 */
static void s5l_usbphy_show_otg(struct device *dev)
{
	void __iomem *otg = ioremap(0x86100000, 0x1000);

	if (!otg)
		return;
	dev_info(dev, "ibss otg %x ahb %x cfg %x\n", readl(otg),
		 readl(otg + 0x008), readl(otg + 0x00c));
	dev_info(dev, "ibss msk %x rxf %x txf %x\n", readl(otg + 0x018),
		 readl(otg + 0x024), readl(otg + 0x028));
	dev_info(dev, "ibss dcf %x dct %x dst %x\n", readl(otg + 0x800),
		 readl(otg + 0x804), readl(otg + 0x808));
	dev_info(dev, "ibss o0 %x siz %x dma %x\n", readl(otg + 0xb00),
		 readl(otg + 0xb10), readl(otg + 0xb14));
	dev_info(dev, "ibss i0 %x siz %x dma %x\n", readl(otg + 0x900),
		 readl(otg + 0x910), readl(otg + 0x914));
	iounmap(otg);
}

static int s5l_usbphy_init(struct phy *phy)
{
	struct s5l_usbphy *p = phy_get_drvdata(phy);
	u32 v;

	v = readl(p->gate);
	if ((v & GATE_ON) != GATE_ON)
		writel(v | GATE_ON, p->gate);

	return 0;
}

static void s5l_usbphy_reset(struct s5l_usbphy *p)
{
	writel(1, p->base + PHY_RST);
	udelay(20);
	writel(0, p->base + PHY_RST);
	usleep_range(1000, 1500);
}

static int s5l_usbphy_power_on(struct phy *phy)
{
	struct s5l_usbphy *p = phy_get_drvdata(phy);

	if (p->lost)
		s5l_usbphy_show(p, "lost");
	else if (readl(p->base + PHY_PWR) == PWR_ON)
		return 0;
	p->lost = false;
	writel(0xf, p->base + PHY_PWR);
	writel(1, p->base + PHY_CLK);
	writel(TUNE, p->base + PHY_UNK44);
	usleep_range(100, 200);
	writel(PWR_ON, p->base + PHY_PWR);
	s5l_usbphy_reset(p);
	s5l_usbphy_reset(p);
	writel(readl(p->base + PHY_UNK1C) | 2, p->base + PHY_UNK1C);	/* 기기 쪽으로 쓴다 */
	return 0;
}

/* dwc2 가 연결을 끊고 인터럽트를 막은 뒤에 부른다 */
static int s5l_usbphy_power_off(struct phy *phy)
{
	struct s5l_usbphy *p = phy_get_drvdata(phy);

	s5l_usbphy_reset(p);
	writel(readl(p->base + PHY_PWR) | 9, p->base + PHY_PWR);
	writel(1, p->base + PHY_RST);
	writel(PWR_OFF, p->base + PHY_PWR);
	s5l_usbphy_reset(p);
	return 0;
}

static const struct phy_ops s5l_usbphy_ops = {
	.init		= s5l_usbphy_init,
	.power_on	= s5l_usbphy_power_on,
	.power_off	= s5l_usbphy_power_off,
	.owner		= THIS_MODULE,
};

static int s5l_usbphy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct phy_provider *provider;
	struct s5l_usbphy *p;
	struct phy *phy;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;

	p->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->base))
		return PTR_ERR(p->base);
	p->gate = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(p->gate))
		return PTR_ERR(p->gate);

	s5l_usbphy_show(p, "iBSS");

	phy = devm_phy_create(dev, NULL, &s5l_usbphy_ops);
	if (IS_ERR(phy))
		return PTR_ERR(phy);
	phy_set_bus_width(phy, 16);
	phy_set_drvdata(phy, p);
	platform_set_drvdata(pdev, phy);

	s5l_usbphy_init(phy);
	s5l_usbphy_power_on(phy);	/* 꺼진 채 넘어왔으면 컨트롤러를 읽기 전에 켠다 */
	s5l_usbphy_show_otg(dev);

	provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static void s5l_usbphy_shutdown(struct platform_device *pdev)
{
	s5l_usbphy_power_on(platform_get_drvdata(pdev));
}

/* 깨어날 때는 dwc2 보다 먼저 불린다(먼저 붙은 장치라서). 클럭을 켜 두어야 dwc2 가 레지스터를 읽어도 멈추지 않는다 */
static int s5l_usbphy_resume(struct device *dev)
{
	struct phy *phy = dev_get_drvdata(dev);
	struct s5l_usbphy *p = phy_get_drvdata(phy);

	p->lost = true;
	return s5l_usbphy_init(phy);
}
static DEFINE_SIMPLE_DEV_PM_OPS(s5l_usbphy_pm, NULL, s5l_usbphy_resume);

static const struct of_device_id s5l_usbphy_of_match[] = {
	{ .compatible = "apple,s5l8920-usb-phy" },
	{ }
};
MODULE_DEVICE_TABLE(of, s5l_usbphy_of_match);

static struct platform_driver s5l_usbphy_driver = {
	.probe		= s5l_usbphy_probe,
	.shutdown	= s5l_usbphy_shutdown,
	.driver		= {
		.name		= "s5l8920-usb-phy",
		.of_match_table	= s5l_usbphy_of_match,
		.pm		= pm_sleep_ptr(&s5l_usbphy_pm),
	},
};
module_platform_driver(s5l_usbphy_driver);

MODULE_DESCRIPTION("Apple S5L8920 USB 2.0 PHY");
MODULE_LICENSE("GPL");
