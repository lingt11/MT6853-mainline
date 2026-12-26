// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 DIP1 power and DMA FIFO controller. GCE plane configuration. */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/iommu.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>

#include "dip-layout.h"
#include "dip-tile.h"
#include "dip-gce.h"
#include "dip-cq.h"

#define DIP_TDRI_BASE	0x004
#define DIP_START	0x1000
#define DIP_MISC_SEL	0x1058
#define DIP_CQ0_BASE	0x1208
#define LARB_PORT(n)	(0x380 + (n) * 4)
#define LARB_BANK	GENMASK(15, 8)
#define LARB_MMU	BIT(0)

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

/* G2C_D1 signed 11-bit coefficients, scale 512. */
static const u32 g2c_d1[] = {
	0x012d0099, 0x003a, 0x075607aa, 0x0100, 0x072a0100, 0x07d6,
};

struct dip_reg {
	u32 offset;
	u32 saved;
	u32 value;
};

static const u8 dip_fields[] = { DIP_XSIZE, DIP_YSIZE, DIP_STRIDE };

struct cannon_dip {
	struct device *dev;
	struct dip_queue queue;
	void __iomem *base;
	void __iomem *larb;
	struct clk *clk;
	struct dip_layout layout;
	struct dip_tile *tiles;
	dma_addr_t tdri;
	struct dip_cq *cq;
	dma_addr_t cq_dma;
	struct dip_reg regs[DIP_GGM_ENTRIES + ARRAY_SIZE(ggm_ctrl) + ARRAY_SIZE(g2c_d1) +
			    ARRAY_SIZE(dm_d1) + ARRAY_SIZE(ccm_d1) +
			    ARRAY_SIZE(dip_fields) * ARRAY_SIZE(((struct dip_layout *)0)->plane)];
	u32 saved[ARRAY_SIZE(dip_setup)];
};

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

/* Runtime PM serializes submissions. EOC acknowledges register writes only. */
static int dip_submit(struct cannon_dip *dip, unsigned int tile)
{
	struct dip_queue *q = &dip->queue;
	struct cmdq_client *cl;
	struct cmdq_pkt pkt = {};
	struct device *gce;
	u32 addr;
	int ret;

	if (tile >= 2)
		return -EINVAL;
	/* onConfigTile converts the running TDR word count to bytes.
	 * The second tile follows immediately, without 16-byte padding.
	 */
	addr = lower_32_bits(dip->tdri + tile * sizeof(*dip->tiles));
	cl = cmdq_mbox_create(dip->dev, 0);
	if (IS_ERR(cl))
		return PTR_ERR(cl);
	gce = cl->chan->mbox->dev;
	ret = pm_runtime_resume_and_get(gce);
	if (ret < 0)
		goto release;
	cl->client.rx_callback = dip_done;
	reinit_completion(&q->done);
	/* Two instructions per physical write, then EOC and jump. */
	ret = cmdq_pkt_create(cl, &pkt, PAGE_ALIGN((ARRAY_SIZE(dip->regs) + 3) *
						   2 * CMDQ_INST_SIZE));
	if (ret)
		goto put;
	dma_sync_single_for_cpu(gce, pkt.pa_base, pkt.buf_size, DMA_TO_DEVICE);
	for (int i = 0; i < ARRAY_SIZE(dip->regs); i++) {
		u32 pa = 0x15021000 + dip->regs[i].offset;

		ret = cmdq_pkt_write_pa(&pkt, CMDQ_SUBSYS_INVALID, pa,
					lower_16_bits(pa), dip->regs[i].value);
		if (ret)
			goto destroy;
	}
	ret = cmdq_pkt_write_pa(&pkt, CMDQ_SUBSYS_INVALID, 0x15021000,
				0x1000 + DIP_TDRI_BASE, addr);
	if (!ret)
		ret = cmdq_pkt_write_pa(&pkt, CMDQ_SUBSYS_INVALID, 0x15021000,
					0x1000 + DIP_CQ0_BASE, lower_32_bits(dip->cq_dma));
	if (!ret)
		ret = cmdq_pkt_eoc(&pkt);
	if (!ret)
		ret = cmdq_pkt_jump_rel(&pkt, CMDQ_INST_SIZE, pkt.priv.shift_pa);
	if (ret)
		goto destroy;
	dma_sync_single_for_device(gce, pkt.pa_base, pkt.buf_size, DMA_TO_DEVICE);
	dma_wmb();
	ret = mbox_send_message(cl->chan, &pkt);
	if (ret >= 0) {
		mbox_client_txdone(cl->chan, 0);
		ret = wait_for_completion_timeout(&q->done, HZ) ?
		      q->status : -ETIMEDOUT;
	}
	if (!ret && (readl(dip->base + DIP_TDRI_BASE) != addr ||
		     readl(dip->base + DIP_CQ0_BASE) != lower_32_bits(dip->cq_dma)))
		ret = -EIO;
destroy:
	/* Stop the channel before releasing the instruction mapping. */
	mbox_free_channel(cl->chan);
	cmdq_pkt_destroy(cl, &pkt);
	kfree(cl);
	pm_runtime_put_sync_suspend(gce);
	return ret;
put:
	pm_runtime_put_sync_suspend(gce);
release:
	cmdq_mbox_destroy(cl);
	return ret;
}

