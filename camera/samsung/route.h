/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/iopoll.h>
#include "../rx/capture.h"

static int samsung_check(struct i2c_adapter *ad, u16 addr)
{
	return get_id(ad, addr, 0x600) == (scene ? 0 : 2) ? 0 : -EIO;
}

static int samsung_gate(struct i2c_adapter *ad, u16 addr, bool enable)
{
	bool main = addr == 0x10;
	int ret = 0;

	if (enable && !main)
		ret = send_reg(ad, addr, 0x3c1e, 1, true);
	if (!ret)
		ret = send_reg(ad, addr, 0x100, main ? enable : (enable << 8) | 3, main);
	if (enable && !main && send_reg(ad, addr, 0x3c1e, 0, true))
		ret = -EIO;
	return ret;
}

static bool route;
module_param(route, bool, 0400);

static int tg_bars(struct device *dev, struct link_ctx *ctx, u32 expected)
{
	const u32 clocks = BIT(6) | BIT(7) | GENMASK(12, 10);
	void __iomem *cam, *sv;
	u32 en, sen, x, y, state, stamp, last, irq, clk, count, idle;
	int ret = -EBUSY;

	cam = devm_ioremap(dev, 0x1a000000, SZ_4K);
	if (!cam)
		return -ENOMEM;
	if ((readl(cam) & clocks) != clocks ||
	    !devm_request_mem_region(dev, 0x1a092000, SZ_4K, "samsung-tg"))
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
	dev_info(dev, "Samsung TG idle en=%08x sen=%08x vf=%08x state=%08x int=%08x\n",
		 en, sen, readl(sv + 0x134), state, readl(sv + 0x18));
	dev_info(dev, "Samsung TG reset=%08x base_zero=%u\n", readl(sv + 0x20), !readl(sv + 0x420));
	if (en != 0x50000000 || (en & 0x1f) || (sen & 1) || readl(sv + 0x134) ||
	    readl(sv + 0x420) || readl(sv + 0x18) || readl(sv + 0x20) != BIT(1))
		goto gate;
	clk = readl(sv + 0x30);
	if (clk == U32_MAX)
		goto gate;
	stamp = readl(sv + 0x1a0);
	writel((expected & 65535) << 16, sv + 0x138);
	writel(expected & 0xffff0000, sv + 0x13c);
	writel((en & ~GENMASK(29, 28)) | 1, sv + 0x10);
	writel(clk | 0x8005, sv + 0x30);
	writel(1, sv + 0x10);
	writel(0x40000001, sv + 0x10);
	writel(sen | BIT(16) | 3, sv + 0x130);
	dev_info(dev, "Samsung TG armed en=%08x sen=%08x\n", readl(sv + 0x10), readl(sv + 0x130));
	if (!(readl(sv + 0x130) & 1) || readl(sv + 0x10) != 0x40000001 ||
	    (readl(sv + 0x134) & 1) || readl(sv + 0x420))
		goto restore;
	if (single || video) {
		const struct shot_mode mode = {
			.width = expected & 65535, .height = expected >> 16,
			.pitch = hd_frames ? 1600 : ctx->port == 1 ? 5056 : 5312, .stride_flags = 0x08030000,
			.addr = ctx->addr, .dual = true, .scene = scene,
			.deliver = hd_frames ? queue_hd : video ? deliver_frame : NULL,
			.count = hd_frames,
			.meter = scene && hd_frames ? meter_hd : NULL,
			.publish = hd_frames ? publish_hd : NULL,
			.quarantined = &quarantined,
			.name = "cannon-samsung-bars",
			.check = samsung_check, .stream = samsung_gate,
		};

		ret = capture_mode(dev, ctx->ad, sv, ctx->top, &mode);
		goto restore;
	}
	writel(1, sv + 0x134);
	if (readl(sv + 0x134) != 1 || (readl(sv + 0x10) & BIT(4)))
		goto restore;
	ret = samsung_stream(dev, ctx->ad, ctx->addr);
	last = readl(sv + 0x1a0);
	count = ((readl(sv + 0x16c) >> 16) - (state >> 16)) & 255;
	dev_info(dev, "Samsung TG frames=%u clk=%08x->%08x\n", count, clk, readl(sv + 0x30));
	irq = readl(sv + 0x1c);
	dev_info(dev, "Samsung TG end state=%08x stamp=%08x->%08x irq=%08x en=%08x vf=%08x\n",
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

static int downstream_bars(struct device *dev, struct link_ctx *ctx, u32 expected)
{
	void __iomem *c = ctx->top + 0x400;
	unsigned int idx = 5;
	void __iomem *sel = c + 4 * (idx / 4), *chk = c + 0x100 + 16 * idx;
	u32 mask = 15U << (8 * (idx % 4));
	u32 src = readl(sel), enabled = readl(c + 0x10);
	u32 mode = readl(chk), old = readl(chk + 4);
	u32 size, err, irq;
	int ret = -EIO;

	if ((enabled && (enabled != 0xffff || src != 0x07060504)) || (readl(c + 0x20 + idx * 4) & 3) ||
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
	change_field(chk, 3, 1);
	writel(expected, chk + 4);
	writel(enabled | BIT(idx), c + 0x10);
	if (readl(c + 0x10) != (enabled | BIT(idx)) || readl(chk + 4) != expected ||
	    readl(chk + 8))
		goto restore;
	ret = tg_bars(dev, ctx, expected);
	size = readl(chk + 8);
	err = readl(chk + 12);
	irq = readl(c + 0xa0) & (3U << (idx * 2));
	dev_info(dev, "Samsung CAM_MUX%u size=%08x err=%08x irq=%08x\n",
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

static int samsung_route(struct device *dev, struct link_ctx *ctx)
{
	void __iomem *r = ctx->top;
	void __iomem *m = r + 0xd00;
	const u32 expected = hd_frames ? (720U << 16) | 1280 :
		ctx->port == 1 ? (3000U << 16) | 4000 : (3120U << 16) | 4208;
	u32 top = readl(r + 0x10), ctl = readl(m), src = readl(m + 4);
	u32 pol = readl(m + 8), old = readl(m + 0x20);
	u32 size, err, status;
	int ret = -EIO;

	if ((ctl & 7) || (src & BIT(28)) || readl(m + 0x18) ||
	    readl(m + 0x30) || readl(m + 0x34))
		return -EBUSY;
	/* CSI records (1,2,8) and (2,4,8), two pixels per cycle. */
	change_field(r + 0x10, 15, 2 * ctx->port);
	change_field(m + 4, 0x30f, 0x108);
	change_field(m + 8, 0x30000, 0);
	writel(ctl | 6, m);
	writel(ctl, m);
	writel(expected, m + 0x20);
	writel(ctl | 1, m);
	if (!(readl(m) & 1) || (readl(m + 4) & 0x30f) != 0x108 ||
	    readl(m + 0x20) != expected || readl(m + 0x30))
		goto restore;
	ret = downstream_bars(dev, ctx, expected);
	size = readl(m + 0x30);
	err = readl(m + 0x34);
	status = readl(m + 0x18);
	dev_info(dev, "Samsung MUX0 size=%08x expected=%08x err=%08x status=%08x\n",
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
