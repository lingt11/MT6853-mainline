/* SPDX-License-Identifier: GPL-2.0-only */
static DEFINE_MUTEX(dip_lock);
static struct cannon_dip *provider, *stream;
static bool stream_nv12;

/* The GCE pulse targets a different block from the DIP register window. */
static bool dip_has_imgsys(struct cannon_dip *dip)
{
	struct of_phandle_args clk;
	struct resource res;
	bool valid;

	if (of_parse_phandle_with_args(dip->dev->of_node, "clocks",
					"#clock-cells", 0, &clk))
		return false;
	valid = clk.args_count == 1 && clk.args[0] == 2 &&
		of_device_is_compatible(clk.np, "mediatek,mt6853-imgsys1-gates") &&
		!of_address_to_resource(clk.np, 0, &res) &&
		res.start == 0x15020000 && resource_size(&res) == SZ_4K;
	of_node_put(clk.np);
	return valid;
}

/* configTpipeData copies these eight controls into CQ slot 49.
 * The last two words are tile masks, not DMA base addresses.
 */
static const u32 dip_tdr_control[] = {
	1, 0x54, 0x1001, 6, 0x1000c000, 6, BIT(0), BIT(3) | BIT(4),
};

static void dip_session_setup(struct cannon_dip *dip)
{
	static_assert(ARRAY_SIZE(dip_tdr_control) == ARRAY_SIZE(dip->cq->tdr));
	for (int i = 0; i < ARRAY_SIZE(dip_tdr_control); i++) {
		dip->tdr_saved[i] = readl(dip->base + 0x1060 + 4 * i);
		dip->cq->tdr[i] = cpu_to_le32(dip_tdr_control[i]);
	}
	if (use_crzo()) {
		for (int i = 0; i < ARRAY_SIZE(dip->wb_saved); i++) {
			void __iomem *reg = dip->base + CRZO_WB_BASE + 4 * i;

			dip->wb_saved[i] = readl(reg);
			writel(CRZO_WB_PAIR, reg);
		}
		dip->cq->tdr[2] = cpu_to_le32(CRZO_RGB1);
		dip->cq->tdr[4] = cpu_to_le32(CRZO_YUV1);
		dip->cq->tdr[5] = cpu_to_le32(CRZO_YUV2);
		dip->cq->tdr[6] = cpu_to_le32(BIT(0) | BIT(5));
		dip->cq->tdr[7] = 0;
	}
	for (int i = 0; i < ARRAY_SIZE(dip_pipe_groups); i++) {
		void __iomem *reg = dip->base + dip_pipe_groups[i].reg;

		dip->pipe_saved[i][0] = readl(reg);
		dip->pipe_saved[i][1] = readl(reg + 4);
		dip->pipe_saved[i][2] = readl(reg + 0x40);
	}
	dip->misc = readl(dip->base + DIP_MISC_SEL);
	dip->int_en = readl(dip->base + 0x10a0);
	for (int i = 0; i < ARRAY_SIZE(dip->dcm); i++) {
		void __iomem *reg = dip->base + 0x1110 + i * 4;

		dip->dcm[i] = readl(reg);
		/* DIP_ISP_PIPE::config clears DCM5[11] for uncompressed input
		 * (YUV_EN3.UFBCD_D1 disabled).
		 */
		if (i == 4)
			writel(U32_MAX & ~BIT(11), reg);
		else
			writel(i == 7 ? 1 : U32_MAX, reg);
	}
	/* Standalone P2, DCES disabled. CQ applies DCM3 at frame start. */
	dip->cq->dcm3 = cpu_to_le32(BIT(13));
	writel(BIT(31), dip->base + 0x10a0);
}

static void dip_session_put(struct cannon_dip *dip)
{
	int ret;

	if (dip->quarantined) {
		pm_runtime_put_noidle(dip->dev);
		return;
	}
	ret = pm_runtime_put_sync_suspend(dip->dev);
	if (ret < 0)
		dev_err(dip->dev, "DIP suspend failed (%d)\n", ret);
}

