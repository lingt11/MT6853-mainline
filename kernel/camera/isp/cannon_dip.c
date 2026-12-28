// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 DIP1 power and DMA FIFO controller. GCE plane configuration. */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/iommu.h>
#include <linux/scatterlist.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include "dip-layout.h"
#include "dip-tile.h"
#include "dip-gce.h"
#include "dip-cq.h"
#include "dip-camera.h"

#define DIP_TDRI_BASE	0x004
#define DIP_START	0x1000
#define DIP_DMA_EN1	0x1024
#define DIP_DMA_EN2	0x1028
#define DIP_MISC_SEL	0x1058
#define DIP_CQ0_BASE	0x1208
#define LARB_PORT(n)	(0x380 + (n) * 4)
#define LARB_BANK	GENMASK(15, 8)
#define LARB_MMU	BIT(0)

#include "dip-crzo.h"
#include "dip-job.h"

/* The DIP1 master only owns these LARB9 clients. */
static const u8 dip_ports[] = { 0, 1, 2, 3, 8, 9 };

/* MT6853 IMGI and IMG3O Y/CbCr FIFO controls and DIP_INIT_ARY
 * thread 0 defaults. The first thread has a different register spacing. Never write buffer
 * addresses, CQ descriptors, interrupt status or the trigger here. */
static const struct {
	u16 offset;
	u32 value;
} dip_setup[] = {
	{ 0x1210, DIP_CQ_BYTES }, { 0x1204, 0x11 },
	{ 0x218, 0x80000100 }, { 0x21c, 0x01000100 }, { 0x220, 0x00ab008b },
	{ 0x8a8, 0x80000080 }, { 0x8ac, 0x00800080 }, { 0x8b0, 0x00550045 },
	{ 0x918, 0x80000040 }, { 0x91c, 0x00400040 }, { 0x920, 0x002b0023 },
};

static u16 dip_setup_offset(int i)
{
	u16 offset = dip_setup[i].offset;

	/* CRZO uses the same FIFO depth and thresholds as IMG3O. */
	if (use_crzo() && offset >= DIP_IMG3O + 0x18 && offset <= DIP_IMG3O + 0x20)
		return DIP_CRZO + (offset - DIP_IMG3O);
	return offset;
}

/* Untuned P2 defaults from the MT6853 DM_D1 and CCM_D1 setup paths.
 * Keep the pipeline and both DMA enable banks untouched.
 */
static const u32 dm_d1[] = {
	0x0002f004, 0x1430053f, 0x00500500, 0x052a30dc,
	0x02a9124f, 0x0039b4a0, 0x0a529400, 0x81028000,
	0x00000050, 0x84210000, 0x46ff1eff, 0x001eff55,
	0x00942064, 0, 0x0000000f, 0x000000ff,
	0x00000008, 0x00000019, 0x00000035, 0,
	0, 0x00000035, 0x00000010,
};

static const u32 ccm_d1[] = {
	0x00000200, 0, 0x02000000, 0, 0, 0x00000200,
	0x00000009, 0x0fdf0020, 0x1ce729ce,
};

/* GGM_D1 uses three equal 10-bit channels with progressively wider
 * input intervals. The last four entries share the same endpoint.
 */
#define DIP_GGM_ENTRIES 192
static u32 dip_gamma(unsigned int i)
{
	u32 level;

	if (i < 64)
		level = i * 2;
	else if (i < 96)
		level = 128 + (i - 64) * 4;
	else
		level = min(256U + (i - 96) * 8, 992U);

	return level | level << 10 | level << 20;
}

/* MT6853 reads back bit 28 of the generic 0x100307ff preset as zero. */
static const u32 ggm_ctrl[] = { 0x000307ff, 0 };

/* G2CX_D1 and G2C_D1 signed 11-bit coefficients, scale 512. */
static const u32 g2c_d1[] = {
	0x012d0099, 0x003a, 0x075607aa, 0x0100, 0x072a0100, 0x07d6,
};

/* C42_D1 and C42_D2, enabled path before the per-tile edge override. */
static const u32 c42_ctrl[] = { 1, 15 };

struct dip_reg {
	u32 offset;
	u32 saved;
	u32 value;
};

/* configOutDmaPort (format 0x1000) supplies 10 to DIP_DMA::config
 * for both IMG3O planes. Preserve unrelated implementation bits.
 */
static __le32 dip_img3_ctl(u32 value)
{
	u32 mask = GENMASK(20, 16) | BIT(12) | GENMASK(9, 8) |
		   BIT(4) | GENMASK(1, 0);

	return cpu_to_le32((value & ~mask) | (10U << 16));
}

/* IMGI, IMG3O and IMG3BO each have a base and a byte offset.
 * Tile offsets are relative to these plane bases.
 */
static const u8 dip_fields[] = { 0, 4, DIP_XSIZE, DIP_YSIZE, DIP_STRIDE };

