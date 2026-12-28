// SPDX-License-Identifier: GPL-2.0-only
/* Own the coherent CAMSV capture buffer during a V4L2 session. */
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iommu.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/scatterlist.h>

#include "shot.h"
static int check_pages(struct device *dev, struct iommu_domain *domain,
		       struct cam_shot *shot, size_t capacity)
{
	const size_t len = capacity + 2 * SHOT_PAD;
	struct sg_table sgt = {};
	struct sg_page_iter it;
	dma_addr_t dma;
	size_t off = 0;
	void *buf;
	int ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	buf = dma_alloc_coherent(dev, len, &dma, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	ret = -ERANGE;
	if (!dma || !IS_ALIGNED(dma, PAGE_SIZE) || dma > U32_MAX - (len - 1))
		goto free_buf;
	ret = dma_get_sgtable(dev, &sgt, buf, dma, len);
	if (ret)
		goto free_buf;
	ret = -EFAULT;
	for_each_sgtable_page(&sgt, &it, 0) {
		phys_addr_t pa = page_to_phys(sg_page_iter_page(&it));

		if (off >= len || !pa || iommu_iova_to_phys(domain, dma + off) != pa)
			goto free_sg;
		off += PAGE_SIZE;
	}
	if (off == len)
		ret = 0;
free_sg:
	sg_free_table(&sgt);
free_buf:
	if (!ret) {
		memset(buf, 0xa5, len);
		shot->capacity = len - 2 * SHOT_PAD;
		shot->buf = buf;
		shot->dma = dma;
	} else {
		dma_free_coherent(dev, len, buf, dma);
	}
	dev_info(dev, "CAMSV map verified %zu/%zu pages ret=%d\n",
		 off / PAGE_SIZE, len / PAGE_SIZE, ret);
	return ret;
}

static void release_ring(struct device *dev, struct cam_shot *head)
{
	struct cam_shot *s = head;

	while (s) {
		struct cam_shot *next = s->alternate;

		if (s->buf)
			dma_free_coherent(dev, s->capacity + 2 * SHOT_PAD, s->buf, s->dma);
		s->buf = NULL;
		s->dma = 0;
		s->capacity = 0;
		s->alternate = NULL;
		if (s != head)
			devm_kfree(dev, s);
		s = next;
	}
}

/* Called with the CAMSV device locked before the first DMA submission.
 * All slots belong to the mapping driver even on a failed drain.
 */
int cannon_alloc_ring(struct device *dev, struct cam_shot *shot, size_t bytes, u32 slots)
{
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	int ret;

	if (!bytes || bytes > SHOT_LARGE || !slots || slots > 3 ||
	    shot->buf || !domain || !iommu_is_dma_domain(domain))
		return -EINVAL;

	struct cam_shot *head = shot;

	for (u32 i = 0; i < slots; i++) {
		if (i) {
			shot->alternate = devm_kzalloc(dev, sizeof(*shot), GFP_KERNEL);
			if (!shot->alternate) {
				ret = -ENOMEM;
				goto unwind;
			}
			shot = shot->alternate;
		}
		ret = check_pages(dev, domain, shot, PAGE_ALIGN(bytes));
		if (ret)
			goto unwind;
	}
	return 0;
unwind:
	/* No address has been submitted to CAMSV yet. */
	release_ring(dev, head);
	return ret;
}

static int map_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct cam_shot *shot;
	struct iommu_fwspec *spec = dev_iommu_fwspec_get(dev);
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct platform_device *larb;
	struct device_node *np;
	struct resource *res;
	void __iomem *base;
	u32 port, limit;
	int ret;

	shot = devm_kzalloc(dev, sizeof(*shot), GFP_KERNEL);
	if (!shot)
		return -ENOMEM;
	platform_set_drvdata(pdev, shot);
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!of_machine_is_compatible("xiaomi,cannon") || !dev->pm_domain ||
	    !res || res->start != 0x1a092000 || !spec || spec->num_ids != 1 ||
	    spec->ids[0] != 0x1a6 || !domain || !iommu_is_dma_domain(domain))
		return -ENODEV;
	np = of_parse_phandle(dev->of_node, "mediatek,larb", 0);
	if (!np)
		return -EINVAL;
	larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!larb)
		return -ENODEV;
	res = platform_get_resource(larb, IORESOURCE_MEM, 0);
	ret = -ENODEV;
	if (!res || res->start != 0x1a001000 || resource_size(res) < SZ_4K ||
	    !larb->dev.driver || !larb->dev.pm_domain)
		goto put;
	base = devm_ioremap(dev, res->start, SZ_4K);
	if (!base) {
		ret = -ENOMEM;
		goto put;
	}
	ret = pm_runtime_resume_and_get(&larb->dev);
	if (ret < 0)
		goto put;
	port = readl(base + 0x380 + 6 * 4);
	limit = readl(base + 0x200 + 6 * 4);
	dev_info(dev, "LARB13 port6 MMU=%u bank=%u OSTD=%u\n",
		 port & 1, (port >> 8) & 255, limit & 63);
	if ((port & 0xff01) != 1 || (limit & 63) != 6)
		ret = -EIO;
	else
		ret = 0;
	if (!ret) {
		shot->larb = base;
		shot->supplier = larb;
		return 0;
	}
	pm_runtime_put_sync(&larb->dev);
put:
	platform_device_put(larb);
	return ret;
}

static void map_remove(struct platform_device *pdev)
{
	struct cam_shot *shot = platform_get_drvdata(pdev);

	if (shot->supplier) {
		release_ring(&pdev->dev, shot);
		pm_runtime_put_sync(&shot->supplier->dev);
		platform_device_put(shot->supplier);
	}
}

static const struct of_device_id map_match[] = {
	{ .compatible = "xiaomi,cannon-camsv-map-test" },
	{}
};

static struct platform_driver map_driver = {
	.probe = map_probe,
	.remove = map_remove,
	.driver = {
		.suppress_bind_attrs = true,
		.name = "cannon-map",
		.of_match_table = map_match,
	},
};
#define SESSION_DRIVER map_driver
#define SESSION_FN cannon_session_map
#include "scoped.h"
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon CAMSV capture buffer and LARB13 mapping");
