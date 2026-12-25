/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/crc32.h>
#include "hevc_slice.h"

/* FIFO, three MV banks and three MM21 pictures in one coherent allocation. */
static bool hevc_frame, hevc_stream;
module_param(hevc_stream, bool, 0400);
static unsigned int hevc_repeat = 1;
module_param(hevc_repeat, uint, 0400);
module_param(hevc_frame, bool, 0400);

#define HEVC_BANK (SZ_1M + SZ_512K)
static u32 hevc_pic_offset(u32 slot)
{
	return SZ_1M + slot * HEVC_BANK;
}

static u32 hevc_vec_offset(u32 slot)
{
	return SZ_256K + slot * SZ_256K;
}

static int hevc_one(void __iomem *vld, void __iomem *h,
		    const struct cannon_hevc_au *au, const struct cannon_slice *slice)
{
	void __iomem *mc, *pp, *mv, *top = vld + 0x800;
	u32 w = slice->w, rows = slice->h, pixels = w * rows;
	u32 cols = w / 64, lines = DIV_ROUND_UP(rows, 64);
	u32 plane = cols * lines * 4096;
	u32 poc = slice->poc, slot = poc % 3;
	u32 y = mv_dma + hevc_pic_offset(slot), uv = y + plane;
	u32 vec = (mv_dma + hevc_vec_offset(slot)) >> 4;

	u32 header = (poc ? 0x10000000 : 0xa0000000) |
		     (order_base_2(cols * lines) << 20);
	u8 *bank = mv_cpu + hevc_pic_offset(slot);
	u32 status, luma, chroma;
	unsigned int i;
	int ret = -ENOMEM;
	u8 *linear = hevc_stream ? NULL : vzalloc(pixels * 3 / 2);

	if (!hevc_stream && !linear)
		return -ENOMEM;
	mc = ioremap(0x16021000, SZ_4K);
	pp = ioremap(0x16024000, SZ_4K);
	mv = ioremap(0x16023000, SZ_4K);
	if (!mc || !pp || !mv)
		goto out;
	ret = -EBADMSG;
	for (i = slice->nal; i < slice->start; i++) {
		if (readl(h) >> 24 != au->data[i])
			goto out;
		readl(h + 0x20);
		if (i == slice->nal + (poc ? 5 : 4)) {
			writel(readl(h + 0x88) | BIT(8), h + 0x88);
			writel(readl(h + 0x88) & ~BIT(8), h + 0x88);
		}
	}
	if (readl(h) != get_unaligned_be32(au->data + slice->start))
		goto out;
	writel(0, mc + 0xa60);
	writel(readl(mc + 0xb5c) & ~BIT(4), mc + 0xb5c);
	writel(readl(pp + 0xb80) & ~BIT(2), pp + 0xb80);
	for (i = 0; i < 64; i += 4) {
		u32 age = poc ? 1 + ((i / 4) % slice->refs) : 0;
		u32 ref = (poc - age) % 3;
		u32 prev_y = mv_dma + hevc_pic_offset(ref);
		u32 prev_vec = (mv_dma + hevc_vec_offset(ref)) >> 4;

		writel(prev_y, mc + 0x4dc + i);
		writel(prev_y, mc + 0x45c + i);
		writel(prev_y + plane, mc + 0xbe0 + i);
		writel(prev_y + plane, mc + 0xc60 + i);
		writel(prev_vec, mv + i);
		writel(prev_vec, mv + 0x40 + i);
	}
	writel(0xfffef7fb, h + 0xe0);
	/* HAL counts the IDR from its start code plus five bytes. */
	writel(au->size - slice->nal + 5, h + 0xd0);
	writel(readl(h + 0x2ac) | BIT(31), h + 0x2ac);
	writel(0x4011d01, h + 0xd4);
	writel(0xf011, pp + 0x40);
	writel(0, mv + 0x210);
	writel(!!poc, mv + 0x320);
	if (poc) {
		writel(0, mv + 0x324);
		for (i = 0; i < 32; i++) {
			u32 age = 1 + i % slice->refs;

			writel(((poc + 1 - age) << 8) | age, mv + 0x338 + 4 * i);
		}
	}
	writel(vec, mv + 0x20c);
	writel(readl(mc + 0xb5c) | 1, mc + 0xb5c);
	writel(readl(mc + 0xaf8) | BIT(8), mc + 0xaf8);
	writel(w, mc + 0x208);
	writel(rows, mc + 0x20c);
	writel(w / 16, mc + 0x980);
	writel(1, mc + 0x220);
	writel(y >> 9, mc + 0x224);
	writel(uv >> 8, mc + 0x228);
	writel(w / 16, mc + 0x22c);
	writel(3, mc + 0x238);
	writel(1, mc + 0x250);
	writel(w / 16 - 1, mc + 0x260);
	writel(lines * 4 - 1, mc + 0x264);
	writel(0, pp + 0x630);
	writel(header, h + 0xbc);
	writel((slice->qp << 8) | 0x60, h + 0xc0);
	writel((slice->filter ? BIT(29) : 0) | (poc ? 0x0c0030f0 : 0x080000ff), h + 0xc4);
	writel(poc << 8, h + 0xc8);
	writel(slice->refs == 2 ? 0x12 : slice->refs, h + 0xcc);
	writel(poc ? 0xffff0115 : 0xffff1415, h + 0xf4);
	writel(((lines - 1) << 16) | (cols - 1), top + 0x68);
	writel((rows << 16) | w, top + 0x70);
	writel((lines << 16) | cols, top + 0x94);
	writel(0, top + 0x100);
	writel(0x77a1, h + 0xa0);
	writel(0x11108, h + 0xa4);
	writel(0x575263, h + 0xa8);
	writel(slice->video ? 0x2000001 : (slice->wpp ? 0x2000211 : 0x2000011), h + 0xac);
	writel(0x1a51, h + 0xb0);
	writel(0x1000000, h + 0xb4);
	writel(1, h + 0xb8);
	for (i = 0; i < 64; i += 4) {
		writel(i ? 0 : BIT(cols - 1), h + 0x140 + i);
		writel(i ? 0 : BIT(lines - 1), h + 0x180 + i);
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
	if (memchr_inv(bank + plane * 3 / 2, 0, HEVC_BANK - plane * 3 / 2)) {
		ret = -EOVERFLOW;
		goto out;
	}
	if (hevc_stream) {
		ret = readl(h + 0xe4) ? -EILSEQ : 0;
		goto out;
	}
	linearize_plane(linear, bank, rows, 32);
	linearize_plane(linear + pixels, bank + plane, rows / 2, 16);
	luma = crc32_le(~0, linear, pixels) ^ ~0;
	chroma = crc32_le(~0, linear + pixels, pixels / 2) ^ ~0;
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