struct dip_buffer {
	void *cpu;
	dma_addr_t dma;
	size_t size;
};

/* Bit positions from the MT6853 DIPCTL register comparator. UNP has no
 * separate payload in setUNP_D1. DMA gates stay closed.
 */
static const struct {
	u16 offset;
	u32 mask, value;
} dip_path[] = {
	/* DIP_DMA::config clears these reset bits for linear surfaces. */
	{ 0x4000, U32_MAX, 0 },
	{ 0x4004, BIT(8), 0 },
	{ 0x7980, BIT(4), 0 },
	{ 0x79c0, BIT(4), 0 },
	{ 0x8b4, U32_MAX, 0 },
	{ 0x924, U32_MAX, 0 },
	{ 0x1010, BIT(12) | BIT(9) | BIT(0), BIT(12) | BIT(0) }, /* DM, UNP */
	{ 0x1014, BIT(1) | BIT(2), BIT(1) | BIT(2) }, /* CCM, GGM */
	{ 0x1018, BIT(28) | BIT(14) | BIT(15) | BIT(1),
		  BIT(28) | BIT(14) | BIT(15) }, /* CRP, G2C, C42_D2 */
	{ 0x101c, BIT(1) | BIT(2), BIT(1) | BIT(2) }, /* CRSP, PLNW1 */
	{ 0x1040, U32_MAX, 0x2000 }, /* configPipe, normal RAW to IMG3O */
	{ 0x1044, U32_MAX, 0x500 },
	{ 0x1050, GENMASK(4, 0), 9 }, /* IMGI */
	{ 0x1054, GENMASK(16, 12) | GENMASK(4, 0), (3 << 12) | 9 }, /* IMG3O */
};

struct dip_handshake {
	u32 req, ready;
};

struct cannon_dip {
	struct dip_handshake idle_signals[7];
	u32 wb_saved[2];
	u8 *strip_cache;
	u32 pipe_saved[ARRAY_SIZE(dip_pipe_groups)][3];
	struct device *dev;
	struct dip_queue queue;
	struct cmdq_pkt packet;
	struct cmdq_client *stalled;
	bool quarantined, failed, camsv;
	u32 camera_pitch, camera_offset;
	u32 misc, phase, dcm[8], int_en, tdr_saved[8];
	void __iomem *base;
	void __iomem *larb;
	struct clk *clk;
	struct dip_layout layout;
	struct dip_buffer raw;
	struct dip_buffer nv12, back, cam2;
	struct dip_tile *tiles;
	dma_addr_t tdri;
	struct dip_cq *cq;
	dma_addr_t cq_dma;
	struct dip_reg regs[ARRAY_SIZE(((struct dip_cq *)0)->crsp) +
			    ARRAY_SIZE(((struct dip_cq *)0)->crop) +
			    ARRAY_SIZE(dip_path) + ARRAY_SIZE(c42_ctrl) +
			    DIP_GGM_ENTRIES + ARRAY_SIZE(ggm_ctrl) + ARRAY_SIZE(g2c_d1) +
			    ARRAY_SIZE(dm_d1) + ARRAY_SIZE(ccm_d1) +
			    ARRAY_SIZE(dip_fields) * ARRAY_SIZE(((struct dip_layout *)0)->plane)];
	u32 saved[ARRAY_SIZE(dip_setup)];
};

static void dip_free_buffer(struct cannon_dip *dip, struct dip_buffer *buf)
{
	if (buf->cpu)
		dmam_free_coherent(dip->dev, buf->size, buf->cpu, buf->dma);
	*buf = (struct dip_buffer){};
}

/* Check the whole coherent allocation, including the guard, once at
 * allocation time. LARB traffic alone cannot identify the backing pages.
 */
static int dip_check_mapping(struct device *dev, const struct dip_buffer *buf)
{
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct sg_page_iter iter;
	struct sg_table table;
	size_t off = 0;
	int ret;

	if (!domain || !IS_ALIGNED(buf->dma, PAGE_SIZE))
		return -EINVAL;
	ret = dma_get_sgtable(dev, &table, buf->cpu, buf->dma, buf->size);
	if (ret)
		return ret;

	for_each_sgtable_page(&table, &iter, 0) {
		if (off >= buf->size ||
		    iommu_iova_to_phys(domain, buf->dma + off) !=
		    page_to_phys(sg_page_iter_page(&iter))) {
			ret = -EFAULT;
			break;
		}
		off += PAGE_SIZE;
	}
	sg_free_table(&table);
	return off < buf->size ? -EFAULT : ret;
}

