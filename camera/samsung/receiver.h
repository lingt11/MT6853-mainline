/* SPDX-License-Identifier: GPL-2.0-only */
#include "../rx/dphy-timing.h"

static bool receiver;
module_param(receiver, bool, 0400);

struct link_ctx {
	struct i2c_adapter *ad;
	void __iomem *ana, *mipi, *top;
	u16 addr;
	u32 port;
};

static void change_field(void __iomem *addr, u32 mask, u32 val)
{
	writel((readl(addr) & ~mask) | (val & mask), addr);
}

#include "route.h"

static void phy_off(void __iomem *a)
{
	int i;

	for (i = 16; i <= 21; i++)
		change_field(a + 0x20, BIT(i), 0);
	change_field(a, BIT(1), 0);
	change_field(a, BIT(0), 0);
	usleep_range(200, 250);
}

/* Ports 1 and 2 use both analogue halves and four data lanes. */
static int link_run(struct device *dev, void __iomem *d, void __iomem *r, void *arg)
{
	struct link_ctx *ctx = arg;
	void __iomem *a = ctx->ana;
	struct {
		void __iomem *addr;
		u32 mask, val, saved;
	} seq[] = {
		{ ctx->mipi + 0x18, BIT(4), BIT(4) },
		{ r + 0xae0, BIT(17), BIT(17) },
		{ r + 0xac0, BIT(31) | 0x58, 0x58 },
		{ r + 0xa10, BIT(8), BIT(8) },
		{ r + 0xa04, 1, 0 },
		{ r + 0xa00, 15, 15 },
		{ r + 0xa08, 0x7ff, 0 },
		{ r + 0x210, 1, 1 },
		{ r + 0x200, 1, 1 },
		{ ctx->top + 0x60 + ctx->port * 4, 3, 1 },
		{ a, 0x107700, 0x4700 },
		{ a + 0x14, 0xff7f, 0x45 },
		{ a + 0x1000, 0x107700, 0x700 },
		{ a + 0x1014, 0xff7f, 0x45 },
	};
	int i, ret = -EIO;
	u32 before, after, map, irq;

	if ((readl(d + 4) & BIT(31)) || (readl(d) & 0xf03) ||
	    (readl(r + 0xa00) & 15) || (readl(r + 0x200) & 1) ||
	    readl(r + 0xac8))
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(seq); i++) {
		seq[i].saved = readl(seq[i].addr);
		if (seq[i].saved == U32_MAX)
			goto undo;
		change_field(seq[i].addr, seq[i].mask, seq[i].val);
	}
	for (int half = 0; half < 2; half++) {
		void __iomem *bank = a + half * SZ_4K;

		phy_off(bank);
		change_field(bank, 1, 1);
		usleep_range(30, 50);
		change_field(bank, 2, 2);
		udelay(1);
		for (int bit = 16; bit <= 21; bit++)
			change_field(bank + 0x20, BIT(bit), BIT(bit));
	}
	udelay(1);
	map = readl(d + 4);

	change_field(d + 4, 0x777707, 0x403102);
	for (int bit = 8; bit <= 11; bit++)
		change_field(d, BIT(bit), BIT(bit));
	change_field(d, 1, 1);
	change_field(d, 2, 0);
	change_field(d + 4, BIT(31), BIT(31));
	before = readl(r + 0xadc);
	dev_info(dev, "Samsung link phy=%08x lanes=%08x map=%08x packets=%08x irq=%08x\n",
		 readl(a), readl(d), readl(d + 4), before, readl(r + 0xac8));
	if ((readl(a) & 3) == 3 && (readl(d) & 0xf03) == 0xf01 &&
	    (readl(d + 4) & 0x777707) == 0x403102 && before != U32_MAX) {
		ret = (route || video) ? samsung_route(dev, ctx) : samsung_stream(dev, ctx->ad, ctx->addr);
		after = readl(r + 0xadc);
		irq = readl(r + 0xac8);
		dev_info(dev, "Samsung stopped packets=%08x irq=%08x\n", after, irq);
		if (!ret && (irq & ~0x324U))
			ret = -EIO;
		if (!ret && (before == after || after == U32_MAX))
			ret = -ENODATA;
	}
	change_field(d + 4, BIT(31), 0);
	change_field(d, 0xf03, 0);
	change_field(d + 4, 0x777707, map);
	phy_off(a + SZ_4K);
	phy_off(a);
	if ((readl(a) & 3) || (readl(a + 0x20) & GENMASK(21, 16)) ||
	    (readl(d) & 0xf03) || ((readl(d + 4) ^ map) & 0x80777707))
		ret = -EIO;
