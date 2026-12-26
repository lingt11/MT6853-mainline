/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6853 VP8, normal 8-bit profile. The decoder's two readers share a
 * bounded FIFO. All reference addresses come from the private MM21 pool. */
#include "vp8_tables.h"

#define VP8_FIFO SZ_1M
#define VP8_SEG (2 * SZ_1M)
#define VP8_AUX0 (VP8_SEG + SZ_512K)
#define VP8_AUX1 (VP8_AUX0 + SZ_256K)
#define VP8_PICS (3 * SZ_1M)
#define VP8_BANK SZ_4M
#define VP8_POOL (VP8_PICS + 4 * VP8_BANK)
#define VP8_PIC(i) (VP8_PICS + (i) * VP8_BANK)

static bool vp8_stream;
module_param(vp8_stream, bool, 0400);

struct vp8_probs {
	u32 coeff[96][3];
	u32 modes[2], mv_head, mv[4][3];
};

static struct vp8_probs vp8_ctx;
static s8 vp8_lf[8];

/* Feature data and the per-macroblock map have independent update flags.
 * A keyframe resets both, including when segmentation is disabled. */
static struct {
	bool absolute;
	s8 quant[4], filter[4];
	u32 map[0x440];
} vp8_seg;

struct vp8_pic {
	u32 first, w, h, slot;
	bool inter, show, simple, deltas, entropy, last, golden, alt;
	bool segmented, update_map;
	u8 version, level, sharp, copy_gold, copy_alt, bias;
	s8 lf[8];
};

static int vp8_header(const u8 *data, u32 size, struct vp8_pic *f)
{
	u32 tag;

	if (size < 10 || size > VP8_FIFO - 1024)
		return -EINVAL;
	tag = get_unaligned_le24(data);
	f->inter = tag & 1;
	f->version = (tag >> 1) & 7;
	f->show = tag & BIT(4);
	f->first = (tag >> 5) + (f->inter ? 3 : 10);
	if (f->version > 3 || (tag >> 5) < 2 || f->first >= size || f->first >= BIT(19))
		return -EOPNOTSUPP;
	if (f->inter) {
		f->w = width;
		f->h = height;
		memcpy(f->lf, vp8_lf, sizeof(f->lf));
	} else {
		if (get_unaligned_be24(data + 3) != 0x9d012a)
			return -EINVAL;
		f->w = get_unaligned_le16(data + 6);
		f->h = get_unaligned_le16(data + 8);
		if (!vp8_size_ok(f->w, f->h))
			return -EOPNOTSUPP;
		f->last = f->golden = f->alt = true;
	}
	return 0;
}

static void vp8_defaults(void)
{
	static const u32 mv[4][3] = {
		{ 0x93ac92e1, 0x009c27d6 },
		{ 0x4b848180, 0xefceb291, 0xfefe },
		{ 0xeb77aacc, 0x00e4e68c },
		{ 0x4a828280, 0xeccbb494, 0xfefe },
	};

	memcpy(vp8_ctx.coeff, vp8_coeff, sizeof(vp8_coeff));
	vp8_ctx.modes[0] = 0x258c5670;
	vp8_ctx.modes[1] = 0xcc65a2;
	vp8_ctx.mv_head = 0x8080a2a4;
	memcpy(vp8_ctx.mv, mv, sizeof(mv));
}

/* SRAM uses four-word strides even when the final word is unused. */
static void vp8_mv_probs(void __iomem *p, bool save)
{
	if (save)
		vp8_ctx.mv_head = readl(p + 0x120);
	else
		writel(vp8_ctx.mv_head, p + 0x120);
	for (int i = 0; i < 4; i++) {
		writel(12 + i * 4, p + 0x108);
		for (int j = 0; j < 2 + (i & 1); j++) {
			if (save)
				vp8_ctx.mv[i][j] = readl(p + 0x10c);
			else
				writel(vp8_ctx.mv[i][j], p + 0x10c);
		}
	}
}

static void vp8_coeff_probs(void __iomem *p, bool save)
{
	for (int i = 0; i < 96; i++) {
		writel(i * 4, p + 0x100);
		for (int j = 0; j < 3; j++) {
			if (save)
				vp8_ctx.coeff[i][j] = readl(p + 0x104) &
					(j == 2 ? 0xffffff : U32_MAX);
			else
				writel(vp8_ctx.coeff[i][j], p + 0x104);
		}
	}
}

