// SPDX-License-Identifier: GPL-2.0-only
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "dphy-timing.h"

static bool route;
module_param(route, bool, 0400);
static bool timing;
module_param(timing, bool, 0400);
static bool check_rx;
module_param(check_rx, bool, 0400);

/* Test tree only. Do not change the bootloader's top muxes. */
static int check_seninf(struct device *dev, void __iomem *cam)
{
	void __iomem *top, *rx;
	u32 irq;
	int ret = 0;

	top = devm_ioremap(dev, 0x10000000, SZ_4K);
	rx = devm_ioremap(dev, 0x1a004000, SZ_4K);
	if (!top || !rx)
		return -ENOMEM;
	if ((readl(top + 0xb0) & (BIT(23) | BIT(31))) ||
	    (readl(top + 0xc0) & BIT(7)) || !(readl(cam) & BIT(8)))
		return -EBUSY;

	writel(BIT(8), cam + 8);
	if (readl(cam) & BIT(8)) {
		ret = -EIO;
	} else {
		/* MT6853 seninf_irq.c reads CSI CRC/ECC status here. */
		irq = readl(rx + 0xac8);
		dev_info(dev, "CAM_MUX3 enable=%08x vc=%08x size=%08x err=%08x irq=%08x mode=%08x src=%08x\n",
			 readl(rx + 0x410), readl(rx + 0x42c), readl(rx + 0x538),
			 readl(rx + 0x53c), readl(rx + 0x4a0), readl(rx + 0x530),
			 readl(rx + 0x400));
		dev_info(dev, "SENINF1 gates=%08x CSI status=%08x\n",
			 readl(cam), irq);
		if (irq == U32_MAX)
			ret = -EIO;
		else if (timing)
			ret = check_timing(dev, rx, route, NULL, NULL);
	}
	writel(BIT(8), cam + 4);
	if (!(readl(cam) & BIT(8)))
		return -EIO;
	return ret;
}

static int cycle_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *spm, *cam;
	u32 a, b, con, gates;
	const u32 bridges = BIT(0) | BIT(2) | BIT(18) | BIT(19);
	const u32 mask = BIT(12) | BIT(8) | GENMASK(4, 0);

	if (!dev->pm_domain || !of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;

	/* Platform probe runs with the attached domain powered. */
	spm = devm_ioremap(dev, 0x10006000, SZ_4K);
	if (!spm)
		return -ENOMEM;
	a = readl(spm + 0x16c);
	b = readl(spm + 0x170);
	con = readl(spm + 0x35c);
	dev_info(dev, "CAM power %08x/%08x control=%08x\n", a, b, con);
	if ((a & b & (BIT(20) | BIT(23))) != (BIT(20) | BIT(23)) ||
	    (con & mask) != (BIT(0) | BIT(2) | BIT(3)))
		return -EIO;

	cam = devm_ioremap(dev, 0x1a000000, SZ_4K);
	if (!cam)
		return -ENOMEM;
	gates = readl(cam);
	dev_info(dev, "CAM gates=%08x bridges=%08x\n", gates, gates & bridges);
	if (gates & bridges)
		return -EIO;
	return check_rx ? check_seninf(dev, cam) : 0;
}

static const struct of_device_id cycle_match[] = {
	{ .compatible = "xiaomi,cannon-cam-pm-test" },
	{}
};

static struct platform_driver cycle_driver = {
	.probe = cycle_probe,
	.driver = {
		.name = "cannon-cam-cycle",
		.of_match_table = cycle_match,
	},
};
#define SESSION_DRIVER cycle_driver
#define SESSION_FN cannon_session_power
#include "scoped.h"
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon CAM domain and bridge readback during platform probe");
