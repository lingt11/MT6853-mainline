/* SPDX-License-Identifier: GPL-2.0-only */
/* CAM_MUX index 3 is a routing test, not proof of CAMSV instance ID. */
static bool cam_mux;
module_param(cam_mux, bool, 0400);

static int downstream_bars(struct device *dev, struct i2c_adapter *ad,
			   void __iomem *r, u32 expected)
{
	void __iomem *c = r + 0x400;
	u32 src = readl(c), enabled = readl(c + 0x10);
	u32 mode = readl(c + 0x130), old = readl(c + 0x134);
	u32 size, err, irq;
	int ret = -EIO;

	if ((enabled && (enabled != 0xffff || src != 0x03020100)) || (readl(c + 0x2c) & 3) ||
	    readl(c + 0x138) || readl(c + 0x13c) ||
	    (readl(c + 0xa0) & GENMASK(7, 6)))
		return -EBUSY;
	/* Reset leaves all selectors enabled. Preserve every other route. */
	writel(enabled & ~BIT(3), c + 0x10);
	if (readl(c + 0x10) != (enabled & ~BIT(3))) {
		writel(enabled, c + 0x10);
		return -EIO;
	}
	change_field(c, GENMASK(27, 24), 0);
	change_field(c + 0x130, 3, 0);
	writel(expected, c + 0x134);
	writel(enabled | BIT(3), c + 0x10);
	if (readl(c + 0x10) != (enabled | BIT(3)) || readl(c + 0x134) != expected ||
	    readl(c + 0x138))
		goto restore;
	ret = stream_bars(dev, ad, r);
	size = readl(c + 0x138);
	err = readl(c + 0x13c);
	irq = readl(c + 0xa0) & GENMASK(7, 6);
	dev_info(dev, "CAM2 CAM_MUX3 size=%08x err=%08x irq=%08x\n",
		 size, err, irq);
	if (!ret && (size != expected || err || irq))
		ret = -EBADMSG;
restore:
	writel(enabled & ~BIT(3), c + 0x10);
	writel(old, c + 0x134);
	change_field(c + 0x130, 3, mode);
	change_field(c, GENMASK(27, 24), src);
	writel(enabled, c + 0x10);
	if (readl(c + 0x10) != enabled || readl(c + 0x134) != old ||
	    ((readl(c + 0x130) ^ mode) & 3) ||
	    ((readl(c) ^ src) & GENMASK(27, 24)))
		return -EIO;
	return ret;
}

static int measure_bars(struct device *dev, struct i2c_adapter *ad, void __iomem *r)
{
	void __iomem *m = r + 0xd00;
	const u32 expected = (CANNON_OV8856_HEIGHT << 16) | CANNON_OV8856_WIDTH;
	u32 top = readl(r + 0x10), ctl = readl(m), src = readl(m + 4);
	u32 pol = readl(m + 8), old = readl(m + 0x20);
	u32 size, err, status;
	int ret = -EIO;

	if ((ctl & 7) || (src & BIT(28)) || readl(m + 0x18) ||
	    readl(m + 0x30) || readl(m + 0x34))
		return -EBUSY;
	/* Port 4 CSI record (4, 0, 8), single pixel, no polarity reversal. */
	change_field(r + 0x10, 15, 0);
	change_field(m + 4, 0x30f, 8);
	change_field(m + 8, 0x30000, 0);
	writel(ctl | 6, m);
	writel(ctl, m);
	writel(expected, m + 0x20);
	writel(ctl | 1, m);
	if (!(readl(m) & 1) || (readl(m + 4) & 0x30f) != 8 ||
	    readl(m + 0x20) != expected || readl(m + 0x30))
		goto restore;
	ret = cam_mux ? downstream_bars(dev, ad, r, expected) :
			stream_bars(dev, ad, r);
	size = readl(m + 0x30);
	err = readl(m + 0x34);
	status = readl(m + 0x18);
	dev_info(dev, "CAM2 MUX0 size=%08x expected=%08x err=%08x status=%08x\n",
		 size, expected, err, status);
	if (!ret && (size != expected || err || (status & BIT(0))))
		ret = -EBADMSG;
restore:
	writel(ctl, m);
	writel(old, m + 0x20);
	change_field(m + 8, 0x30000, pol);
	change_field(m + 4, 0x30f, src);
	change_field(r + 0x10, 15, top);
	if (readl(m) != ctl || readl(m + 0x20) != old ||
	    ((readl(m + 8) ^ pol) & 0x30000) ||
	    ((readl(m + 4) ^ src) & 0x30f) ||
	    ((readl(r + 0x10) ^ top) & 15))
		return -EIO;
	return ret;
}