static int dip_alloc_buffer(struct cannon_dip *dip, struct dip_buffer *buf, size_t size)
{
	int ret;

	if (buf->cpu)
		return -EBUSY;
	/* Reserve a trailing overrun detector outside the visible planes. */
	size += SZ_64K;
	buf->size = size;
	buf->cpu = dmam_alloc_coherent(dip->dev, size, &buf->dma, GFP_KERNEL);
	if (!buf->cpu)
		return -ENOMEM;
	if (!buf->dma || !IS_ALIGNED(buf->dma, 16) || buf->dma > U32_MAX - (size - 1)) {
		dip_free_buffer(dip, buf);
		return -ERANGE;
	}
	ret = dip_check_mapping(dip->dev, buf);
	if (ret)
		dip_free_buffer(dip, buf);
	return ret;
}

/* Validate both rows and the last accessed byte of each tile. An
 * in-range IOVA alone would allow UV writes to land in the Y plane.
 */
static bool dip_span_ok(u32 offset, u32 size, u32 pitch, u32 capacity)
{
	u32 bytes = (size & 0xffff) + 1;
	u32 rows = (size >> 16) + 1;

	return offset < pitch && bytes <= pitch - offset &&
	       (u64)(rows - 1) * pitch + offset + bytes <= capacity;
}

static bool dip_tiles_fit(struct cannon_dip *dip)
{
	const struct dip_layout *l = &dip->layout;

	if (use_crzo()) {
		const struct dip_crzo_tile *t = (void *)dip->tiles;

		return l->plane[1].rows * CRZO_PITCH == l->uv_offset && l->uv_offset < l->output_size &&
		       dip_span_ok(le32_to_cpu(t->raw_offset), le32_to_cpu(t->raw_size),
				   dip->camsv ? dip->camera_pitch : l->plane[0].pitch,
				   dip->camsv ? dip->camera_pitch * l->plane[0].rows : l->input_size) &&
		       dip_span_ok(le32_to_cpu(t->out_offset), le32_to_cpu(t->out_size),
				   l->plane[1].pitch, l->uv_offset);
	}
	if (l->uv_offset >= l->output_size || !IS_ALIGNED(l->uv_offset, 16))
		return false;
	for (int i = 0; i < 2; i++) {
		const struct dip_tile *t = &dip->tiles[i];

		if (!dip_span_ok(le32_to_cpu(t->raw_offset), le32_to_cpu(t->raw_size),
				 l->plane[0].pitch, l->input_size) ||
		    !dip_span_ok(le32_to_cpu(t->y.offset), le32_to_cpu(t->y.size),
				 l->plane[1].pitch, l->uv_offset) ||
		    !dip_span_ok(le32_to_cpu(t->uv.offset), le32_to_cpu(t->uv.size),
				 l->plane[2].pitch, l->output_size - l->uv_offset))
			return false;
	}
	return true;
}

static void dip_done(struct mbox_client *cl, void *data)
{
	struct cannon_dip *dip = dev_get_drvdata(cl->dev);
	struct cmdq_cb_data *cb = data;

	dip->queue.status = cb->sta;
	complete(&dip->queue.done);
}

static int dip_restore_layout(struct cannon_dip *dip)
{
	for (int i = ARRAY_SIZE(dip->regs) - 1; i >= 0; i--)
		writel(dip->regs[i].saved, dip->base + dip->regs[i].offset);
	for (int i = 0; i < ARRAY_SIZE(dip->regs); i++)
		if (readl(dip->base + dip->regs[i].offset) != dip->regs[i].saved)
			return -EIO;
	return 0;
}

static void dip_quarantine(struct cannon_dip *dip, int err);

/* Seven pairs of live status words. Skip the reserved 0x116c and
 * leave all debug selectors untouched, even after a stalled START.
 */
static void dip_signals(struct cannon_dip *dip, bool baseline)
{
	for (int i = 0; i < ARRAY_SIZE(dip->idle_signals); i++) {
		struct dip_handshake *idle = &dip->idle_signals[i];
		u32 req = readl(dip->base + 0x1150 + i * 4);
		u32 ready = readl(dip->base + 0x1170 + i * 4);

		if (baseline) {
			idle->req = req;
			idle->ready = ready;
		} else {
			dev_err(dip->dev, "bank%d req=%x->%x ready=%x->%x blocked=%x\n",
				i, idle->req, req, idle->ready, ready, req & ~ready);
		}
	}
}

