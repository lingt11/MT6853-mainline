/* SPDX-License-Identifier: GPL-2.0-only */
#include "tg-test.h"
/* CAM_MUX index 3 is a routing test, not proof of CAMSV instance ID. */
#ifdef CANNON_WIDE_VIDEO
static const bool cam_mux = true;
#else
static bool cam_mux;
module_param(cam_mux, bool, 0400);
#endif

static int ov_downstream_bars(struct device *dev, struct i2c_adapter *ad,
			   void __iomem *r, u32 expected)
{
	void __iomem *c = r + 0x400;
	unsigned int idx = tg_test ? 5 : 3;
	void __iomem *sel = c + 4 * (idx / 4), *chk = c + 0x100 + 16 * idx;
	u32 mask = 15U << (8 * (idx % 4));
	u32 src = readl(sel), enabled = readl(c + 0x10);
	u32 mode = readl(chk), old = readl(chk + 4);
	u32 size, err, irq;
	int ret = -EIO;

	if ((enabled && (enabled != 0xffff || src != (tg_test ? 0x07060504 : 0x03020100))) || (readl(c + 0x20 + idx * 4) & 3) ||
	    readl(chk + 8) || readl(chk + 12) ||
	    (readl(c + 0xa0) & (3U << (idx * 2))))
		return -EBUSY;
	/* Reset leaves all selectors enabled. Preserve every other route. */
	writel(enabled & ~BIT(idx), c + 0x10);
	if (readl(c + 0x10) != (enabled & ~BIT(idx))) {
		writel(enabled, c + 0x10);
		return -EIO;
	}
	change_field(sel, mask, 0);
	change_field(chk, 3, 0);
	writel(expected, chk + 4);
	writel(enabled | BIT(idx), c + 0x10);
	if (readl(c + 0x10) != (enabled | BIT(idx)) || readl(chk + 4) != expected ||
	    readl(chk + 8))
		goto restore;
	ret = tg_test ? ov_tg_bars(dev, ad, r) : stream_bars(dev, ad, r, NULL);
	size = readl(chk + 8);
	err = readl(chk + 12);
	irq = readl(c + 0xa0) & (3U << (idx * 2));
	dev_info(dev, "CAM2 CAM_MUX%u size=%08x err=%08x irq=%08x\n",
		 idx, size, err, irq);
	if (!ret && (size != expected || err || irq))
		ret = -EBADMSG;
restore:
	writel(enabled & ~BIT(idx), c + 0x10);
	writel(old, chk + 4);
	change_field(chk, 3, mode);
	change_field(sel, mask, src);
	writel(enabled, c + 0x10);
	if (readl(c + 0x10) != enabled || readl(chk + 4) != old ||
	    ((readl(chk) ^ mode) & 3) ||
	    ((readl(sel) ^ src) & mask))
		return -EIO;
	return ret;
}

static int measure_bars(struct device *dev, struct i2c_adapter *ad, void __iomem *r)
{
	void __iomem *m = r + 0xd00;
	const u32 expected = is_macro(dev) ? (1200U << 16) | 1600U :
		(CANNON_OV8856_HEIGHT << 16) | CANNON_OV8856_WIDTH;
	u32 top = readl(r + 0x10), ctl = readl(m), src = readl(m + 4);
	u32 pol = readl(m + 8), old = readl(m + 0x20);
	u32 size, err, status;
	int ret = -EIO;

	if ((ctl & 7) || (src & BIT(28)) || readl(m + 0x18) ||
	    readl(m + 0x30) || readl(m + 0x34))
		return -EBUSY;
	/* Port 4 CSI record (4, 0, 8), single pixel, no polarity reversal. */
	change_field(r + 0x10, 15, is_macro(dev) ? 1 : 0);
	change_field(m + 4, 0x30f, 8);
	change_field(m + 8, 0x30000, 0);
	writel(ctl | 6, m);
	writel(ctl, m);
	writel(expected, m + 0x20);
	writel(ctl | 1, m);
	if (!(readl(m) & 1) || (readl(m + 4) & 0x30f) != 8 ||
	    readl(m + 0x20) != expected || readl(m + 0x30))
		goto restore;
	ret = cam_mux ? ov_downstream_bars(dev, ad, r, expected) :
			stream_bars(dev, ad, r, NULL);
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