static int vp8_fetch(void __iomem *v, u32 base, u32 off, u32 size)
{
	u32 state;
	int ret;

	writel(base >> 6, v + 0xb4);
	writel((base + VP8_FIFO) >> 6, v + 0xb8);
	writel(base + off, v + 0xb0);
	writel(base + size + 1024, v + 0x110);
	writel(0x100, v + 0x108);
	writel(0, v + 0x108);
	if (readl(v + 0xb4) != base >> 6 || readl(v + 0xb8) != (base + VP8_FIFO) >> 6)
		return -EIO;
	writel(BIT(20), v + 0x8c);
	ret = readl_poll_timeout(v + 0xe8, state, state & 1, 5, 50000);
	if (!ret)
		writel(BIT(23), v + 0x8c);
	return ret;
}

static u32 vp8_lit(void __iomem *p, u32 n)
{
	return readl(p + 0x80 + 4 * n) & (BIT(n) - 1);
}

static int vp8_delta(void __iomem *p, u32 n)
{
	int v = vp8_lit(p, n);

	return vp8_lit(p, 1) ? -v : v;
}

static void vp8_segments(void __iomem *p, struct vp8_pic *f)
{
	u32 probs = 0;

	f->segmented = vp8_lit(p, 1);
	if (!f->segmented)
		return;
	f->update_map = vp8_lit(p, 1);
	if (vp8_lit(p, 1)) {
		vp8_seg.absolute = vp8_lit(p, 1);
		for (int i = 0; i < 4; i++)
			vp8_seg.quant[i] = vp8_lit(p, 1) ? vp8_delta(p, 7) : 0;
		for (int i = 0; i < 4; i++)
			vp8_seg.filter[i] = vp8_lit(p, 1) ? vp8_delta(p, 6) : 0;
	}
	if (!f->update_map)
		return;
	for (int i = 0; i < 3; i++) {
		u32 prob = vp8_lit(p, 1) ? vp8_lit(p, 8) : 255;

		probs |= prob << (8 * i);
	}
	writel(0, p + 0x108);
	writel(probs, p + 0x10c);
}

static int vp8_adjust(bool enabled, int base, int feature, int limit)
{
	if (!enabled)
		return base;
	return clamp((vp8_seg.absolute ? 0 : base) + feature, 0, limit);
}

static void vp8_quant(void __iomem *vld, void __iomem *p, const struct vp8_pic *f)
{
	int base = vp8_lit(p, 7), delta[5] = {};

	for (int i = 0; i < 5; i++)
		if (vp8_lit(p, 1))
			delta[i] = vp8_delta(p, 4);
	for (int i = 0; i < 4; i++) {
		int q = vp8_adjust(f->segmented, base, vp8_seg.quant[i], 127);
		int d[5];
		u32 y, y2, uv;

		for (int j = 0; j < 5; j++)
			d[j] = clamp(q + delta[j], 0, 127);
		y = (vp8_dc_qlookup[d[0]] << 16) | vp8_ac_qlookup[q];
		y2 = (vp8_dc_qlookup[d[1]] << 17) |
		     max(8, (vp8_ac_qlookup[d[2]] * 101581) >> 16);
		uv = (min(132, (int)vp8_dc_qlookup[d[3]]) << 16) | vp8_ac_qlookup[d[4]];
		writel(i * 16, vld + 0x260);
		writel(y2, vld + 0x264);
		writel(i * 16 + 4, vld + 0x260);
		writel(y, vld + 0x264);
		writel(i * 16 + 8, vld + 0x260);
		writel(uv, vld + 0x264);
	}
}