undo:
	while (i--) {
		change_field(seq[i].addr, seq[i].mask, seq[i].saved);
		if ((readl(seq[i].addr) ^ seq[i].saved) & seq[i].mask)
			ret = -EIO;
	}
	return ret;
}

static int test_link(struct device *dev, struct i2c_adapter *ad, u16 addr)
{
	/* Vendor defaults without per-device atag,devinfo trims. */
	static const struct {
		u8 off;
		u32 mask, val;
	} init[] = {
		{ 4, 0x70f77, 0x20844 },
		{ 8, 0x77031f1f, 0x44001010 },
		{ 0x14, 0xff7f, 0x77 },
		{ 0x24, 0xffff0000, 0x30030000 },
		{ 0xf0, 0x30000, 0x20000 },
		{ 0xc, 0x1f1f, 0x1010 },
		{ 0x10, 0x1f1f, 0x1010 },
		{ 0, 0x600000, 0 },
		{ 0x18, 0x3f3f3f3f, 0x090909 },
		{ 0x1c, 0x3f3f3f3f, 0x090909 },
	};
	unsigned int port = addr == 0x10 ? 1 : 2;
	unsigned int ana = 0x11c80000 + port * SZ_16K;
	struct link_ctx ctx = { .ad = ad, .addr = addr, .port = port };
	struct device *pm;
	void __iomem *cam, *top, *rx, *a;
	u32 saved[2 * ARRAY_SIZE(init)];
	int i, ret = -EBUSY;

	pm = bus_find_device_by_name(&platform_bus_type, NULL, "cam-pm-test");
	if (!pm)
		return -ENODEV;
	if (!device_trylock(pm))
		goto put;
	if (!pm->driver || strcmp(pm->driver->name, "cannon-cam-cycle") ||
	    !pm->pm_domain || !of_machine_is_compatible("xiaomi,cannon"))
		goto out;
	top = devm_ioremap(dev, 0x10000000, SZ_4K);
	cam = devm_ioremap(dev, 0x1a000000, SZ_4K);
	ctx.top = devm_ioremap(dev, 0x1a004000, SZ_4K);
	if (!ctx.top)
		goto out;
	rx = devm_ioremap(dev, 0x1a004000 + 2 * port * SZ_4K, SZ_4K);
	if (!devm_request_mem_region(dev, ana, SZ_8K, "samsung-ana") ||
	    !devm_request_mem_region(dev, ana + 3 * SZ_4K, SZ_4K, "samsung-mipi"))
		goto out;
	ctx.ana = a = devm_ioremap(dev, ana, SZ_8K);
	ctx.mipi = devm_ioremap(dev, ana + 3 * SZ_4K, SZ_4K);
	if (!top || !cam || !rx || !a || !ctx.mipi ||
	    (readl(top + 0xb0) & (BIT(23) | BIT(31))) ||
	    (readl(top + 0xc0) & BIT(7)) || !(readl(cam) & BIT(8)))
		goto out;
	if ((readl(cam) & GENMASK(12, 10)) != GENMASK(12, 10))
		goto out;
	writel(BIT(8), cam + 8);
	if (readl(cam) & BIT(8))
		goto gate;
	dev_info(dev, "Samsung idle ANA=%08x bias=%08x CSI=%08x\n",
		 readl(a), readl(a + 0x20), readl(rx + 0xa00));
	if ((readl(a) & 3) || (readl(a + 0x20) & GENMASK(21, 16)))
		goto gate;
	if ((readl(a + SZ_4K) & 3) || (readl(a + SZ_4K + 0x20) & GENMASK(21, 16)))
		goto gate;
	for (i = 0; i < ARRAY_SIZE(saved); i++) {
		int k = i % ARRAY_SIZE(init);
		void __iomem *bank = a + (i / ARRAY_SIZE(init)) * SZ_4K;

		saved[i] = readl(bank + init[k].off);
		if (saved[i] == U32_MAX)
			goto restore;
		change_field(bank + init[k].off, init[k].mask, init[k].val);
	}
	ret = check_port_timing(port, hd_frames && port == 2, dev, rx, false, link_run, &ctx);
restore:
	while (i--) {
		int k = i % ARRAY_SIZE(init);
		void __iomem *bank = a + (i / ARRAY_SIZE(init)) * SZ_4K;

		change_field(bank + init[k].off, init[k].mask, saved[i]);
		if ((readl(bank + init[k].off) ^ saved[i]) & init[k].mask)
			ret = -EIO;
	}
	dev_info(dev, "Samsung restored ANA=%08x bias=%08x ret=%d\n",
		 readl(a), readl(a + 0x20), ret);
gate:
	writel(BIT(8), cam + 4);
	if (!(readl(cam) & BIT(8)))
		ret = -EIO;
out:
	device_unlock(pm);
put:
	put_device(pm);
	return ret;
}