/* Phase -1 stages configuration only. Image jobs also wait for DIP events. */
static int dip_submit(struct cannon_dip *dip, int phase)
{
	struct dip_queue *q = &dip->queue;
	struct cmdq_client *cl;
	struct cmdq_pkt *pkt = &dip->packet;
	struct device *gce;
	u32 addr;
	int ret;

	if (dip->quarantined)
		return -EIO;
	if (phase < -1 || phase > 3)
		return -EINVAL;
	/* onConfigTile converts the running TDR word count to bytes.
	 * The second tile follows immediately, without 16-byte padding.
	 */
	addr = lower_32_bits(dip->tdri);
	cl = cmdq_mbox_create(dip->dev, 0);
	if (IS_ERR(cl))
		return PTR_ERR(cl);
	gce = cl->chan->mbox->dev;
	ret = pm_runtime_resume_and_get(gce);
	if (ret < 0)
		goto release;
	cl->client.rx_callback = dip_done;
	reinit_completion(&q->done);
	/* Reserve room for both tile launches, masked writes, waits and EOC. */
	memset(pkt, 0, sizeof(*pkt));
	ret = cmdq_pkt_create(cl, pkt, PAGE_ALIGN((ARRAY_SIZE(dip->regs) + 40) *
						   2 * CMDQ_INST_SIZE));
	if (ret)
		goto put;
	dma_sync_single_for_cpu(gce, pkt->pa_base, pkt->buf_size, DMA_TO_DEVICE);
	for (int i = 0; i < ARRAY_SIZE(dip->regs); i++) {
		u32 pa = 0x15021000 + dip->regs[i].offset;

		ret = cmdq_pkt_write_pa(pkt, CMDQ_SUBSYS_INVALID, pa,
					lower_16_bits(pa), dip->regs[i].value);
		if (ret)
			goto destroy;
	}
	ret = dip_write(pkt, DIP_TDRI_BASE, addr);
	if (!ret)
		ret = dip_write(pkt, DIP_CQ0_BASE, lower_32_bits(dip->cq_dma));
	if (!ret && phase >= 0) {
		ret = dip_append_job(pkt, addr, phase);
		if (!use_crzo())
			addr += sizeof(*dip->tiles);
	}
	if (!ret)
		ret = cmdq_pkt_eoc(pkt);
	if (!ret)
		ret = cmdq_pkt_jump_rel(pkt, CMDQ_INST_SIZE, pkt->priv.shift_pa);
	if (ret)
		goto destroy;
	dma_sync_single_for_device(gce, pkt->pa_base, pkt->buf_size, DMA_TO_DEVICE);
	dma_wmb();
	ret = mbox_send_message(cl->chan, pkt);
	if (ret < 0)
		goto destroy;
	mbox_client_txdone(cl->chan, 0);
	if (wait_for_completion_timeout(&q->done, HZ)) {
		ret = q->status;
	} else {
		/* Cancel a pending GCE wait before the channel shutdown.
		 * This cannot abort a running DIP image transfer.
		 */
		ret = mbox_flush(cl->chan, 10000);
		dev_err(dip->dev, "GCE timeout, flush returned %d\n", ret);
		if (ret) {
			/* A live thread may still fetch instructions and
			 * issue a callback. Keep both devices powered.
			 */
			dip->stalled = cl;
			dip_quarantine(dip, ret);
			return ret;
		}
		if (phase >= 0) {
			void __iomem *base = dip->base;

			dev_err(dip->dev, "START=%x TDRI=%x DMA=%x/%x LARB=%x\n",
				readl(base + DIP_START), readl(base + DIP_TDRI_BASE),
				readl(base + DIP_DMA_EN1), readl(base + DIP_DMA_EN2),
				readl(dip->larb));
			dev_err(dip->dev, "INT=%x/%x/%x CQ=%x/%x/%x TDR=%x/%x XSIZE=%x/%x/%x\n",
				readl(base + 0x10a8), readl(base + 0x10b8),
				readl(base + 0x10c8), readl(base + 0x10d8),
				readl(base + 0x10e8), readl(base + 0x10f8),
				readl(base + 0x1060), readl(base + 0x1064),
				readl(base + DIP_IMGI + DIP_XSIZE),
				readl(base + dip->layout.plane[1].reg + DIP_XSIZE),
				readl(base + DIP_IMG3BO + DIP_XSIZE));
			dip_signals(dip, false);
		}
		ret = -ETIMEDOUT;
	}
	if (!ret && (readl(dip->base + DIP_TDRI_BASE) != addr ||
		     readl(dip->base + DIP_CQ0_BASE) != lower_32_bits(dip->cq_dma)))
		ret = -EIO;
	if (phase >= 0 && ret)
		dip_quarantine(dip, ret);
destroy:
	/* Stop the channel before releasing the instruction mapping. */
	mbox_free_channel(cl->chan);
	cmdq_pkt_destroy(cl, pkt);
	kfree(cl);
	pm_runtime_put_sync_suspend(gce);
	return ret;
put:
	pm_runtime_put_sync_suspend(gce);
release:
	cmdq_mbox_destroy(cl);
	return ret;
}

/* START may clear before the final writes drain through LARB9.
 * A busy return leaves runtime PM active and the register image intact.
 * This checks quiescence only, not successful frame completion.
 */
static bool dip_idle(struct cannon_dip *dip)
{
	u32 busy;

	/* START and LARB9 may settle in different cycles after CQ completion. */
	return !readl_poll_timeout(dip->base + DIP_START, busy,
				   !busy && !readl(dip->larb), 20, 20000) &&
	       !readl(dip->base + DIP_START) && !readl(dip->larb);
}