static int dip_apply_layout(struct cannon_dip *dip)
{
	struct dip_reg *reg = dip->regs;
	u32 misc = readl(dip->base + DIP_MISC_SEL);
	int ret;

	/* Both tiles must be complete before the base register is programmed. */
	ret = dip_pack_tiles(dip->tiles, &dip->layout, misc & GENMASK(1, 0));
	if (ret)
		return ret;

	for (int i = 0; i < ARRAY_SIZE(dip->layout.plane); i++) {
		const struct dip_plane *plane = &dip->layout.plane[i];
		const u16 value[] = { plane->row_bytes - 1, plane->rows - 1,
				      plane->pitch };

		for (int j = 0; j < ARRAY_SIZE(dip_fields); j++, reg++) {
			reg->offset = plane->reg + dip_fields[j];
			reg->saved = readl(dip->base + reg->offset);
			reg->value = (reg->saved & ~DIP_FIELD) | value[j];
		}
	}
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
		reg->value = ccm_d1[i];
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
		reg->offset = 0x6180 + i * 4;
		reg->saved = readl(dip->base + reg->offset);
		reg->value = g2c_d1[i];
		dip->cq->g2c[i] = cpu_to_le32(reg->value);
	}
	ret = dip_submit(dip, 0);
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
	writel(0, dip->base + DIP_CQ0_BASE);
	writel(0, dip->base + DIP_TDRI_BASE);
	readl(dip->base + DIP_TDRI_BASE);
	if (dip_restore_layout(dip))
		dev_err(dip->dev, "DIP register restore failed\n");
	return ret;
}

static void dip_restore(struct cannon_dip *dip)
{
	for (int i = ARRAY_SIZE(dip_setup) - 1; i >= 0; i--)
		writel(dip->saved[i], dip->base + dip_setup[i].offset);
	readl(dip->base + dip_setup[0].offset);
}

/* START may clear before the final writes drain through LARB9.
 * A busy return leaves runtime PM active and the register image intact.
 * This checks quiescence only, not successful frame completion.
 */
static bool dip_idle(struct cannon_dip *dip)
{
	u32 busy;

	return !readl(dip->base + DIP_START) &&
	       !readl_poll_timeout(dip->larb, busy, !busy, 10, 20000) &&
	       !readl(dip->base + DIP_START);
}

/* mtk_iommu creates a runtime PM supplier link to LARB9. */
static int dip_resume(struct device *dev)
{
	struct cannon_dip *dip = dev_get_drvdata(dev);
	int ret;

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
	    readl(dip->base + 0x1024) || readl(dip->base + 0x1028)) {
		ret = -EBUSY;
		goto off;
	}
	for (int i = 0; i < ARRAY_SIZE(dip_setup); i++)
		dip->saved[i] = readl(dip->base + dip_setup[i].offset);
	for (int i = 0; i < ARRAY_SIZE(dip_setup); i++) {
		void __iomem *reg = dip->base + dip_setup[i].offset;

		writel(dip_setup[i].value, reg);
		if (readl(reg) != dip_setup[i].value) {
			dip_restore(dip);
			ret = -EIO;
			goto off;
		}
	}
	ret = dip_apply_layout(dip);
	if (!ret)
		return 0;
	dip_restore(dip);
off:
	clk_disable_unprepare(dip->clk);
	return ret;
}

static int dip_suspend(struct device *dev)
{
	struct cannon_dip *dip = dev_get_drvdata(dev);

	if (!dip_idle(dip))
		return -EBUSY;
	writel(0, dip->base + DIP_CQ0_BASE);
	writel(0, dip->base + DIP_TDRI_BASE);
	if (readl(dip->base + DIP_CQ0_BASE) || readl(dip->base + DIP_TDRI_BASE))
		return -EIO;
	if (dip_restore_layout(dip))
		return -EIO;
	dip_restore(dip);
	clk_disable_unprepare(dip->clk);
	return 0;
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
	static_assert(sizeof(struct dip_tile) == 17 * sizeof(__le32));
	dip->tiles = dmam_alloc_coherent(dev, 2 * sizeof(*dip->tiles),
					 &dip->tdri, GFP_KERNEL);
	if (!dip->tiles)
		return -ENOMEM;
	if (!dip->tdri || !IS_ALIGNED(dip->tdri, 16) ||
	    dip->tdri > U32_MAX - (2 * sizeof(*dip->tiles) - 1))
		return -ERANGE;
	static_assert(sizeof(dip->cq->slot) == DIP_CQ_BYTES);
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
	dip->dev = dev;
	init_completion(&dip->queue.done);
	platform_set_drvdata(pdev, dip);
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return dev_err_probe(dev, ret, "DIP power or DMA setup\n");
	dev_info(dev, "IMGI %u bytes, IMG3O %u + %u bytes, GCE geometry, DM, CCM, GGM, G2C, TDRI and CQ0 staged\n",
		 dip->layout.input_size, dip->layout.uv_offset,
		 dip->layout.output_size - dip->layout.uv_offset);
	ret = pm_runtime_put_sync_suspend(dev);
	return ret < 0 ? ret : 0;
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
	.driver = {
		.name = "cannon-dip",
		.of_match_table = dip_match,
		.pm = &dip_pm,
	},
};
module_platform_driver(dip_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 DIP1 runtime power and DMA FIFO control");
