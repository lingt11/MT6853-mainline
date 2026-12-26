/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6853 legacy VLD. No register mapping in userspace. The command
 * parameters below are derived from the Cannon firmware's I/P modes.
 * Use separate bitstream, scratch, reconstruction and output banks.
 */
static unsigned int mpeg_stream;
module_param(mpeg_stream, uint, 0400);

#define MPG_FIFO SZ_1M
#define MPG_AUX (2 * SZ_1M)
#define MPG_REC(i) ((3 + (i) * 4) * SZ_1M)
#define MPG_OUT(i) MPG_REC(3 + (i))
#define MPG_POOL MPG_OUT(2)

struct mpg_frame {
	u32 bits, quant, code, slot, rate, source;
	bool pred;
};

static bool mpg_selected, mpg_started, mpg_valid, mpg_fault;
static u32 mpg_last, mpg_rate;
static DECLARE_WAIT_QUEUE_HEAD(mpg_wait);
static unsigned long mpg_converting;

/* Frame pictures, default matrices, progressive scan, no B pictures. */
static int mpg2_header(const u8 *d, u32 len, struct mpg_frame *f)
{
	bool sequence = false, extended = false, picture = false, coding = false;
	unsigned int pos = 0, row = 0;

	while (pos + 4 <= len) {
		u32 start = get_unaligned_be32(d + pos);
		const u8 *p = d + pos + 4;

		if (start == 0x1b3) {
			if (picture || sequence || len - pos < 12 ||
			    (get_unaligned_be32(p) >> 8) != (width << 12 | height) ||
			    (p[7] & 3))
				return -EINVAL;
			sequence = true;
		} else if (start == 0x100) {
			if (picture || len - pos < 8)
				return -EINVAL;
			picture = true;
			switch ((p[1] >> 3) & 7) {
			case 1: break;
			case 2: f->pred = true; break;
			default: return -EOPNOTSUPP;
			}
		} else if (start == 0x1b5) {
			if (len - pos < 9)
				return -EINVAL;
			if ((p[0] >> 4) == 1 && !picture) {
				if (!sequence || extended || (p[1] & 15) != 10 || (p[2] & 0xe0))
					return -EOPNOTSUPP;
				extended = true;
			} else if ((p[0] >> 4) == 8 && picture && !coding) {
				if ((p[2] & 15) != 3 || p[3] != 0x41 || p[4] != 0x80)
					return -EOPNOTSUPP;
				f->code = (get_unaligned_be32(p) >> 12) & 0xffff;
				coding = true;
			} else {
				return -EOPNOTSUPP;
			}
		} else if (start >= 0x101 && start <= 0x1af) {
			if (!coding || (start & 255) != ++row || row > height / 16 ||
			    len - pos < 6 || !(p[0] >> 3))
				return -EINVAL;
			if (row == 1)
				f->bits = pos * 8;
		} else if (start == 0x1b7 && row && pos + 4 == len) {
			break;
		} else if (row || (start != 0x1b8 && start != 0x1b2)) {
			return -EOPNOTSUPP;
		}
		pos += 4;
		while (pos + 4 <= len && get_unaligned_be24(d + pos) != 1)
			pos++;
	}
	return row == height / 16 && f->bits && f->bits <= 8192 &&
	       (sequence ? extended : mpg_valid) ? 0 : -EINVAL;
}

/* MPEG-4 Visual Simple Profile, rectangular 4:2:0 VOL.
 * Short headers use baseline H.263 without optional coding tools.
 */