/* Runtime PM serializes this transition. Keep the binding alive: a
 * failing probe would otherwise tear down all four devres DMA mappings.
 * No path can clear this latch without a hardware reset.
 */
static void dip_quarantine(struct cannon_dip *dip, int err)
{
	if (dip->quarantined)
		return;
	dip->quarantined = true;
	__module_get(THIS_MODULE);
	pm_runtime_get_noresume(dip->dev);
	dev_crit(dip->dev, "DIP unsafe to release (%d), retaining mappings until reboot\n",
		 err);
}

static int dip_unstage(struct cannon_dip *dip)
{
	int ret;

	if (dip->quarantined)
		return -EIO;
	if (!dip_idle(dip) || readl(dip->base + DIP_DMA_EN1) ||
	    readl(dip->base + DIP_DMA_EN2)) {
		dip_quarantine(dip, -EBUSY);
		return -EBUSY;
	}
	writel(0, dip->base + DIP_CQ0_BASE);
	writel(0, dip->base + DIP_TDRI_BASE);
	/* Always restore plane addresses, even if a descriptor base sticks. */
	ret = dip_restore_layout(dip);
	if (readl(dip->base + DIP_CQ0_BASE) || readl(dip->base + DIP_TDRI_BASE))
		ret = -EIO;
	if (ret)
		dip_quarantine(dip, ret);
	return ret;
}