static void dip_session_release(struct cannon_dip *dip)
{
	if (!dip->quarantined && (!dip_idle(dip) ||
	    readl(dip->base + DIP_DMA_EN1) || readl(dip->base + DIP_DMA_EN2)))
		dip_quarantine(dip, -EBUSY);
	if (!dip->quarantined) {
		for (int i = ARRAY_SIZE(dip_tdr_control) - 1; i >= 0; i--)
			writel(dip->tdr_saved[i], dip->base + 0x1060 + 4 * i);
		for (int i = ARRAY_SIZE(dip_pipe_groups) - 1; i >= 0; i--) {
			void __iomem *reg = dip->base + dip_pipe_groups[i].reg;

			writel(dip->pipe_saved[i][2], reg + 0x40);
			writel(dip->pipe_saved[i][1], reg + 4);
			writel(dip->pipe_saved[i][0], reg);
		}
		if (use_crzo()) {
			for (int i = 0; i < ARRAY_SIZE(dip->wb_saved); i++)
				writel(dip->wb_saved[i], dip->base + CRZO_WB_BASE + 4 * i);
		}
		writel(dip->misc, dip->base + DIP_MISC_SEL);
		writel(dip->int_en, dip->base + 0x10a0);
		for (int i = ARRAY_SIZE(dip->dcm) - 1; i >= 0; i--)
			writel(dip->dcm[i], dip->base + 0x1110 + i * 4);
	}
	dip_session_put(dip);
	/* A software qualification failure invalidates this stream only.
	 * Re-qualify with fresh buffers after a complete power down. */
	if (dip->failed && !dip->quarantined && pm_runtime_suspended(dip->dev))
		dip->failed = false;
}

static int dip_process(struct cannon_dip *dip)
{
	int ret;

	if (dip->quarantined || !dip_idle(dip) || !dip_tiles_fit(dip) ||
	    readl(dip->base + DIP_DMA_EN1) || readl(dip->base + DIP_DMA_EN2))
		return -EBUSY;
	if (dip->raw.size != dip->layout.input_size + SZ_64K ||
	    dip->nv12.size != dip->layout.output_size + SZ_64K)
		return -EINVAL;
	if (use_crzo())
		memset(dip->nv12.cpu + dip->layout.uv_offset, 0x5a, SZ_64K);
	memset(dip->nv12.cpu + dip->layout.output_size, 0xad, SZ_64K);
	ret = dip_submit(dip, dip->phase);
	if (ret)
		return ret;
	if (!dip_idle(dip) || readl(dip->base + DIP_DMA_EN1) ||
	    readl(dip->base + DIP_DMA_EN2)) {
		dip_quarantine(dip, -EBUSY);
		return -EBUSY;
	}
	dma_rmb();
	if ((use_crzo() && memchr_inv(dip->nv12.cpu + dip->layout.uv_offset, 0x5a, SZ_64K)) ||
	    memchr_inv(dip->nv12.cpu + dip->layout.output_size, 0xad, SZ_64K)) {
		dip_quarantine(dip, -EOVERFLOW);
		return -EOVERFLOW;
	}
	return 0;
}

/* LARB9 monitor is shared. Only borrow an idle, unconfigured counter
 * for the synthetic frame, never for a sensor buffer. Do not clear it.
 */
static int monitor_port = -1;
module_param(monitor_port, int, 0400);
MODULE_PARM_DESC(monitor_port, "Synthetic frame LARB9 counters (-1 off, 0 IMGI, 8 CRZO, 9 IMG3O)");

#define DIP_MON_EN	0x400
#define DIP_MON_PORT	0x408
#define DIP_MON_CON	0x40c
#define DIP_MON_REQ	0x414
#define DIP_MON_BEAT	0x418
#define DIP_MON_BYTE	0x41c

