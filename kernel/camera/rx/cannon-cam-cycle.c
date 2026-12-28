// SPDX-License-Identifier: GPL-2.0-only
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include "../../cannon-clocks.h"

static int cycle_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *spm, *cam;
	u32 a, b, con, gates;
	int ret;
	const u32 bridges = BIT(0) | BIT(2) | BIT(18) | BIT(19);
	const u32 mask = BIT(12) | BIT(8) | GENMASK(4, 0);

	if (!dev->pm_domain || !of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;

	/* The scoped CAM driver outlives the receiver and its final MMIO. */
	for (unsigned int id = CLK_TOP_SENINF_SEL; id <= CLK_TOP_SENINF2_SEL; id++) {
		ret = cannon_devm_top_clk(dev, id, 0);
		if (ret)
			return ret;
	}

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
	return 0;
}

static const struct of_device_id cycle_match[] = {
	{ .compatible = "xiaomi,cannon-cam-pm-test" },
	{}
};

static struct platform_driver cycle_driver = {
	.probe = cycle_probe,
	.driver = {
		.name = "cannon-cam-cycle",
		.suppress_bind_attrs = true,
		.of_match_table = cycle_match,
	},
};
#define SESSION_DRIVER cycle_driver
#define SESSION_FN cannon_session_power
#include "scoped.h"
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon CAM domain and bridge readback during platform probe");
