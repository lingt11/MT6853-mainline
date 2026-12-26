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
#include "dip-gce.h"

#define DIP_START	0x1000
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
	{ 0x1210, 0x4b8 }, { 0x1204, 0x11 },
	{ 0x218, 0x80000100 }, { 0x21c, 0x01000100 }, { 0x220, 0x00ab008b },
	{ 0x8a8, 0x80000080 }, { 0x8ac, 0x00800080 }, { 0x8b0, 0x00550045 },
	{ 0x918, 0x80000040 }, { 0x91c, 0x00400040 }, { 0x920, 0x002b0023 },
};

struct cannon_dip {
	struct device *dev;
	struct dip_queue queue;
	void __iomem *base;
	void __iomem *larb;
	struct clk *clk;
	struct dip_layout layout;
	u32 geometry[3][3];
	u32 saved[ARRAY_SIZE(dip_setup)];
};

static void dip_done(struct mbox_client *cl, void *data)
{
	struct cannon_dip *dip = dev_get_drvdata(cl->dev);
	struct cmdq_cb_data *cb = data;

	dip->queue.status = cb->sta;
	complete(&dip->queue.done);
}

static const u8 dip_fields[] = { DIP_XSIZE, DIP_YSIZE, DIP_STRIDE };

static void dip_restore_layout(struct cannon_dip *dip)
{
	for (int i = ARRAY_SIZE(dip->layout.plane) - 1; i >= 0; i--) {
		void __iomem *base = dip->base + dip->layout.plane[i].reg;

		for (int j = ARRAY_SIZE(dip_fields) - 1; j >= 0; j--)
			writel(dip->geometry[i][j], base + dip_fields[j]);
	}
	readl(dip->base + DIP_IMGI + DIP_XSIZE);
}

/* Runtime PM serializes submissions. This packet configures the three
 * planes only. EOC acknowledges register writes, not an image transfer.
 */
static int dip_submit(struct cannon_dip *dip, u32 value[3][3])
{
	struct dip_queue *q = &dip->queue;
	struct cmdq_client *cl;
	struct cmdq_pkt pkt = {};
	struct device *gce;
	int ret;

	cl = cmdq_mbox_create(dip->dev, 0);
	if (IS_ERR(cl))
		return PTR_ERR(cl);
	gce = cl->chan->mbox->dev;
	ret = pm_runtime_resume_and_get(gce);
	if (ret < 0)
		goto release;
	cl->client.rx_callback = dip_done;
	reinit_completion(&q->done);
	ret = cmdq_pkt_create(cl, &pkt, PAGE_SIZE);
	if (ret)
		goto put;
	dma_sync_single_for_cpu(gce, pkt.pa_base, pkt.buf_size, DMA_TO_DEVICE);
	for (int i = 0; i < ARRAY_SIZE(dip->layout.plane); i++) {
		for (int j = 0; j < ARRAY_SIZE(dip_fields); j++) {
			u32 pa = 0x15021000 + dip->layout.plane[i].reg + dip_fields[j];

			ret = cmdq_pkt_write_pa(&pkt, CMDQ_SUBSYS_INVALID,
						pa, lower_16_bits(pa), value[i][j]);
			if (ret)
				goto destroy;
		}
	}
	ret = cmdq_pkt_eoc(&pkt);
	if (!ret)
		ret = cmdq_pkt_jump_rel(&pkt, CMDQ_INST_SIZE, pkt.priv.shift_pa);
	if (ret)
		goto destroy;
	dma_sync_single_for_device(gce, pkt.pa_base, pkt.buf_size, DMA_TO_DEVICE);
	ret = mbox_send_message(cl->chan, &pkt);
	if (ret >= 0) {
		mbox_client_txdone(cl->chan, 0);
		ret = wait_for_completion_timeout(&q->done, HZ) ?
		      q->status : -ETIMEDOUT;
	}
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
	u32 expected[3][3];
	int ret;

	for (int i = 0; i < ARRAY_SIZE(dip->layout.plane); i++) {
		const struct dip_plane *plane = &dip->layout.plane[i];
		const u16 value[] = { plane->row_bytes - 1, plane->rows - 1,
				      plane->pitch };

		for (int j = 0; j < ARRAY_SIZE(dip_fields); j++) {
			void __iomem *reg = dip->base + plane->reg + dip_fields[j];

			dip->geometry[i][j] = readl(reg);
			expected[i][j] = (dip->geometry[i][j] & ~DIP_FIELD) | value[j];
		}
	}
	ret = dip_submit(dip, expected);
	if (ret)
		goto restore;
	for (int i = 0; i < ARRAY_SIZE(dip->layout.plane); i++) {
		void __iomem *base = dip->base + dip->layout.plane[i].reg;

		for (int j = 0; j < ARRAY_SIZE(dip_fields); j++) {
			if (readl(base + dip_fields[j]) != expected[i][j]) {
				ret = -EIO;
				goto restore;
			}
		}
	}
	return 0;
restore:
	dip_restore_layout(dip);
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
	if (!dip_idle(dip) || readl(dip->base + DIP_CQ0_BASE)) {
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
	dip_restore_layout(dip);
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
	dip->dev = dev;
	init_completion(&dip->queue.done);
	platform_set_drvdata(pdev, dip);
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return dev_err_probe(dev, ret, "DIP power or DMA setup\n");
	dev_info(dev, "IMGI %u bytes, IMG3O %u + %u bytes, GCE geometry and CQ0 ready\n",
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
