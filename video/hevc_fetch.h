/* SPDX-License-Identifier: GPL-2.0-only */
/* Standalone bitstream reader check. No MMIO mmap or user input.
 * Reuse the private coherent allocation otherwise used for AVC motion data.
 */
#include "hevc_frame.h"
static bool hevc_fetch;
static int fetch_result = -ENODATA;
module_param(hevc_fetch, bool, 0400);
module_param(fetch_result, int, 0400);

static int hevc_read_idr(const struct cannon_hevc_au *au)
{
	void __iomem *vld, *hevc;
	struct cannon_slice slice;
	u32 state, base, pos, end;
	int ret;

	ret = parse_hevc_idr(au, &slice);
	if (ret)
		return ret;
	ret = -ENODEV;
	if (mv_bytes < (hevc_frame ? SZ_2M : SZ_64K) ||
	    upper_32_bits(mv_dma + SZ_64K) || !IS_ALIGNED(mv_dma, 128) ||
	    !dec_clock_ready() || readl(dec_smi))
		return -EBUSY;
	vld = ioremap(0x16020000, SZ_4K);
	hevc = ioremap(0x16028000, SZ_4K);
	if (!vld || !hevc)
		goto done;
	BUILD_BUG_ON(sizeof(hevc_idr) != 614);
	base = lower_32_bits(mv_dma);
	end = base + SZ_64K;
	memset(mv_cpu, 0, mv_bytes);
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
	writel(base + 88, vld + 0xb0);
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
	/* Consume the eight bytes before the IDR in the aligned 16-byte word. */
	for (int i = 0; i < 8; i++)
		readl(hevc + 0x20);
	if (hevc_frame) {
		ret = hevc_one(vld, hevc, au, &slice);
		goto reset;
	}
	/* This fixture has no emulation prevention bytes in the IDR. */
	for (pos = 88; pos < au->size; pos++) {
		if ((readl(hevc) >> 24) != au->data[pos]) {
			ret = -EBADMSG;
			break;
		}
		readl(hevc + 0x20);
	}
	pr_info("cannon-vcu: HEVC IDR matched %u/%u bytes\n",
		pos - 88, au->size - 88);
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

static int hevc_fetch_init(void)
{
	int ret;

	if (!hevc_repeat || hevc_repeat > 30 || (!hevc_frame && hevc_repeat != 1))
		return -EINVAL;
	if (inter || live || hevc_probe || init_h264 || configure || encode || decode ||
	    m2m_decode || frames || uhd_clock || stock_clock || height != 240)
		return -EINVAL;
	vcore_uv = read_core_uv();
	if (vcore_uv < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	ret = pool_open();
	if (ret)
		return ret;
	if (hevc_frame)
		mv_size = SZ_2M;
	ret = dec_setup();
	if (ret) {
		pool_close();
		return ret;
	}
	for (unsigned int i = 0; i < hevc_repeat; i++) {
		if (read_core_uv() < DEC_OPP1_MIN_UV) {
			fetch_result = -EAGAIN;
			break;
		}
		if (i) {
			fetch_result = dec_rearm();
			if (fetch_result)
				break;
		}
		fetch_result = hevc_read_idr(&hevc_set[i % ARRAY_SIZE(hevc_set)]);
		if (fetch_result || !hevc_frame)
			break;
		if (memchr_inv(mv_cpu + SZ_1M + 122880, 0, SZ_1M - 122880) ||
		    memchr_inv(mv_cpu + SZ_64K, 0, SZ_256K - SZ_64K)) {
			fetch_result = -EOVERFLOW;
			break;
		}
		completed++;
		cond_resched();
	}
	if (hevc_frame)
		pr_info("cannon-vcu: HEVC verified %d/%u rc=%d\n",
			completed, hevc_repeat, fetch_result);
	return 0;
}