static int dip_qualify_dma(struct cannon_dip *dip)
{
	void __iomem *larb = dip->larb;
	u32 req, beat, bytes;
	int ret;

	if (monitor_port != 0 && monitor_port != (use_crzo() ? 8 : 9))
		return dip_process(dip);
	if (readl(larb + DIP_MON_EN) || readl(larb + DIP_MON_PORT) ||
	    readl(larb + DIP_MON_CON)) {
		dev_warn(dip->dev, "LARB9 counters already configured, skipping monitor\n");
		return dip_process(dip);
	}

	writel(monitor_port, larb + DIP_MON_PORT);
	req = readl(larb + DIP_MON_REQ);
	beat = readl(larb + DIP_MON_BEAT);
	bytes = readl(larb + DIP_MON_BYTE);
	writel(1, larb + DIP_MON_EN);
	if (readl(larb + DIP_MON_EN) != 1 ||
	    readl(larb + DIP_MON_PORT) != monitor_port) {
		writel(0, larb + DIP_MON_EN);
		writel(0, larb + DIP_MON_PORT);
		dev_warn(dip->dev, "LARB9 monitor unavailable\n");
		return dip_process(dip);
	}

	ret = dip_process(dip);
	writel(0, larb + DIP_MON_EN);
	req = readl(larb + DIP_MON_REQ) - req;
	beat = readl(larb + DIP_MON_BEAT) - beat;
	bytes = readl(larb + DIP_MON_BYTE) - bytes;
	writel(0, larb + DIP_MON_PORT);
	if (readl(larb + DIP_MON_PORT) || readl(larb + DIP_MON_EN))
		dev_warn(dip->dev, "LARB9 monitor restore failed\n");
	dev_info(dip->dev, "LARB9 port %d requests=%u beats=%u bytes=%u\n",
		 monitor_port, req, beat, bytes);
	return ret;
}

/* Both halves must replace the sentinel, including their last chroma rows.
 * A neutral step on each tile distinguishes an actual image from a stale
 * completion event or a constant output from a disconnected pipeline.
 */
static int dip_check_output(struct cannon_dip *dip)
{
	u8 *raw = dip->raw.cpu, *out = dip->nv12.cpu;
	int ret;
	const struct dip_plane *src = &dip->layout.plane[0];
	const u32 step = CRZO_WIDTH * 5 / 4;
	const u32 advance = use_crzo() ? src->pitch : step;

	if (src->pitch < src->row_bytes || src->row_bytes % step ||
	    (!use_crzo() && src->pitch != src->row_bytes) ||
	    src->pitch * src->rows != dip->layout.input_size)
		return -EINVAL;
	for (u32 off = 0; off < dip->layout.input_size; off += advance) {
		memset(raw + off, 0, step / 2);
		memset(raw + off + step / 2, 255, advance - step / 2);
	}
	memset(raw + dip->layout.input_size, 0xad, SZ_64K);
	memset(out, 0x5a, dip->layout.output_size);
	ret = dip_qualify_dma(dip);
	if (ret == -ETIMEDOUT && dip->quarantined && !dip->stalled) {
		size_t y = dip->layout.uv_offset;

		/* Snapshot only the synthetic coherent buffers. A timeout
		 * never authorizes reuse, even if the guard is intact.
		 */
		dma_rmb();
		dev_err(dip->dev, "synthetic writes Y=%d UV=%d guard=%d\n",
			!!memchr_inv(out, 0x5a, y),
			!!memchr_inv(out + y, 0x5a, dip->layout.output_size - y),
			!!memchr_inv(out + dip->layout.output_size, 0xad, SZ_64K));
	}
	if (ret)
		return ret;
	if (memchr_inv(raw + dip->layout.input_size, 0xad, SZ_64K)) {
		dip_quarantine(dip, -EOVERFLOW);
		return -EOVERFLOW;
	}
	for (u32 off = 0; off < dip->layout.input_size; off += advance) {
		if (memchr_inv(raw + off, 0, step / 2) ||
		    memchr_inv(raw + off + step / 2, 255, advance - step / 2)) {
			dip_quarantine(dip, -EIO);
			return -EIO;
		}
	}
	if (use_crzo()) {
		u8 low = 255, high = 0, cmin = 255, cmax = 0;
		bool valid = true;

		if (memchr_inv(out + dip->layout.uv_offset, 0x5a, dip->layout.output_size - dip->layout.uv_offset)) {
			dip_quarantine(dip, -EOVERFLOW);
			return -EOVERFLOW;
		}
		for (int y = 0; y < src->rows; y++) {
			u8 *row = out + y * CRZO_PITCH;
			u32 left = 0, right = 0;

			for (int x = 0; x < CRZO_PITCH; x += 2) {
				low = min(low, row[x]);
				high = max(high, row[x]);
				cmin = min(cmin, row[x + 1]);
				cmax = max(cmax, row[x + 1]);
				if (x < CRZO_PITCH / 2)
					left += row[x];
				else
					right += row[x];
			}
			if (right < left + 48 * (CRZO_WIDTH / 2))
				valid = false;
		}
		dev_info(dip->dev, "CRZO Y=%u..%u UV=%u..%u\n", low, high, cmin, cmax);
		return valid ? 0 : -ENODATA;
	}
	for (int x = 0; x < 1280; x += 640) {
		for (int y = 0; y < 720; y++) {
			u8 *row = out + 1280 * y + x;

			if (row[480] < row[160] + 48)
				return -ENODATA;
		}
		for (int y = 0; y < 360; y++) {
			u8 *uv = out + dip->layout.uv_offset + 1280 * y + x;

			if (uv[160] == 0x5a && uv[161] == 0x5a)
				return -ENODATA;
		}
	}
	return 0;
}

