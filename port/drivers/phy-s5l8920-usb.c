// SPDX-License-Identifier: GPL-2.0
/*
 * Apple S5L8920 (iPhone 3GS) USB 2.0 device PHY.
 *
 * iBSS 가 우리를 USB 로 받았으니 부팅 때 PHY 와 클럭은 이미 켜져 있다. 그래서 iBSS 가 둔 값을 그대로 쓰고
 * 클럭 게이트만 켜져 있는지 본다(2026-12-13 기기에서 이대로 맥과 고속으로 붙었다).
 * 끄는 동작은 일부러 비워 두었다. 잘못 끄면 DFU 부터 다시 해야 한다.
 * 블록 자리(0x86000000)와 클럭 게이트 번호는 openiBoot 소스에서 알아냈다.
 */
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

struct s5l_usbphy {
	struct device *dev;
	void __iomem *base;
	void __iomem *gate;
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

static const struct phy_ops s5l_usbphy_ops = {
	.init	= s5l_usbphy_init,
	.owner	= THIS_MODULE,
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

	s5l_usbphy_show_otg(dev);

	phy = devm_phy_create(dev, NULL, &s5l_usbphy_ops);
	if (IS_ERR(phy))
		return PTR_ERR(phy);
	phy_set_bus_width(phy, 16);
	phy_set_drvdata(phy, p);

	provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static const struct of_device_id s5l_usbphy_of_match[] = {
	{ .compatible = "apple,s5l8920-usb-phy" },
	{ }
};
MODULE_DEVICE_TABLE(of, s5l_usbphy_of_match);

static struct platform_driver s5l_usbphy_driver = {
	.probe	= s5l_usbphy_probe,
	.driver	= {
		.name		= "s5l8920-usb-phy",
		.of_match_table	= s5l_usbphy_of_match,
	},
};
module_platform_driver(s5l_usbphy_driver);

MODULE_DESCRIPTION("Apple S5L8920 USB 2.0 PHY");
MODULE_LICENSE("GPL");
