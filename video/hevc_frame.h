/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/crc32.h>
#include "hevc_slice.h"

/* Fixed Main IDR only. FIFO, MV and MM21 stay inside one private mapping. */
static bool hevc_frame;
static unsigned int hevc_repeat = 1;
module_param(hevc_repeat, uint, 0400);
module_param(hevc_frame, bool, 0400);

static int hevc_one(void __iomem *vld, void __iomem *h,
		    const struct cannon_hevc_au *au, const struct cannon_slice *slice)
{
	void __iomem *mc, *pp, *mv, *top = vld + 0x800;
	u32 y = mv_dma + SZ_1M, uv = y + 81920, vec = (mv_dma + SZ_256K) >> 4;
	u32 status, luma, chroma;
	unsigned int i;
	int ret = -ENOMEM;
	u8 *linear = vzalloc(320 * 360);

	if (!linear)
		return -ENOMEM;
	mc = ioremap(0x16021000, SZ_4K);
	pp = ioremap(0x16024000, SZ_4K);
	mv = ioremap(0x16023000, SZ_4K);
	if (!mc || !pp || !mv)
		goto out;
	ret = -EBADMSG;
	/* 3-byte prefix, 2-byte NAL header, byte-aligned slice header. */
	for (i = 88; i < 93; i++) {
		if (readl(h) >> 24 != au->data[i])
			goto out;
		readl(h + 0x20);
	}
	writel(readl(h + 0x88) | BIT(8), h + 0x88);
	writel(readl(h + 0x88) & ~BIT(8), h + 0x88);
	readl(h + 4);
	readl(h + 4);
	if (readl(h + 0x98) || readl(h + 0x98) != 2)
		goto out;
	readl(h + 4);
	readl(h + 4);
	if (readl(h + 0x9c) + 26 != slice->qp)
		goto out;
	readl(h + 4);
	if (slice->wpp) {
		if (readl(h + 0x98) != 3)
			goto out;
		i = readl(h + 0x98) + 1;
		if (!i || i > 16)
			goto out;
		readl(h + 4 * i);
		readl(h + 4 * i);
		readl(h + 4 * i);
	}
	readl(h + 4 * (8 - ((readl(h + 0x84) >> 8) & 7)));
	if (readl(h) != get_unaligned_be32(au->data + slice->start))
		goto out;
	writel(0, mc + 0xa60);
	writel(readl(mc + 0xb5c) & ~BIT(4), mc + 0xb5c);
	writel(readl(pp + 0xb80) & ~BIT(2), pp + 0xb80);
	for (i = 0; i < 64; i += 4) {
		writel(y, mc + 0x4dc + i);
		writel(y, mc + 0x45c + i);
		writel(uv, mc + 0xbe0 + i);
		writel(uv, mc + 0xc60 + i);
		writel(vec, mv + i);
		writel(vec, mv + 0x40 + i);
	}
	writel(0xfffef7fb, h + 0xe0);
	/* HAL counts the IDR from its start code plus five bytes. */
	writel(au->size - 88 + 5, h + 0xd0);
	writel(readl(h + 0x2ac) | BIT(31), h + 0x2ac);
	writel(0x4011d01, h + 0xd4);
	writel(0xf011, pp + 0x40);
	writel(0, mv + 0x210);
	writel(0, mv + 0x320);
	writel(vec, mv + 0x20c);
	writel(readl(mc + 0xb5c) | 1, mc + 0xb5c);
	writel(readl(mc + 0xaf8) | BIT(8), mc + 0xaf8);
	writel(320, mc + 0x208);
	writel(240, mc + 0x20c);
	writel(20, mc + 0x980);
	writel(1, mc + 0x220);
	writel(y >> 9, mc + 0x224);
	writel(uv >> 8, mc + 0x228);
	writel(20, mc + 0x22c);
	writel(3, mc + 0x238);
	writel(1, mc + 0x250);
	writel(19, mc + 0x260);
	writel(15, mc + 0x264);
	writel(0, pp + 0x630);
	writel(0xa0500000, h + 0xbc);
	writel((slice->qp << 8) | 0x60, h + 0xc0);
	writel(0x280000ff, h + 0xc4);
	writel(0, h + 0xc8);
	writel(0, h + 0xcc);
	writel(0xffff1415, h + 0xf4);
	writel(0x30004, top + 0x68);
	writel(0xf00140, top + 0x70);
	writel(0x40005, top + 0x94);
	writel(0, top + 0x100);
	writel(0x77a1, h + 0xa0);
	writel(0x11108, h + 0xa4);
	writel(0x575263, h + 0xa8);
	writel(slice->wpp ? 0x2000211 : 0x2000011, h + 0xac);
	writel(0x1a51, h + 0xb0);
	writel(0x1000000, h + 0xb4);
	writel(1, h + 0xb8);
	for (i = 0; i < 64; i += 4) {
		writel(i ? 0 : 16, h + 0x140 + i);
		writel(i ? 0 : 8, h + 0x180 + i);
	}
	writel(0, h + 0x1c0);
	writel(0, h + 0x1d0);
	ret = -EIO;
	if (readl(mc + 0x224) != y >> 9 || readl(mc + 0x228) != uv >> 8 ||
	    readl(mv + 0x20c) != vec || (readl(dec_misc + 0xa4) & BIT(16)))
		goto out;
	writel(1, h + 0x90);
	ret = readl_poll_timeout(dec_misc + 0xa4, status, status & BIT(16), 20, 250000);
	pr_info_ratelimited("cannon-vcu: HEVC irq=%x e4=%x progress=%x\n",
		status, readl(h + 0xe4), readl(h + 0x12c));
	if (ret)
		goto out;
	writel(status | 0x11, dec_misc + 0xa4);
	writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
	dma_rmb();
	linearize_plane(linear, mv_cpu + SZ_1M, 240, 32);
	linearize_plane(linear + 76800, mv_cpu + SZ_1M + 81920, 120, 16);
	luma = crc32_le(~0, linear, 76800) ^ ~0;
	chroma = crc32_le(~0, linear + 76800, 38400) ^ ~0;
	pr_info_ratelimited("cannon-vcu: HEVC NV12 Y=%08x UV=%08x\n", luma, chroma);
	ret = luma == au->y_crc && chroma == au->uv_crc ? 0 : -EILSEQ;
out:
	if (mv)
		iounmap(mv);
	if (pp)
		iounmap(pp);
	if (mc)
		iounmap(mc);
	vfree(linear);
	return ret;
}