static int dip_apply_layout(struct cannon_dip *dip)
{
	struct dip_reg *reg = dip->regs;
	const u32 bases[] = { lower_32_bits(dip->raw.dma),
			      lower_32_bits(dip->nv12.dma),
			      lower_32_bits(dip->nv12.dma + dip->layout.uv_offset) };
	u32 misc = readl(dip->base + DIP_MISC_SEL);
	int ret;

	/* Both tiles must be complete before the base register is programmed. */
	if (use_crzo()) {
		crzo_pack((void *)dip->tiles, 2, dip->layout.plane[0].rows);
		ret = 0;
	} else {
		ret = dip_pack_tiles(dip->tiles, &dip->layout, misc & GENMASK(1, 0));
	}
	if (ret)
		return ret;

	if (!dip_tiles_fit(dip))
		return -ERANGE;
	for (int i = 0; i < ARRAY_SIZE(dip->layout.plane); i++) {
		const struct dip_plane *plane = &dip->layout.plane[i];
		const u32 value[] = { bases[i], 0, plane->row_bytes - 1,
				      plane->rows - 1, plane->pitch };

		for (int j = 0; j < ARRAY_SIZE(dip_fields); j++, reg++) {
			reg->offset = plane->reg + dip_fields[j];
			reg->saved = readl(dip->base + reg->offset);
			reg->value = value[j];
			if (dip_fields[j] >= DIP_XSIZE)
				reg->value |= reg->saved & ~DIP_FIELD;
			if (dip_fields[j] == DIP_STRIDE)
				reg->value &= ~GENMASK(27, 26);
		}
	}
	static_assert(ARRAY_SIZE(dip_fields) == 5);
	for (int i = 0; i < ARRAY_SIZE(dip->cq->planes); i++) {
		struct dip_cq_plane *plane = &dip->cq->planes[i];
		const struct dip_reg *r = &dip->regs[i * ARRAY_SIZE(dip_fields)];

		plane->offset = 0;
		plane->reserved = 0;
		plane->xsize = cpu_to_le32(r[2].value);
		plane->ysize = cpu_to_le32(r[3].value);
		plane->stride = cpu_to_le32(r[4].value);
	}
	/* Idle staging only. Session setup populates slot 49 before START. */
	dip->cq->tdr[0] = 0;
	for (int i = 1; i < ARRAY_SIZE(dip->cq->tdr); i++)
		dip->cq->tdr[i] = cpu_to_le32(readl(dip->base + 0x1060 + i * 4));
	for (int i = 0; i < ARRAY_SIZE(dip_path); i++, reg++) {
		reg->offset = dip_path[i].offset;
		if (use_crzo() && reg->offset == DIP_IMG3O + 0x24)
			reg->offset = DIP_CRZO + 0x24;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = (reg->saved & ~dip_path[i].mask) | dip_path[i].value;
		if (use_crzo()) {
			switch (reg->offset) {
			case 0x1010:
				reg->value = CRZO_RGB1;
				break;
			case 0x1018:
				reg->value = CRZO_YUV1;
				break;
			case 0x101c:
				reg->value = CRZO_YUV2;
				break;
			case 0x1044:
				reg->value = (reg->value & ~GENMASK(5, 4)) | CRZO_MUX_YNR;
				break;
			case 0x1054:
				reg->value = 9;
				break;
			}
		}
	}
	dip->cq->imgi_ext = cpu_to_le32(readl(dip->base + 0x10));
	dip->cq->dma_ext2 = cpu_to_le32(readl(dip->base + 0x1c));
	dip->cq->dcm3 = cpu_to_le32(readl(dip->base + 0x1118));
	dip->cq->origin = 0;
	dip->cq->imgi_ctl[0] = 0;
	dip->cq->imgi_ctl[1] = cpu_to_le32(readl(dip->base + 0x4004) & ~BIT(8));
	dip->cq->y_ctl = dip_img3_ctl(readl(dip->base + 0x7980));
	dip->cq->uv_ctl = dip_img3_ctl(readl(dip->base + 0x79c0));
	for (int i = 0; i < ARRAY_SIZE(dm_d1); i++, reg++) {
		reg->offset = 0x25c0 + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = dm_d1[i];
		/* The generic 0x418/0x410 presets read back as 8/16 on
		 * Cannon. Keep unrelated bits from the powered-up block.
		 */
		if (reg->offset == 0x2600)
			reg->value |= reg->saved & ~GENMASK(3, 0);
		if (reg->offset == 0x2618)
			reg->value |= reg->saved & ~GENMASK(9, 0);
		if (reg->offset == 0x25f4)
			reg->value = (misc & BIT(2)) << 8;
		dip->cq->dm[i] = cpu_to_le32(reg->value);
	}
	/* Slot 65 spans 26 words but the untuned path defines only 23.
	 * Preserve the remaining powered-up words for each new session.
	 */
	for (int i = ARRAY_SIZE(dm_d1); i < ARRAY_SIZE(dip->cq->dm); i++)
		dip->cq->dm[i] = cpu_to_le32(readl(dip->base + 0x25c0 + i * 4));
	for (int i = 0; i < ARRAY_SIZE(ccm_d1); i++, reg++) {
		reg->offset = 0x3040 + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = use_crzo() ? crzo_ccm[i] : ccm_d1[i];
		dip->cq->ccm[i] = cpu_to_le32(reg->value);
	}
	for (int i = 0; i < DIP_GGM_ENTRIES + ARRAY_SIZE(ggm_ctrl); i++, reg++) {
		reg->offset = 0x30c0 + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = i < DIP_GGM_ENTRIES ? dip_gamma(i) :
			     ggm_ctrl[i - DIP_GGM_ENTRIES];
		dip->cq->ggm[i] = cpu_to_le32(reg->value);
	}
	for (int i = 0; i < ARRAY_SIZE(g2c_d1); i++, reg++) {
		reg->offset = (use_crzo() ? 0x4180 : 0x6180) + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = g2c_d1[i];
		dip->cq->g2c[i] = cpu_to_le32(reg->value);
	}
	for (int i = 0; i < ARRAY_SIZE(c42_ctrl); i++, reg++) {
		reg->offset = (use_crzo() ? 0x41c0 : 0x61c0) + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = c42_ctrl[i];
		dip->cq->c42[i] = cpu_to_le32(reg->value);
	}
	/* setCRSP_D1 and setCRP_D1 use the full output dimensions.
	 * Per-tile inclusive ends override these in the TDR stream.
	 */
	{
		u32 w = dip->layout.plane[1].row_bytes, h = dip->layout.plane[1].rows;
		const u32 values[] = { BIT(31) | BIT(1), w | (h << 16), 0x01040004,
				       (w - 1) << 16, (h - 1) << 16 };
		const u32 masks[] = { BIT(31) | 3, U32_MAX, 0x03070307, U32_MAX, U32_MAX };

		static_assert(ARRAY_SIZE(values) == ARRAY_SIZE(dip->cq->crsp));
		for (int i = 0; i < ARRAY_SIZE(values); i++, reg++) {
			reg->offset = 0x7680 + 4 * i;
			reg->saved = readl(dip->base + reg->offset);
			reg->value = (reg->saved & ~masks[i]) | values[i];
			dip->cq->crsp[i] = cpu_to_le32(reg->value);
		}
		for (int i = 0; i < ARRAY_SIZE(dip->cq->crop); i++, reg++) {
			reg->offset = 0x7a80 + 4 * i;
			reg->saved = readl(dip->base + reg->offset);
			reg->value = values[3 + i];
			dip->cq->crop[i] = cpu_to_le32(reg->value);
		}
	}
	ret = dip_submit(dip, -1);
	if (ret)
		goto restore;
	for (int i = 0; i < ARRAY_SIZE(dip->regs); i++) {
		u32 val;

		reg = &dip->regs[i];
		val = readl(dip->base + reg->offset);
		if (val != reg->value) {
			dev_err(dip->dev, "DIP %#x read %#x expected %#x saved %#x\n",
				reg->offset, val, reg->value, reg->saved);
			ret = -EIO;
		}
	}
	if (!ret)
		return 0;
restore:
	if (dip_unstage(dip))
		dev_err(dip->dev, "DIP register restore failed\n");
	return ret;
}

static void dip_restore(struct cannon_dip *dip)
{
	for (int i = ARRAY_SIZE(dip_setup) - 1; i >= 0; i--)
		writel(dip->saved[i], dip->base + dip_setup_offset(i));
	readl(dip->base + dip_setup[0].offset);
}

