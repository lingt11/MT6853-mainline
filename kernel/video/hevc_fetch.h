/* SPDX-License-Identifier: GPL-2.0-only */
/* Private decoder backend. Never map registers or DMA buffers into userspace.
 * Reuse the private coherent allocation otherwise used for AVC motion data.
 */
#include "hevc_frame.h"
static int hevc_read_au(const struct cannon_hevc_au *au, struct cannon_slice *prev,
			const struct cannon_slice *validated)
{
	void __iomem *vld, *hevc;
	struct cannon_slice slice = *validated;
	u32 state, base, end;
	int ret;

	ret = -ENODEV;
	if (mv_bytes < HEVC_POOL ||
	    upper_32_bits(mv_dma + mv_bytes) || !IS_ALIGNED(mv_dma, 128) ||
	    !dec_clock_ready() || readl(dec_smi))
		return -EBUSY;
	vld = ioremap(0x16020000, SZ_4K);
	hevc = ioremap(0x16028000, SZ_4K);
	if (!vld || !hevc)
		goto done;
	base = lower_32_bits(mv_dma);
	end = base + HEVC_FIFO;
	if (!slice.poc) {
		width = dec_stride = slice.w;
		height = slice.h;
	}
	/* Reference lists never cross an IDR. Only the destination slot is
	 * writable and must be cleared before handing it to the engine. */
	memset(mv_cpu, 0, ALIGN(au->size + 512, 128));
	memset(mv_cpu + hevc_vec_offset(slice.slot), 0, HEVC_VEC);
	memset(mv_cpu + hevc_pic_offset(slice.slot), 0, hevc_bank_size());
	memcpy(mv_cpu, au->data, au->size);
	memcpy(mv_cpu + au->size, "\0\0\1\x48\1\x80", 6);
	dma_wmb();
	/* MT6853 VLD reset and HEVC reader mode. Leave SYS clocks to CCF. */
	writel(0x101, vld + 0x108);
	writel(0, dec_misc + 0xf4);
	writel(0x101, vld + 0x108);
	writel(0xfeff, dec_misc + 0xc8);
	writel(0x77e30180, dec_misc + 0xcc);
	writel(0xfffdfa60, dec_misc + 0x178);
	writel(2, dec_misc + 0x84);
	writel(0, vld + 0x108);
	writel(1, dec_misc + 0xec);
	writel(0x100, dec_misc + 4);
	writel(1, hevc + 0x84);
	writel(0x10000000, vld + 0xec);
	/* FIFO bounds in 64-byte units. Keep the padded write pointer separate. */
	writel(base >> 6, vld + 0xb4);
	writel(end >> 6, vld + 0xb8);
	writel(base + slice.nal, vld + 0xb0);
	writel(base + ALIGN(au->size + 512, 128), vld + 0x110);
	writel(0x100, vld + 0x108);
	writel(0, vld + 0x108);
	if (readl(vld + 0xb4) != base >> 6 ||
	    readl(vld + 0xb8) != end >> 6) {
		ret = -EIO;
		goto reset;
	}
	writel(BIT(20), vld + 0x8c);
	ret = readl_poll_timeout(vld + 0xe8, state, state & 1, 5, 50000);
	if (ret)
		goto reset;
	writel(BIT(23), vld + 0x8c);
	/* Discard bytes preceding the NAL in the aligned fetch. */
	for (u32 i = 0; i < (slice.nal & 15); i++)
		readl(hevc + 0x20);
	ret = hevc_one(vld, hevc, au, &slice);
	if (!ret)
		*prev = slice;
reset:
	writel(0x101, vld + 0x108);
	readl(vld + 0x108);
	writel(0, vld + 0x108);
	if (readl_poll_timeout(dec_smi, state, !state, 50, 250000))
		ret = -EBUSY;
done:
	if (hevc)
		iounmap(hevc);
	if (vld)
		iounmap(vld);
	return ret;
}
