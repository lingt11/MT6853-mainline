// SPDX-License-Identifier: GPL-2.0-only
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>

static int __init rx_init(void)
{
	void __iomem *spm, *infra;
	u32 p, q, con, a, b, c, d;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	spm = ioremap(0x10006000, SZ_4K);
	if (!spm)
		return -ENOMEM;
	infra = ioremap(0x10001000, SZ_4K);
	if (!infra) {
		iounmap(spm);
		return -ENOMEM;
	}

	p = readl(spm + 0x16c);
	q = readl(spm + 0x170);
	con = readl(spm + 0x35c);
	a = readl(infra + 0x724) & BIT(0);
	b = readl(infra + 0x2ec) & GENMASK(3, 0);
	c = readl(infra + 0x258) & BIT(22);
	d = readl(infra + 0xb90) & BIT(19);
	pr_info("cannon-rx: disp=%d/%d cam=%d/%d con=%08x protect=%x/%x/%x/%x\n",
		!!(p & BIT(20)), !!(q & BIT(20)), !!(p & BIT(23)),
		!!(q & BIT(23)), con, a, b, c, d);
	pr_info("cannon-rx: request=%x/%x/%x/%x\n",
		readl(infra + 0x710) & 1U, readl(infra + 0x2d0) & 15U,
		readl(infra + 0x250) & (1U << 22),
		readl(infra + 0xb80) & (1U << 19));
	iounmap(infra);
	iounmap(spm);
	return 0;
}

static void __exit rx_exit(void) {}
module_init(rx_init);
module_exit(rx_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only MT6853 CAM power and isolation state");