/* mtk_iommu creates a runtime PM supplier link to LARB9. */
static int dip_resume(struct device *dev)
{
	struct cannon_dip *dip = dev_get_drvdata(dev);
	int ret;

	if (dip->quarantined)
		return -EIO;
	for (int i = 0; i < ARRAY_SIZE(dip_ports); i++) {
		u32 port = readl(dip->larb + LARB_PORT(dip_ports[i]));

		if ((port & (LARB_BANK | LARB_MMU)) != LARB_MMU)
			return -EIO;
	}
	ret = clk_prepare_enable(dip->clk);
	if (ret)
		return ret;
	if (!dip_idle(dip) || readl(dip->base + DIP_TDRI_BASE) ||
	    readl(dip->base + DIP_CQ0_BASE) ||
	    readl(dip->base + DIP_DMA_EN1) || readl(dip->base + DIP_DMA_EN2)) {
		ret = -EBUSY;
		goto off;
	}
	for (int i = 0; i < ARRAY_SIZE(dip_setup); i++)
		dip->saved[i] = readl(dip->base + dip_setup_offset(i));
	for (int i = 0; i < ARRAY_SIZE(dip_setup); i++) {
		void __iomem *reg = dip->base + dip_setup_offset(i);

		writel(dip_setup[i].value, reg);
		if (readl(reg) != dip_setup[i].value) {
			dip_restore(dip);
			ret = -EIO;
			goto off;
		}
	}
	ret = dip_alloc_buffer(dip, &dip->raw, dip->layout.input_size);
	if (ret)
		goto restore;
	ret = dip_alloc_buffer(dip, &dip->nv12, dip->layout.output_size);
	if (ret)
		goto free_raw;
	ret = dip_apply_layout(dip);
	/* On a latched fault PM must reflect the still powered device. */
	if (!ret || dip->quarantined)
		return 0;
	dip_free_buffer(dip, &dip->nv12);
free_raw:
	dip_free_buffer(dip, &dip->raw);
restore:
	dip_restore(dip);
off:
	clk_disable_unprepare(dip->clk);
	return ret;
}

static int dip_suspend(struct device *dev)
{
	struct cannon_dip *dip = dev_get_drvdata(dev);

	if (dip_unstage(dip))
		return -EIO;
	dip_restore(dip);
	dip_free_buffer(dip, &dip->cam2);
	dip_free_buffer(dip, &dip->back);
	dip_free_buffer(dip, &dip->nv12);
	dip_free_buffer(dip, &dip->raw);
	clk_disable_unprepare(dip->clk);
	return 0;
}

#include "dip-stream.h"

static void dip_remove(struct platform_device *pdev)
{
	mutex_lock(&dip_lock);
	if (provider == platform_get_drvdata(pdev))
		provider = NULL;
	mutex_unlock(&dip_lock);
}

static int dip_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct iommu_fwspec *spec = dev_iommu_fwspec_get(dev);
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct platform_device *larb;
	struct device_node *np;
	struct resource *res;
	struct cannon_dip *dip;
	int ret;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!of_machine_is_compatible("xiaomi,cannon") || !dev->pm_domain ||
	    !res || res->start != 0x15021000 || resource_size(res) != 0xc000 ||
	    !domain || !iommu_is_dma_domain(domain) || !spec ||
	    spec->num_ids != ARRAY_SIZE(dip_ports))
		return -ENODEV;
	for (int i = 0; i < ARRAY_SIZE(dip_ports); i++)
		if (spec->ids[i] != (9 << 5 | dip_ports[i]))
			return -EINVAL;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	dip = devm_kzalloc(dev, sizeof(*dip), GFP_KERNEL);
	if (!dip)
		return -ENOMEM;
	dip->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(dip->base))
		return PTR_ERR(dip->base);
	dip->clk = devm_clk_get(dev, "dip");
	if (IS_ERR(dip->clk))
		return dev_err_probe(dev, PTR_ERR(dip->clk), "DIP clock\n");
	np = of_parse_phandle(dev->of_node, "mediatek,larb", 0);
	if (!np)
		return -EINVAL;
	larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!larb)
		return -EPROBE_DEFER;
	res = platform_get_resource(larb, IORESOURCE_MEM, 0);
	ret = -EINVAL;
	if (!res || res->start != 0x1502e000 || resource_size(res) < SZ_4K)
		goto put;
	ret = -EPROBE_DEFER;
	if (!larb->dev.driver || !larb->dev.pm_domain)
		goto put;
	dip->larb = devm_ioremap(dev, res->start, SZ_4K);
	ret = dip->larb ? 0 : -ENOMEM;