static int dip_open_stream(bool rear, bool nv12, bool uhd)
{
	struct cannon_dip *dip;
	int ret = -ENODEV;

	mutex_lock(&dip_lock);
	dip = provider;
	if (!dip || stream || dip->quarantined || dip->failed)
		goto out;
	/* The active layout owns its DMA mappings. Never resize them
	 * while runtime PM has an outstanding user. */
	if (!pm_runtime_suspended(dip->dev))
		goto out;
	dip->layout.plane[0].rows = dip->layout.plane[1].rows = uhd ? 2160 : 720;
	dip->layout.plane[0].pitch = uhd ? CRZO_WIDTH * 5 / 4 : 1600;
	dip->layout.input_size = dip->layout.plane[0].pitch * dip->layout.plane[0].rows;
	dip->layout.uv_offset = CRZO_PITCH * dip->layout.plane[1].rows;
	dip->layout.output_size = dip->layout.uv_offset +
		dip->layout.plane[2].pitch * dip->layout.plane[2].rows;
	ret = pm_runtime_resume_and_get(dip->dev);
	if (ret < 0)
		goto out;
	if (dip->quarantined) {
		pm_runtime_put_noidle(dip->dev);
		ret = -EIO;
		goto out;
	}
	if (readl(dip->base + 0x1060)) {
		dip_session_put(dip);
		ret = -EBUSY;
		goto out;
	}
	/* GRBG rear, GBRG front. */
	dip->phase = rear ? 2 : 1;
	dip_session_setup(dip);
	dip_signals(dip, true);
	crzo_pack((void *)dip->tiles, dip->phase, dip->layout.plane[0].rows);
	ret = dip_check_output(dip);
	if (ret) {
		dev_err(dip->dev, "DIP frame qualification failed: %d\n", ret);
		dip->failed = true;
		dip_session_release(dip);
	} else {
		stream_nv12 = nv12;
		stream = dip;
	}
out:
	mutex_unlock(&dip_lock);
	return ret;
}

#include "dip-hd.h"

static void dip_end(void)
{
	mutex_lock(&dip_lock);
	if (stream) {
		dip_session_release(stream);
		stream = NULL;
	}
	mutex_unlock(&dip_lock);
}

static int dip_begin(bool rear, bool nv12)
{
	return dip_open_stream(rear, nv12, false);
}

static int dip_begin_uhd(bool rear, bool nv12)
{
	return rear ? dip_open_stream(true, nv12, true) : -EINVAL;
}

const struct cannon_dip_ops cannon_dip_uhd = {
	.nv12 = dip_nv12,
	.begin = dip_begin_uhd,
	.convert = dip_convert,
	.end = dip_end,
};
EXPORT_SYMBOL_GPL(cannon_dip_uhd);

const struct cannon_dip_ops cannon_dip_hd = {
	.begin = dip_begin,
	.convert = dip_convert,
	.end = dip_end,
};
EXPORT_SYMBOL_GPL(cannon_dip_hd);
