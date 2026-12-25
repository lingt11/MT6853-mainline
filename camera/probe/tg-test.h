/* SPDX-License-Identifier: GPL-2.0-only */
/* IMGO stays off unless the separate single-shot parameter is set. */
#include <linux/iopoll.h>
#include "single.h"
#ifdef CANNON_WIDE_VIDEO
static const bool tg_test = true;
#else
static bool tg_test;
module_param(tg_test, bool, 0400);
#endif

static int ov_tg_bars(struct device *dev, struct i2c_adapter *ad, void __iomem *r)
{
	const u32 clocks = BIT(6) | BIT(7) | GENMASK(12, 10);
	void __iomem *cam, *sv;
	u32 en, sen, x, y, state, stamp, last, irq, clk, count, idle;
	int ret = -EBUSY;

	cam = devm_ioremap(dev, 0x1a000000, SZ_4K);
	if (!cam)
		return -ENOMEM;
	if ((readl(cam) & clocks) != clocks ||
	    !devm_request_mem_region(dev, 0x1a092000, SZ_4K, "cam2-tg"))
		return -EBUSY;
	sv = devm_ioremap(dev, 0x1a092000, SZ_4K);
	if (!sv)
		return -ENOMEM;

	writel(clocks, cam + 8);
	if (readl(cam) & clocks)
		goto gate;
	en = readl(sv + 0x10);
	sen = readl(sv + 0x130);
	x = readl(sv + 0x138);
	y = readl(sv + 0x13c);
	state = readl(sv + 0x16c);
	dev_info(dev, "CAM2 TG idle en=%08x sen=%08x vf=%08x state=%08x int=%08x\n",
		 en, sen, readl(sv + 0x134), state, readl(sv + 0x18));
	dev_info(dev, "CAM2 TG reset=%08x base_zero=%u\n", readl(sv + 0x20), !readl(sv + 0x420));
	if (en != 0x50000000 || (en & 0x1f) || (sen & 1) || readl(sv + 0x134) ||
	    readl(sv + 0x420) || readl(sv + 0x18) || readl(sv + 0x20) != BIT(1))
		goto gate;
	clk = readl(sv + 0x30);
	if (clk == U32_MAX)
		goto gate;
	stamp = readl(sv + 0x1a0);
	writel((is_macro(dev) ? 1600 : CANNON_OV8856_WIDTH) << 16, sv + 0x138);
	writel((is_macro(dev) ? 1200 : CANNON_OV8856_HEIGHT) << 16, sv + 0x13c);
	writel((en & ~GENMASK(29, 28)) | 1, sv + 0x10);
	writel(clk | 0x8005, sv + 0x30);
	writel(1, sv + 0x10);
	writel(0x40000001, sv + 0x10);
	writel(sen | BIT(16) | 1, sv + 0x130);
	dev_info(dev, "CAM2 TG armed en=%08x sen=%08x\n", readl(sv + 0x10), readl(sv + 0x130));
	if (!(readl(sv + 0x130) & 1) || readl(sv + 0x10) != 0x40000001 ||
	    (readl(sv + 0x134) & 1) || readl(sv + 0x420))
		goto restore;
	if (ov_video || single) {
		ret = capture_one(dev, ad, sv, r);
		goto restore;
	}
	writel(1, sv + 0x134);
	if (readl(sv + 0x134) != 1 || (readl(sv + 0x10) & BIT(4)))
		goto restore;
	ret = stream_bars(dev, ad, r, sv);
	last = readl(sv + 0x1a0);
	count = ((readl(sv + 0x16c) >> 16) - (state >> 16)) & 255;
	dev_info(dev, "CAM2 TG frames=%u clk=%08x->%08x\n", count, clk, readl(sv + 0x30));
	irq = readl(sv + 0x1c);
	dev_info(dev, "CAM2 TG end state=%08x stamp=%08x->%08x irq=%08x en=%08x vf=%08x\n",
		 readl(sv + 0x16c), stamp, last, irq, readl(sv + 0x10), readl(sv + 0x134));
	if (readl(sv + 0x420) || (readl(sv + 0x10) & BIT(4)) || readl(sv + 0x134) != 1)
		ret = -EIO;
	else if (!ret && !count)
		ret = -ENODATA;
restore:
	writel(0, sv + 0x134);
	if (readl(sv + 0x134) || readl_poll_timeout(sv + 0x16c, idle,
			(idle & GENMASK(13, 8)) == BIT(8), 50, 100000))
		ret = -ETIMEDOUT;
	writel(sen, sv + 0x130);
	writel(en, sv + 0x10);
	writel(clk, sv + 0x30);
	writel(y, sv + 0x13c);
	writel(x, sv + 0x138);
	if (readl(sv + 0x30) != clk || readl(sv + 0x130) != sen || readl(sv + 0x10) != en ||
	    readl(sv + 0x138) != x || readl(sv + 0x13c) != y)
		ret = -EIO;
gate:
	writel(clocks, cam + 4);
	if ((readl(cam) & clocks) != clocks)
		ret = -EIO;
	return ret;
}