static int mpg4_header(const u8 *d, u32 len, struct mpg_frame *f)
{
	struct hevc_bits b = { .data = d, .end = len * 8 };
	bool vol = false;
	unsigned int i;

	if (mpeg_stream == 263) {
		if (get_unaligned_be24(d) >> 2 != 32)
			return -EINVAL;
		b.pos = 30;
		if (hevc_bits_get(&b, 5) != 16)
			return -EOPNOTSUPP;
		f->source = hevc_bits_get(&b, 3);
		if (!f->source || f->source > ARRAY_SIZE(h263_sizes) ||
		    h263_sizes[f->source - 1].width != width ||
		    h263_sizes[f->source - 1].height != height)
			return -EOPNOTSUPP;
		f->pred = hevc_bits_get(&b, 1);
		if (hevc_bits_get(&b, 4))
			return -EOPNOTSUPP;
		f->quant = hevc_bits_get(&b, 5);
		if (hevc_bits_get(&b, 2))
			return -EOPNOTSUPP;
	} else {
		for (i = 0; i + 8 <= len && i < 1024; i++) {
			u32 code = get_unaligned_be32(d + i);

			if (code == 0x1b6)
				break;
			if ((code & ~15) != 0x120)
				continue;
			/* Square pixels, rectangular progressive shape, variable
			 * rate, 8-bit samples, no optional coding tools. */
			if (vol || len - i < 15)
				return -EINVAL;
			b.pos = (i + 4) * 8;
			if (hevc_bits_get(&b, 16) != 0xc4 ||
			    hevc_bits_get(&b, 13) != 0x11b1)
				return -EOPNOTSUPP;
			f->rate = hevc_bits_get(&b, 16);
			if (!f->rate || hevc_bits_get(&b, 3) != 5 ||
			    hevc_bits_get(&b, 13) != width || !hevc_bits_get(&b, 1) ||
			    hevc_bits_get(&b, 13) != height || hevc_bits_get(&b, 13) != 0x1443)
				return -EOPNOTSUPP;
			vol = true;
		}
		if (i + 8 > len || i >= 1024 || (!vol && !mpg_valid))
			return -EINVAL;
		if (!vol)
			f->rate = mpg_rate;
		b.pos = (i + 4) * 8;
		if (hevc_bits_get(&b, 1))
			return -EOPNOTSUPP;
		f->pred = hevc_bits_get(&b, 1);
		if (hevc_bits_get(&b, 1) && hevc_bits_get(&b, 1))
			return -EOPNOTSUPP;
		if (!hevc_bits_get(&b, 1) || hevc_bits_get(&b, max(1, fls(f->rate - 1))) >= f->rate ||
		    hevc_bits_get(&b, 2) != 3)
			return -EINVAL;
		if (f->pred)
			hevc_bits_get(&b, 1);
		if (hevc_bits_get(&b, 3))
			return -EOPNOTSUPP;
		f->quant = hevc_bits_get(&b, 5);
		if (f->pred && hevc_bits_get(&b, 3) != 1)
			return -EOPNOTSUPP;
		for (i += 4; i + 4 <= len; i++)
			if (get_unaligned_be24(d + i) == 1)
				return -EINVAL;
	}
	f->bits = b.pos;
	return b.bad || !f->quant || f->bits + 8 >= b.end ? -EINVAL : 0;
}

static int mpg_fifo(void __iomem *v, unsigned int len, u32 skip)
{
	u32 base = mv_dma, status;

	writel(base >> 6, v + 0xb4);
	writel((base + MPG_FIFO) >> 6, v + 0xb8);
	writel(base, v + 0xb0);
	writel(base + len + 576, v + 0x110);
	writel(0x100, v + 0x108);
	writel(0, v + 0x108);
	if (readl(v + 0xb4) != base >> 6 ||
	    readl(v + 0xb8) != (base + MPG_FIFO) >> 6)
		return -EIO;
	writel(BIT(20), v + 0x8c);
	if (readl_poll_timeout(v + 0xe8, status, status & 1, 5, 50000))
		return -ETIMEDOUT;
	writel(BIT(23), v + 0x8c);
	readl(v + 0xf0);
	while (skip >= 24) {
		readl(v + 0x60);
		skip -= 24;
	}
	if (skip)
		readl(v + skip * 4);
	readl(v + 0xf0);
	return 0;
}

static int mpg2_run(void __iomem *v, void __iomem *mc, void __iomem *pp,
		    const struct mpg_frame *f, u32 len)
{
	u32 y = mv_dma + MPG_OUT(f->slot), uv = y + dec_y;
	u32 ref = f->pred ? mv_dma + MPG_OUT(mpg_last) : y;
	int ret;

	writel(0x30fff, v + 0x9c);
	writel(0x10000000, v + 0xec);
	ret = mpg_fifo(v, len, f->bits);
	if (ret)
		return ret;
	writel((f->pred ? 0xe0400000 : 0xe0200000) | f->code, v + 0x88);
	writel(0x40f001ff, v + 0x90);
	writel((height << 16) | width, v + 0x870);
	writel(width / 16, mc + 0x980);
	writel(0, v + 0x104);
	writel(0x400, v + 0x104);
	writel(0x1ff, v + 0x94);
	writel(0x3ff, v + 0x98);
	writel(0, mc + 0x220);
	writel(0, mc + 0xa60);
	for (u32 i = 0; i < 2; i++) {
		u32 a = i == f->slot ? y : ref;

		writel(a >> 9, mc + i * 8);
		writel((a + dec_y) >> 8, mc + i * 8 + 4);
	}
	writel(BIT(24), mc + 0x920);
	writel(BIT(28), pp + 0x3c);
	writel(uv >> 4, mc + 0x850);
	writel(y >> 4, mc + 0x854);
	writel(1, mc + 0x858);
	writel(0, mc + 0x20);
	writel(f->slot, mc + 0x24);
	writel(f->pred ? mpg_last : 0, mc + 0x18);
	writel(width, mc + 0x208);
	writel(height, mc + 0x20c);
	if (readl(mc + 0x854) != y >> 4 || readl(mc + 0x850) != uv >> 4)
		return -EIO;
	writel(0x4000ff, v + 0x8c);
	return 0;
}