static int vp8_parts(void __iomem *p, void __iomem *bs, u32 base,
		     const u8 *data, u32 size, u32 first, u32 *log2)
{
	u32 count, off, len;
	int ret = vp8_fetch(bs, base, first, size);

	if (ret)
		return ret;
	for (u32 i = 0; i < (first & 15); i++)
		readl(p + 0x220);
	*log2 = vp8_lit(p, 2);
	count = BIT(*log2);
	off = first + 3 * (count - 1);
	if (off >= size)
		return -EBADMSG;
	for (u32 i = 0; i < count; i++) {
		len = size - off;
		if (i + 1 < count) {
			len = get_unaligned_le24(data + first + 3 * i);
			if ((readl(p + 0x200) >> 8) != get_unaligned_be24(data + first + 3 * i))
				return -EBADMSG;
			readl(p + 0x260);
		}
		if (!len || len > size - off)
			return -EBADMSG;
		writel(base + off, p + 0xc0 + i * 4);
		writel(len, p + 0xe0 + i * 4);
		off += len;
	}
	writel(0x100, p + 0x144);
	writel(0, p + 0x144);
	readl(p + 0x114);
	return 0;
}

static int vp8_parse(void __iomem *vld, void __iomem *p, void __iomem *bs,
		     const u8 *data, u32 size, struct vp8_pic *f)
{
	u32 state, skip, probs = 0, parts;
	int ret;

	for (int i = 0; i < (f->inter ? 3 : 10); i++) {
		if (readl(p) >> 24 != data[i])
			return -EBADMSG;
		readl(p + 0x20);
	}
	writel(((DIV_ROUND_UP(f->h, 16) - 1) << 16) | (DIV_ROUND_UP(f->w, 16) - 1), vld + 0x868);
	writel((f->first << 8) | (f->version << 1) | f->inter, p + 0xa8);
	if (!f->inter)
		vp8_mv_probs(p, false);
	readl(p + 0x110);
	if (!f->inter) {
		if (vp8_lit(p, 1))
			return -EOPNOTSUPP;
		vp8_lit(p, 1);
	}
	vp8_segments(p, f);
	f->simple = vp8_lit(p, 1);
	f->level = vp8_lit(p, 6);
	f->sharp = vp8_lit(p, 3);
	f->deltas = vp8_lit(p, 1);
	if (f->deltas && vp8_lit(p, 1))
		for (int i = 0; i < 8; i++)
			if (vp8_lit(p, 1))
				f->lf[i] = vp8_delta(p, 6);
	ret = vp8_parts(p, bs, lower_32_bits(mv_dma), data, size, f->first, &parts);
	if (ret)
		return ret;
	vp8_quant(vld, p, f);
	if (f->inter) {
		f->golden = vp8_lit(p, 1);
		f->alt = vp8_lit(p, 1);
		if (!f->golden)
			f->copy_gold = vp8_lit(p, 2);
		if (!f->alt)
			f->copy_alt = vp8_lit(p, 2);
		if (f->copy_alt == 3 || f->copy_gold == 3)
			return -EBADMSG;
		f->bias = vp8_lit(p, 1);
		f->bias |= vp8_lit(p, 1) << 1;
		writel(f->bias, mv_reg + 0x2d4);
	}
	f->entropy = vp8_lit(p, 1);
	if (f->inter)
		f->last = vp8_lit(p, 1);
	vp8_coeff_probs(p, false);
	writel(1, p + 0x148);
	ret = readl_poll_timeout(p + 0x148, state, !state, 2, 20000);
	if (ret)
		return ret;
	skip = vp8_lit(p, 1);
	writel((f->segmented << 4) | (f->update_map << 8) |
	       (parts << 12) | (skip << 16), p + 0xac);
	if (skip)
		probs = vp8_lit(p, 8);
	if (f->inter)
		for (int i = 1; i < 4; i++)
			probs |= vp8_lit(p, 8) << (8 * i);
	writel(probs, p + 0xb0);
	if (!f->inter)
		return 0;
	for (int i = 0; i < 2; i++) {
		u32 mode = vp8_ctx.modes[i];

		if (vp8_lit(p, 1)) {
			mode = 0;
			for (int j = 0; j < 4 - i; j++)
				mode |= vp8_lit(p, 8) << (8 * j);
			if (f->entropy)
				vp8_ctx.modes[i] = mode;
		}
		writel(4 + i * 4, p + 0x108);
		writel(mode, p + 0x10c);
	}
	vp8_mv_probs(p, false);
	writel(1, p + 0x14c);
	return readl_poll_timeout(p + 0x14c, state, !state, 2, 20000);
}

