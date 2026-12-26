/* SPDX-License-Identifier: GPL-2.0-only */
#include "vp9_probs.h"
#include "vp9_header.h"
#include "vp9_quant.h"

static bool vp9_stream;
module_param(vp9_stream, bool, 0400);
#define VP9_FIFO SZ_1M
#define VP9_VECTOR (2 * SZ_1M)
#define VP9_IMAGE (6 * SZ_1M)
/* Space for 3840x2176 MM21 including a separate guard per reference. */
#define VP9_BANK ALIGN(VP9_MAX_W * ALIGN(VP9_MAX_H, 64) * 3 / 2 + SZ_64K, SZ_256K)
#define VP9_POOL (VP9_IMAGE + VP9_BANKS * VP9_BANK)

static struct vp9_ctx {
	u32 a[ARRAY_SIZE(vp9_sram_a)], b[ARRAY_SIZE(vp9_sram_b)];
} vp9_probs[4];

static u32 vp9_pic(u32 slot)
{
	return VP9_IMAGE + slot * VP9_BANK;
}

static void vp9_defaults(void)
{
	for (int i = 0; i < ARRAY_SIZE(vp9_probs); i++) {
		memcpy(vp9_probs[i].a, vp9_sram_a, sizeof(vp9_sram_a));
		memcpy(vp9_probs[i].b, vp9_sram_b, sizeof(vp9_sram_b));
	}
}

static int vp9_reset_counts(void __iomem *p)
{
	u32 status;

	writel(1, p + 0x1a8);
	return readl_poll_timeout(p + 0x1a8, status, !(status & 1), 2, 20000);
}

/* LAST, GOLDEN and ALTREF are numbered 1..3. The reference whose
 * sign bias differs from the other two is fixed in every compound pair. */
static u32 vp9_ref_ctl(u32 bias, u32 mode)
{
	u32 fixed, var0, var1;

	if (!mode)
		return bias << 16;
	if (!!(bias & BIT(1)) == !!(bias & BIT(2))) {
		fixed = 3;
		var0 = 1;
		var1 = 2;
	} else if (!!(bias & BIT(1)) == !!(bias & BIT(3))) {
		fixed = 2;
		var0 = 1;
		var1 = 3;
	} else {
		fixed = 1;
		var0 = 2;
		var1 = 3;
	}
	return mode | (fixed << 8) | (bias << 16) | (var0 << 24) | (var1 << 26);
}

static int vp9_compressed(void __iomem *p, const struct vp9_header *f, u32 *ref_ctl)
{
	struct vp9_ctx *ctx = &vp9_probs[f->context];
	u32 mode, status, mask, refs = 0;
	int ret;

	/* A key frame resets the VP9 entropy context. The two SRAM ports
	 * auto-increment independently, with addresses in 32-bit words. */
	writel(0x10000, p + 0x198);
	for (int i = 0; i < ARRAY_SIZE(vp9_sram_a); i++)
		writel(ctx->a[i], p + 0x19c);
	writel(0x10000, p + 0x1a0);
	for (int i = 0; i < ARRAY_SIZE(vp9_sram_b); i++)
		writel(ctx->b[i], p + 0x1a4);
	writel(1, p + 0x144);
	writel(0, p + 0x144);
	writel(1, p + 0x110);
	ret = readl_poll_timeout(p + 0x110, status, status & BIT(16), 2, 20000);
	if (ret)
		return ret;
	mode = readl(p + 0x88);
	if (mode == 3)
		mode += readl(p + 0x84);
	if (mode > 4)
		return -EBADMSG;
	writel(mode, p + 0xb4);
	/* Transform, coefficient and macroblock skip probabilities. */
	for (mask = mode == 4 ? 1 : 2; mask <= (f->inter ? BIT(13) : 4); mask <<= 1) {
		/* Reference mode follows the intra/inter probabilities in
		 * the boolean-coded partition. 0=single, 1=compound, 2=select. */
		if (mask == BIT(6) && f->bias && f->bias != 0xe && readl(p + 0x84))
			refs = readl(p + 0x84) ? 2 : 1;
		if ((mask == BIT(6) && refs != 2) ||
		    (mask == BIT(7) && refs == 1) ||
		    (mask == BIT(8) && !refs) ||
		    (mask == BIT(4) && f->filter != 4) ||
		    (mask == BIT(13) && !f->hp))
			continue;
		writel(mask, p + 0xc8);
		writel(0, p + 0xc8);
		ret = readl_poll_timeout(p + 0xcc, status, status & mask, 2, 20000);
		if (ret)
			return ret;
	}
	*ref_ctl = vp9_ref_ctl(f->bias, refs);
	if (readl(p + 0x138) > f->partition * 8 + 32)
		return -EBADMSG;
	if (f->refresh && f->parallel) {
		for (int i = 0; i < ARRAY_SIZE(ctx->a); i++) {
			writel(i, p + 0x198);
			ctx->a[i] = readl(p + 0x19c);
		}
		for (int i = 0; i < ARRAY_SIZE(ctx->b); i++) {
			writel(i, p + 0x1a0);
			ctx->b[i] = readl(p + 0x1a4);
		}
	}
	return 0;
}