static int mpg4_run(void __iomem *v, void __iomem *mc, void __iomem *pp,
		    const struct mpg_frame *f, u32 len)
{
	u32 y = mv_dma + MPG_OUT(f->slot), uv = y + dec_y;
	/* Preserve the on-chip MV window across I/P submissions. */
	u32 aux = mv_dma + MPG_AUX, mv = (aux + SZ_512K) >> 4;
	u32 cols = width / 16, rows = height / 16, units = cols * rows;
	/* The pair of bit maps uses groups of 32 macroblocks, rounded to 64 bytes. */
	u32 groups = ALIGN(DIV_ROUND_UP(units, 32), 4);
	bool sh = mpeg_stream == 263;
	int ret;

	writel(0x65ff10, dec_misc + 0x160);
	writel(0x30000, mc + 0x21c);
	writel(f->pred && !sh, mv_reg + 0x2e0);
	writel(0, mv_reg + 0x2e4);
	writel(0x10001, mv_reg + 0x2e8);
	writel(~0U, mv_reg + 0x2ec);
	writel(f->pred && !sh ? 0x4000 : 0, mv_reg + 0x2f0);
	writel(0, mv_reg + 0x2f4);
	writel(BIT(30), mv_reg + 0x2f8);
	writel(BIT(30), mv_reg + 0x2fc);
	writel(0, mv_reg + 0x2d8);
	writel(0, mv_reg + 0x2dc);
	writel(mv, mv_reg + 0x20c);
	writel(0, mv_reg + 0x218);
	writel(0x2000, mv_reg + 0x220);
	writel(mv, mv_reg + 0x30c);
	writel(mv + units - 1, mv_reg + 0x310);
	writel(mv + units - 1, mv_reg + 0x314);
	writel(0x2002, mv_reg + 0x220);

	writel(1, mc + 0x1fc);
	writel(0, mc + 0x200);
	writel(f->slot && !sh, mc + 0x204);
	writel(width, mc + 0x208);
	writel(height, mc + 0x20c);
	writel(0, mc + 0x21c);
	for (u32 i = 0; i < 3; i++) {
		u32 a = mv_dma + MPG_REC(i), off = i == 2 ? 0x9c : i * 8;

		writel(a >> 9, mc + off);
		writel((a + dec_y) >> 8, mc + off + 4);
	}
	writel(!f->slot, mc + 0x24);
	writel(f->slot, mc + 0x18);
	writel(BIT(24), mc + 0x920);
	writel(cols, mc + 0x980);
	writel(BIT(28), pp + 0x3c);
	writel(1, mc + 0x220);
	writel(y >> 9, mc + 0x224);
	writel(uv >> 8, mc + 0x228);
	writel(cols, mc + 0x22c);
	writel(0, mc + 0x700);
	writel(3, mc + 0x238);
	writel(0, mc + 0x250);
	writel(0, mc + 0x658);
	writel(cols - 1, mc + 0x260);
	writel(rows - 1, mc + 0x264);
	writel(0x100, v + 0x1e8);
	writel(0x10001, v + 0x1c8);
	writel(f->pred ? 0x201000 : sh ? 0x1000 : 0, v + 0x88);
	writel(sh ? 0x4080000 : f->rate, v + 0x1c4);
	writel(f->source, v + 0x1d8);
	writel(f->quant, v + 0x1d4);
	writel(0x1ff, v + 0x90);
	writel(0x1ff, v + 0x94);
	writel(((rows - 1) << 16) | (cols - 1), v + 0x868);
	writel(((height + 15) << 16) | (width + 15), v + 0x870);
	writel(aux, v + 0x828);
	writel(aux + SZ_128K, v + 0x2d4);
	writel(aux + SZ_128K + groups * 16, v + 0x2d8);
	writel(0x6000000 | groups, v + 0x2dc);
	writel(sh ? 0x21 : 0x31, v + 0x1fc);
	writel(0, v + 0x2e0);
	writel(0x2800040, v + 0x2f4);
	writel(sh ? 0x8843 : 0x8003, v + 0x2f8);
	writel(0x3800000, v + 0x304);
	writel(units << 16, v + 0x308);
	writel(units * 0x10001, v + 0x30c);
	writel(0, v + 0x2e8);
	writel(0x100, v + 0x1d0);
	ret = mpg_fifo(v, len, f->bits);
	if (ret)
		return ret;
	writel(1, v + 0x1cc);
	writel(0, v + 0x1cc);
	writel(1, v + 0x1d0);
	writel(0, v + 0x1d0);
	writel(BIT(27), v + 0x8c);
	writel(0, v + 0x1d0);
	writel(~0U, v + 0x844);
	writel(readl(v + 0x84) | 0x600, v + 0x84);
	writel(0xb00000, v + 0xdc);
	writel(f->pred ? 0x45 : 0x10000, v + 0x2ec);
	writel((sh ? BIT(28) : BIT(27)) | (f->pred ? 0 : 0x103ff), v + 0x2f0);
	writel(sh ? BIT(19) : BIT(17), v + 0x2e8);
	writel(0x3808000, v + 0x304);
	writel(readl(dec_misc + 0x204) | 8, dec_misc + 0x204);
	if (readl(mc + 0x224) != y >> 9 || readl(mc + 0x228) != uv >> 8 ||
	    readl(v + 0x828) != aux)
		return -EIO;
	writel(1, v + 0x1e4);
	writel(0, v + 0x1e4);
	return 0;
}