/* LAST, GOLDEN and ALTREF. Choose whichever of
 * the four slots isn't a live reference before issuing any frame DMA. */
static u8 vp8_ref[3];

static int vp8_decode(const u8 *data, u32 len, struct vp8_pic *f)
{
	void __iomem *v, *mc, *pp, *bs2, *vp, *p, *bs;
	u32 base = lower_32_bits(mv_dma), y = base + VP8_PIC(f->slot);
	u32 w = ALIGN(f->w, 16), h = f->h, plane = w * ALIGN(h, 32), uv = y + plane;
	u32 state, rows = DIV_ROUND_UP(h, 16), cols = w / 16;
	u8 *bank = mv_cpu + VP8_PIC(f->slot);
	int ret = -ENOMEM;

	if (mv_bytes != VP8_POOL || !IS_ALIGNED(base, SZ_4K) ||
	    upper_32_bits(mv_dma + mv_bytes) || f->slot >= 4 ||
	    plane * 3 / 2 + SZ_64K > VP8_BANK || !dec_clock_ready() || readl(dec_smi))
		return -EINVAL;
	v = ioremap(0x16020000, SZ_4K);
	mc = ioremap(0x16021000, SZ_4K);
	pp = ioremap(0x16024000, SZ_4K);
	bs2 = ioremap(0x16026000, SZ_4K);
	vp = ioremap(0x16027000, SZ_4K);
	if (!v || !mc || !pp || !bs2 || !vp)
		goto out;
	bs = bs2 + 0x800;
	p = vp + 0x800;
	if (!f->inter) {
		vp8_defaults();
		memset(&vp8_seg, 0, sizeof(vp8_seg));
		memset(mv_cpu + VP8_SEG, 0, VP8_PICS - VP8_SEG);
	}
	memcpy(mv_cpu, data, len);
	memset(mv_cpu + len, 0, 1024);
	memset(bank + plane * 3 / 2, 0, SZ_64K);
	dma_wmb();
	writel(readl(dec_misc + 0xf4) & ~1, dec_misc + 0xf4);
	writel(0x101, v + 0x108);
	writel(0x101, bs + 0x108);
	writel(1, dec_misc + 0x84);
	writel(0xff7f, dec_misc + 0xc8);
	writel(0x71201102, dec_misc + 0xcc);
	writel(0xfffffffb, dec_misc + 0x178);
	writel(readl(mc + 0x920) | BIT(24), mc + 0x920);
	writel(0, v + 0x108);
	writel(0, bs + 0x108);
	writel(1, dec_misc + 0xec);
	writel(1, p + 0xa4);
	writel(0x65ff10, dec_misc + 0x160);
	ret = vp8_fetch(v, base, 0, len);
	if (ret)
		goto reset;
	writel(1, p + 0x144);
	writel(0, p + 0x144);
	writel(1, dec_misc + 4);
	/* VDEC is power-cycled between frames. Restore the segment IDs in
	 * descending word order within each 128-bit SRAM line. */
	for (u32 i = 0; i < ARRAY_SIZE(vp8_seg.map); i++) {
		writel(BIT(16) | (i ^ 3), mc + 0x93c);
		writel(vp8_seg.map[i ^ 3], mc + 0x940);
	}
	ret = vp8_parse(v, p, bs, data, len, f);
	if (ret)
		goto reset;
	/* Save parser SRAM now. After the completion IRQ reads can return zeros. */
	if (f->entropy) {
		vp8_coeff_probs(p, true);
		if (f->inter)
			vp8_mv_probs(p, true);
	}
	writel(w, mc + 0x208);
	writel(ALIGN(h, 16), mc + 0x20c);
	writel(cols, mc + 0x980);
	/* Version 0 uses six-tap interpolation, version 3 full-pixel MVs. */
	writel(f->version == 0 ? BIT(4) : f->version == 3 ? BIT(8) : 0, mc + 0x97c);
	writel(plane, mc + 0x934);
	for (int i = 0; i < 3; i++)
		writel(f->inter ? base + VP8_PIC(vp8_ref[i]) : y, mc + 0x3e0 + 4 * i);
	writel(1, mc + 0x220);
	writel(1, mc + 0x250);
	writel(y >> 9, mc + 0x224);
	writel(uv >> 8, mc + 0x228);
	writel(cols, mc + 0x22c);
	writel(cols - 1, mc + 0x260);
	writel(rows - 1, mc + 0x264);
	writel(0, mc + 0x57c);
	writel(base + VP8_SEG, v + 0x83c);
	writel(base + VP8_AUX0, mc + 0xa20);
	writel(base + VP8_AUX1, mc + 0xa24);
	writel(readl(dec_misc + 0xf0) | 1, dec_misc + 0xf0);
	if (f->level) {
		u32 levels = 0;

		for (int i = 0; i < 4; i++)
			levels |= vp8_adjust(f->segmented, f->level, vp8_seg.filter[i], 63)
				  << (8 * i);
		writel(f->simple ? 2 : 3, mc + 0x238);
		writel(1 | (f->simple << 4) | (f->deltas << 8) |
		       (f->inter << 12) | (f->sharp << 16), pp + 0x20);
		writel(levels, pp + 0x24);
		writel(get_unaligned_le32(f->lf), pp + 0x28);
		writel(get_unaligned_le32(f->lf + 4), pp + 0x2c);
	}
	writel((y + plane * 3 / 2) >> 4, mc + 0x850);
	writel(y >> 4, mc + 0x854);
	writel(1, mc + 0x858);
	writel((readl(v + 0x85c) & ~GENMASK(30, 29)) | BIT(29), v + 0x85c);
	writel(3, dec_misc + 4);
	ret = -EIO;
	if (readl(mc + 0x224) != y >> 9 || readl(mc + 0x228) != uv >> 8 ||
	    readl(v + 0x83c) != base + VP8_SEG || (readl(dec_misc + 0xa4) & BIT(16)))
		goto reset;
	writel(1, p + 0xb8);
	writel(0, p + 0xb8);
	ret = readl_poll_timeout(dec_misc + 0xa4, state, state & BIT(16), 20, 250000);
	pr_debug("cannon-vcu: VP8 irq=%x err=%x mb=%x,%x\n", state, readl(p + 0x15c),
		 readl(mc + 0x28), readl(mc + 0x2c));
	if (ret)
		goto reset;
	writel(state | 0x11, dec_misc + 0xa4);
	writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
	dma_rmb();
	if (readl(p + 0x15c)) {
		ret = -EILSEQ;
		goto reset;
	}
	if (f->update_map) {
		for (u32 i = 0; i < ARRAY_SIZE(vp8_seg.map); i++) {
			writel(i ^ 3, mc + 0x93c);
			vp8_seg.map[i ^ 3] = readl(mc + 0x940);
		}
	}
	if (hevc_dirty(bank + plane * 3 / 2, SZ_64K) ||
	    hevc_dirty(mv_cpu + VP8_FIFO, SZ_64K) ||
	    hevc_dirty(mv_cpu + VP8_PICS - SZ_64K, SZ_64K)) {
		ret = -EOVERFLOW;
		goto reset;
	}
reset:
	writel(0x101, v + 0x108);
	writel(0x101, bs + 0x108);
	readl(bs + 0x108);
	writel(0, v + 0x108);
	writel(0, bs + 0x108);
	if (readl_poll_timeout(dec_smi, state, !state, 50, 250000))
		ret = -EBUSY;
out:
	if (vp)
		iounmap(vp);
	if (bs2)
		iounmap(bs2);
	if (pp)
		iounmap(pp);
	if (mc)
		iounmap(mc);
	if (v)
		iounmap(v);
	return ret;
}

static int vp8_init(void)
{
	int ret;

	if (vp9_stream || inter || live || hevc_probe || init_h264 || configure || encode || decode ||
	    m2m_decode || frames || uhd_clock || stock_clock || hevc_stream || hevc_fetch ||
	    hevc_frame || hevc_repeat != 1 || height != 240)
		return -EINVAL;
	vcore_uv = read_core_uv();
	if (vcore_uv < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	ret = pool_open();
	if (ret)
		return ret;
	mv_size = VP8_POOL;
	ret = dec_setup();
	if (ret) {
		pool_close();
		return ret;
	}
	if (mdp && mdp_open())
		pr_info("cannon-vcu: VP8 using CPU conversion\n");
	return 0;
}