static int vp9_decode(const u8 *data, u32 size, const struct vp9_header *f, u32 *refs)
{
	void __iomem *vld, *mc, *mv, *pp, *bs, *p, *region;
	u32 base = lower_32_bits(mv_dma), end = base + VP9_FIFO;
	u32 y = base + vp9_pic(f->slot), vec = (base + VP9_VECTOR) >> 4;
	u32 w = f->w, h = f->h, plane = w * ALIGN(h, 64), uv = y + plane;
	u32 cols = DIV_ROUND_UP(w, 64), rows = DIV_ROUND_UP(h, 64);
	u32 status, i, dequant[2], ref_ctl;
	u8 *bank = mv_cpu + vp9_pic(f->slot);
	int ret = -ENOMEM;

	if (size > VP9_FIFO - 1024 || mv_bytes != VP9_POOL ||
	    upper_32_bits(mv_dma + mv_bytes) || !IS_ALIGNED(base, SZ_4K) || !dec_clock_ready() || readl(dec_smi) ||
	    f->slot >= VP9_BANKS || plane * 3 / 2 + SZ_64K > VP9_BANK)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(f->ref); i++)
		if (f->ref[i] >= VP9_BANKS || (f->inter && f->ref[i] == f->slot))
			return -EINVAL;
	if (!f->inter) {
		vp9_defaults();
		memset(mv_cpu + VP9_VECTOR, 0, VP9_IMAGE - VP9_VECTOR);
	}
	vld = ioremap(0x16020000, SZ_4K);
	mc = ioremap(0x16021000, SZ_4K);
	mv = ioremap(0x16023000, SZ_4K);
	pp = ioremap(0x16024000, SZ_4K);
	region = ioremap(0x16026000, SZ_4K);
	p = ioremap(0x16028400, 0x400);
	if (!vld || !mc || !mv || !pp || !region || !p)
		goto out;
	bs = region + 0x800;
	/* The new bottom guard may overlap a former, larger picture. */
	memset(bank + plane * 3 / 2, 0, SZ_64K);
	memcpy(mv_cpu, data, size);
	memset(mv_cpu + size, 0, 1024);
	dma_wmb();

	writel(0, dec_misc + 0xf4);
	writel(1, dec_misc + 0xec);
	writel(0x101, vld + 0x108);
	writel(0xfdff, dec_misc + 0xc8);
	writel(0x71e31182, dec_misc + 0xcc);
	writel(0xfffff041, dec_misc + 0x178);
	writel(2, dec_misc + 0x84);
	writel(0, vld + 0x108);
	writel(3, dec_misc + 4);
	writel(1, p + 0xa4);
	ret = vp9_reset_counts(p);
	if (ret)
		goto reset;
	for (i = 0; i < 2; i++) {
		void __iomem *reader = i ? bs : vld;

		writel(base >> 6, reader + 0xb4);
		writel(end >> 6, reader + 0xb8);
		writel(BIT(28), reader + 0xec);
		if (readl(reader + 0xb4) != base >> 6 || readl(reader + 0xb8) != end >> 6) {
			ret = -EIO;
			goto reset;
		}
	}
	ret = readl_poll_timeout(vld + 0xf4, status, !(status & BIT(15)) || (status & 1), 5, 50000);
	if (ret)
		goto reset;
	writel(base, vld + 0xb0);
	writel(base + ALIGN(size + 512, 64), vld + 0x110);
	for (i = 0; i < 5; i++)
		writel(0x100, vld + 0x108);
	writel(0, vld + 0x108);
	writel(BIT(20), vld + 0x8c);
	ret = readl_poll_timeout(vld + 0xe8, status, status & 1, 5, 50000);
	if (ret)
		goto reset;
	writel(BIT(23), vld + 0x8c);
	writel(1, p + 0x144);
	writel(0, p + 0x144);
	for (i = 0; i < f->raw; i++) {
		if ((readl(p) >> 24) != data[i]) {
			ret = -EBADMSG;
			goto reset;
		}
		readl(p + 0x20);
	}
	writel((h << 16) | w, vld + 0x870);
	writel(((rows - 1) << 16) | (cols - 1), vld + 0x868);
	writel(1, p + 0xa4);
	writel((f->hp ? BIT(31) : 0) | (f->filter << 24) |
	       (f->refresh ? BIT(3) : 0) | f->inter, p + 0xa8);
	writel(0, p + 0xac);
	writel((f->level << 16) | (f->sharp << 8) | f->deltas, pp + 0xd8);
	writel(get_unaligned_le32(f->lf), pp + 0xdc);
	writel(get_unaligned_le16(f->lf + 4), pp + 0xe0);
	ret = vp9_compressed(p, f, &ref_ctl);
	if (ret)
		goto reset;

	*refs = ref_ctl & 3;
	writel(ref_ctl, p + 0xb0);
	writel(f->use_mv, mv + 0x3c4);
	writel(vec, mv + 0x3c0);
	writel(vec, mv + 0x20c);
	for (i = 0; i < 3; i++) {
		u32 ref = base + vp9_pic(f->ref[i]);

		writel(ref, mc + 0xd28 + 4 * i);
		writel(ref + plane, mc + 0xd34 + 4 * i);
	}
	if (f->inter) {
		writel(0, mc + 0xd80);
		for (i = 0; i < 3; i++) {
			writel((w << 16) | h, mc + 0xd4c + 4 * i);
			writel(w / 16, mc + 0xd70 + 4 * i);
		}
		writel(0x7770777, mc + 0xd7c);
	}
	writel((w / 8 << 16) | (h / 8), mc + 0xd88);
	writel(1, mc + 0x220);
	writel(y >> 9, mc + 0x224);
	writel(uv >> 8, mc + 0x228);
	writel(w / 16, mc + 0x22c);
	writel(3, mc + 0x238);
	writel(1, mc + 0x250);
	writel(w / 16 - 1, mc + 0x260);
	writel(ALIGN(h, 64) / 16 - 1, mc + 0x264);
	writel((h << 16) | w, pp + 0xf0);
	dequant[0] = (vp9_ac[f->q] << 16) | vp9_dc[clamp(f->q + f->dq[0], 0, 255)];
	dequant[1] = (vp9_ac[clamp(f->q + f->dq[2], 0, 255)] << 16) |
		     vp9_dc[clamp(f->q + f->dq[1], 0, 255)];
	writel(1, pp + 0x504);
	for (i = 0; i < 16; i++) {
		writel(i, vld + 0x260);
		writel(i < 2 ? dequant[i] : 0, vld + 0x264);
	}
	writel(0, pp + 0x504);
	writel(0, mc + 0xa60);
	writel(w, mc + 0x208);
	writel(h, mc + 0x20c);

	/* Up to eight inline tiles, no tile-list or count DMA. */
	writel(((f->ny - 1) << 16) | (f->nx - 1), p + 0xc4);
	writel(0, p + 0x100);
	for (i = 0; i < f->nx * f->ny; i++) {
		u32 tile = f->tile[i].offset;

		writel((f->tile[i].len + (tile & 15)) * 8, p + 0x104);
		writel(base + round_down(tile, 16), p + 0x104);
		writel((tile & 15) * 8, p + 0x104);
		writel(((f->tile[i].rows - 1) << 6) | (f->tile[i].cols - 1), p + 0x104);
	}
	writel(0x100014, vld + 0x140);
	writel(0x100014, bs + 0x140);
	writel(0x10111, p + 0xbc);
	ret = vp9_reset_counts(p);
	if (ret)
		goto reset;
	writel(readl(vld + 0x924) | BIT(4), vld + 0x924);
	ret = -EIO;
	if (readl(mc + 0x224) != y >> 9 || readl(mc + 0x228) != uv >> 8 ||
	    readl(mv + 0x20c) != vec || (readl(dec_misc + 0xa4) & BIT(16)))
		goto reset;
	writel(1, p + 0xb8);
	ret = readl_poll_timeout(dec_misc + 0xa4, status, status & BIT(16), 20, 250000);
	pr_debug("cannon-vcu: VP9 irq=%x status=%x\n", status, readl(p + 0x15c));
	if (ret)
		goto reset;
	writel(status | 0x11, dec_misc + 0xa4);
	writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
	if (readl(p + 0x15c)) {
		ret = -EILSEQ;
		goto reset;
	}
	dma_rmb();
	if (hevc_dirty(bank + plane * 3 / 2, SZ_64K) ||
	    hevc_dirty(mv_cpu + VP9_FIFO, SZ_64K) || hevc_dirty(mv_cpu + VP9_IMAGE - SZ_64K, SZ_64K)) {
		ret = -EOVERFLOW;
		goto reset;
	}
reset:
	writel(0x101, vld + 0x108);
	readl(vld + 0x108);
	writel(0, vld + 0x108);
	if (readl_poll_timeout(dec_smi, status, !status, 50, 250000))
		ret = -EBUSY;
out:
	if (p)
		iounmap(p);
	if (region)
		iounmap(region);
	if (pp)
		iounmap(pp);
	if (mv)
		iounmap(mv);
	if (mc)
		iounmap(mc);
	if (vld)
		iounmap(vld);
	return ret;
}

static int vp9_init(void)
{
	int ret;

	if (inter || live || hevc_probe || init_h264 || configure || encode || decode ||
	    m2m_decode || frames || uhd_clock || stock_clock || hevc_stream || hevc_fetch ||
	    hevc_frame || hevc_repeat != 1 || height != 240)
		return -EINVAL;
	vcore_uv = read_core_uv();
	if (vcore_uv < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	ret = pool_open();
	if (ret)
		return ret;
	mv_size = VP9_POOL;
	ret = dec_setup();
	if (ret) {
		pool_close();
		return ret;
	}
	if (mdp && mdp_open())
		pr_info("cannon-vcu: VP9 using CPU conversion\n");
	return 0;
}