put:
	platform_device_put(larb);
	if (ret)
		return ret;
	ret = dip_layout_init(&dip->layout, 1280, 720);
	if (ret)
		return ret;
	static_assert(sizeof(struct dip_tile) == 23 * sizeof(__le32));
	dip->tiles = dmam_alloc_coherent(dev, 2 * sizeof(*dip->tiles),
					 &dip->tdri, GFP_KERNEL);
	if (!dip->tiles)
		return -ENOMEM;
	if (!dip->tdri || !IS_ALIGNED(dip->tdri, 16) ||
	    dip->tdri > U32_MAX - (2 * sizeof(*dip->tiles) - 1))
		return -ERANGE;
	static_assert(sizeof(dip->cq->slot) == DIP_CQ_BYTES);
	static_assert(ARRAY_SIZE(crzo_ccm) == ARRAY_SIZE(ccm_d1));
	static_assert(ARRAY_SIZE(dip->cq->ccm) == ARRAY_SIZE(ccm_d1));
	static_assert(ARRAY_SIZE(dip->cq->ggm) == DIP_GGM_ENTRIES + ARRAY_SIZE(ggm_ctrl));
	static_assert(ARRAY_SIZE(dip->cq->g2c) == ARRAY_SIZE(g2c_d1));
	dip->cq = dmam_alloc_coherent(dev, sizeof(*dip->cq), &dip->cq_dma, GFP_KERNEL);
	if (!dip->cq)
		return -ENOMEM;
	if (!dip->cq_dma || !IS_ALIGNED(dip->cq_dma, 16) ||
	    dip->cq_dma > U32_MAX - (sizeof(*dip->cq) - 1))
		return -ERANGE;
	dip_cq_init(dip->cq, lower_32_bits(dip->cq_dma));
	if (use_crzo()) {
		struct dip_plane *raw = &dip->layout.plane[0];

		/* Avoid byte reads from non-cacheable coherent DMA memory. */
		if (!crzo_only) {
			dip->strip_cache = devm_kmalloc(dev, 2 * CRZO_PITCH, GFP_KERNEL);
			if (!dip->strip_cache)
				return -ENOMEM;
		}
		static_assert(sizeof(struct dip_crzo_tile) <= sizeof(struct dip_tile));
		/* TDRI selects the strip. Keep the full RAW10 line stride. */
		raw->row_bytes = CRZO_WIDTH * 5 / 4;
		if (crzo_only)
			raw->pitch = raw->row_bytes;
		dip->layout.input_size = raw->pitch * raw->rows;
		dip->layout.plane[1].reg = DIP_CRZO;
		dip->layout.plane[1].pitch = CRZO_PITCH;
		dip->layout.plane[1].row_bytes = CRZO_PITCH;
		dip->layout.uv_offset = CRZO_BYTES;
		/* Keep the inactive IMG3BO span backed even with its gate off. */
		dip->layout.output_size = CRZO_BYTES +
			dip->layout.plane[2].pitch * dip->layout.plane[2].rows;
		crzo_cq(dip->cq, lower_32_bits(dip->cq_dma));
	}
	dip->dev = dev;
	init_completion(&dip->queue.done);
	platform_set_drvdata(pdev, dip);
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return dev_err_probe(dev, ret, "DIP power or DMA setup\n");
	if (dip->quarantined) {
		pm_runtime_put_noidle(dev);
		return 0;
	}
	if (crzo_only) {
		if (!dip_has_imgsys(dip) || readl(dip->base + 0x1060)) {
			pm_runtime_put_sync_suspend(dev);
			return -EBUSY;
		}
		dip->phase = 2;
		dip_session_setup(dip);
		dip_signals(dip, true);
		ret = dip_check_output(dip);
		dev_info(dev, "CRZO synthetic frame rc=%d\n", ret);
		dip_session_release(dip);
		return 0;
	}
	dev_info(dev, "IMGI %u bytes, output allocation %u + %u bytes, GCE planes, P2, TDRI and CQ0 staged\n",
		 dip->layout.input_size, dip->layout.uv_offset,
		 dip->layout.output_size - dip->layout.uv_offset);
	pm_runtime_put_sync_suspend(dev);
	mutex_lock(&dip_lock);
	if (!dip->quarantined && accelerate && dip_has_imgsys(dip))
		provider = dip;
	mutex_unlock(&dip_lock);
	return 0;
}

static const struct dev_pm_ops dip_pm = {
	RUNTIME_PM_OPS(dip_suspend, dip_resume, NULL)
};

static const struct of_device_id dip_match[] = {
	{ .compatible = "mediatek,mt6853-dip" },
	{}
};
MODULE_DEVICE_TABLE(of, dip_match);

static struct platform_driver dip_driver = {
	.probe = dip_probe,
	.remove = dip_remove,
	.driver = {
		.name = "cannon-dip",
		.suppress_bind_attrs = true,
		.of_match_table = dip_match,
		.pm = &dip_pm,
	},
};
module_platform_driver(dip_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 DIP1 runtime power and DMA FIFO control");
