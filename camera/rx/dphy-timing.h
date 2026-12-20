/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DPHY_TIMING_H
#define CANNON_DPHY_TIMING_H

/* CAM2 port 4, OV8856 RAW10 preview, 144 Mpixel/s over two lanes.
 * Stock DPHY init uses all four timing slots even for a half-port.
 * At 720 Mbit/s the low-rate bit (below 800 Mbit/s) is set.
 */
static inline int check_route(struct device *dev, void __iomem *base, void __iomem *rx)
{
	/* Only program selectors while the PHY and receiver are idle.
	 * Do not latch DPHY + 4 bit 31 or power the analog front end.
	 */
	struct {
		void __iomem *addr;
		u32 mask, value, old;
	} fields[] = {
		{ rx + 0xa04, BIT(0), 0 },
		{ rx + 0xa00, GENMASK(3, 0), 3 },
		{ rx + 0xa08, GENMASK(10, 0), 0 },
		{ rx + 0x60, GENMASK(1, 0), 1 },
		{ base + 4, 0x00777777, 0x00532041 },
	};
	int i, ret = 0;
	u32 v;
	bool restored = true;

	if ((readl(base + 4) & BIT(31)) || (readl(base) & BIT(0)) ||
	    (readl(rx + 0xa00) & 15) || readl(rx + 0xac8))
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(fields); i++) {
		v = readl(fields[i].addr);
		if (v == U32_MAX) {
			ret = -EIO;
			break;
		}
		fields[i].old = v;
		writel((v & ~fields[i].mask) | fields[i].value, fields[i].addr);
		if ((readl(fields[i].addr) & fields[i].mask) != fields[i].value) {
			ret = -EIO;
			i++;
			break;
		}
	}
	dev_info(dev, "CAM2 map=%08x CSI=%08x top=%08x status=%08x ret=%d\n",
		 readl(base + 4), readl(rx + 0xa00), readl(rx + 0x60),
		 readl(rx + 0xac8), ret);
	while (i--) {
		v = readl(fields[i].addr);
		writel((v & ~fields[i].mask) | (fields[i].old & fields[i].mask),
		       fields[i].addr);
		if ((readl(fields[i].addr) ^ fields[i].old) & fields[i].mask)
			restored = false;
	}
	dev_info(dev, "CAM2 selectors restored=%d\n", restored);
	return restored ? ret : -EIO;
}

static int check_port_timing(unsigned int port, bool low_rate, struct device *dev, void __iomem *rx, bool route,
			int (*run)(struct device *, void __iomem *, void __iomem *, void *),
			void *ctx)
{
	static const u8 reg[] = { 0x10, 0x14, 0x20, 0x24, 0x28, 0x2c };
	static const struct {
		u8 first, end;
		u32 mask, value;
	} steps[] = {
		{ 2, 6, GENMASK(23, 16), 0x1f0000 },
		{ 0, 2, GENMASK(23, 16), 0 },
		{ 2, 6, GENMASK(7, 0), 2 },
		{ 2, 6, GENMASK(15, 8), 0x1600 },
		{ 2, 6, BIT(29), BIT(29) },
	};
	void __iomem *base;
	u32 saved[ARRAY_SIZE(reg)], v;
	int i, j, ret = 0;
	bool restored = true;

	if (!devm_request_mem_region(dev, 0x11c82000 + port * SZ_16K, SZ_4K, "cam2-dphy"))
		return -EBUSY;
	base = devm_ioremap(dev, 0x11c82000 + port * SZ_16K, SZ_4K);
	if (!base)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(reg); i++) {
		saved[i] = readl(base + reg[i]);
		if (saved[i] == U32_MAX)
			return -EIO;
	}
	dev_info(dev, "DPHY initial %08x %08x %08x %08x %08x %08x\n",
		 saved[0], saved[1], saved[2], saved[3], saved[4], saved[5]);
	for (j = 0; j < ARRAY_SIZE(steps); j++) {
		for (i = steps[j].first; i < steps[j].end; i++) {
			v = readl(base + reg[i]);
			u32 val = !low_rate && steps[j].mask == BIT(29) ? 0 : steps[j].value;

			v = (v & ~steps[j].mask) | val;
			writel(v, base + reg[i]);
			if ((readl(base + reg[i]) & steps[j].mask) != val) {
				ret = -EIO;
				goto restore;
			}
		}
	}
	if (run)
		ret = run(dev, base, rx, ctx);
	else if (route)
		ret = check_route(dev, base, rx);
restore:
	dev_info(dev, "DPHY steps=%d data0=%08x\n", j, readl(base + 0x20));
	for (i = ARRAY_SIZE(reg) - 1; i >= 0; i--) {
		u32 mask = i < 2 ? GENMASK(23, 16) : BIT(29) | GENMASK(23, 0);

		v = readl(base + reg[i]);
		if ((v ^ saved[i]) & mask)
			writel((v & ~mask) | (saved[i] & mask), base + reg[i]);
		if ((readl(base + reg[i]) ^ saved[i]) & mask)
			restored = false;
	}
	dev_info(dev, "DPHY restored=%d\n", restored);
	return restored ? ret : -EIO;
}
#define check_timing(...) check_port_timing(0, true, __VA_ARGS__)
#endif