static int mpg_decode(const u8 *src, u32 len, const struct mpg_frame *f)
{
	void __iomem *v, *mc, *pp;
	bool m2 = mpeg_stream == 2;
	u32 state;
	u8 *bank = mv_cpu + MPG_OUT(f->slot);
	int ret = -ENOMEM;

	if (mv_bytes != MPG_POOL || !IS_ALIGNED(mv_dma, SZ_4K) ||
	    upper_32_bits(mv_dma + mv_bytes) || f->slot > 1 ||
	    dec_y * 3 / 2 + SZ_64K > SZ_4M || !dec_clock_ready() || readl(dec_smi))
		return -EBUSY;
	v = ioremap(0x16020000, SZ_4K);
	mc = ioremap(0x16021000, SZ_4K);
	pp = ioremap(0x16024000, SZ_4K);
	if (!v || !mc || !pp)
		goto out;
	memcpy(mv_cpu, src, len);
	memset(mv_cpu + len, 0, 1024);
	memset(bank, 0, dec_y * 3 / 2 + SZ_64K);
	dma_wmb();
	writel(0, dec_misc + 0xf4);
	writel(0x101, v + 0x108);
	writel(m2 ? 0xfffe : 0, dec_misc + 0xc8);
	writel(m2 ? 0x7f6a11df : 0, dec_misc + 0xcc);
	writel(m2 ? 0xfffffffb : 0, dec_misc + 0x178);
	writel(1, dec_misc + 0x84);
	writel(0, v + 0x108);
	writel(1, dec_misc + 0xec);
	writel(1, dec_misc + 4);
	ret = -EIO;
	if (readl(dec_misc + 0xa4) & BIT(16))
		goto reset;
	ret = m2 ? mpg2_run(v, mc, pp, f, len) : mpg4_run(v, mc, pp, f, len);
	if (ret)
		goto reset;
	ret = readl_poll_timeout(dec_misc + 0xa4, state, state & BIT(16), 20, 250000);
	pr_debug("cannon-vcu: codec=%u irq=%x mb=%u,%u\n",
		 mpeg_stream, state, readl(mc + 0x28), readl(mc + 0x2c));
	if (ret)
		goto reset;
	writel(state | 0x11, dec_misc + 0xa4);
	writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
	dma_rmb();
	if (readl(mc + 0x28) != width / 16 - 1 || readl(mc + 0x2c) != height / 16 - 1)
		ret = -EILSEQ;
	if (hevc_dirty(bank + dec_y * 3 / 2, SZ_64K) ||
	    hevc_dirty(mv_cpu + MPG_FIFO, SZ_64K) ||
	    hevc_dirty(mv_cpu + MPG_REC(0) - SZ_64K, SZ_64K))
		ret = -EOVERFLOW;
reset:
	writel(0x101, v + 0x108);
	readl(v + 0x108);
	writel(0, v + 0x108);
	if (readl_poll_timeout(dec_smi, state, !state, 50, 250000))
		ret = -EBUSY;
out:
	if (pp)
		iounmap(pp);
	if (mc)
		iounmap(mc);
	if (v)
		iounmap(v);
	return ret;
}
