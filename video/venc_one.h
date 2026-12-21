/* SPDX-License-Identifier: GPL-2.0-only */
/* Fixed 320x240 NV12 test vector. Never execute user commands directly. */
#include <linux/iopoll.h>
#include <linux/pm_runtime.h>

static bool encode;
module_param(encode, bool, 0400);
static int frame_bytes;
module_param(frame_bytes, int, 0444);
static struct slot *frame_y, *frame_uv, *frame_bs;
static atomic_t attempted = ATOMIC_INIT(0);
static const struct reg_template {
	u16 reg;
	u32 val, min_bytes;
} frame_regs[] = {
	{ 4, 0x5807801e },    { 8, 0x626e5faf },    { 12, 0x102f8000 },
	{ 0x24, 0xf0014 },    { 0x28, 0x140a000 },  { 0x2c, 0x12c },
	{ 0x30, 0x7c00000 },  { 0x48, 0x403e8 },    { 0x4c, 0x1e0503 },
	{ 0x50, 0x3000000 },  { 0x11c8, 6 },	    { 0x54, 0x808 },
	{ 0x12c, 0x200 },     { 0x1c0, 0x11 },	    { 0x1c4, 0x3e002e },
	{ 0x1204, 0 },	      { 0x1268, 0 },	    { 0x10, 0x332b406 },
	{ 0x16c, 0 },	      { 0x14, 0 },	    { 0x18, 0 },
	{ 0x1c, 0 },	      { 0x20, 0xff },	    { 0x124, 0 },
	{ 0x128, 0 },	      { 0x8c, 0, 0x9000 },  { 0x90, 0, 0x1000 },
	{ 0x68, 0x2000 },     { 0x64, 0, SZ_1M },   { 0x6c, 0, SZ_128K },
	{ 0x70, 0, SZ_128K }, { 0x94, 0 },	    { 0x74, 0, SZ_128K },
	{ 0x78, 0, 0xb000 },  { 0x7c, 0, SZ_128K }, { 0x80, 0, 0xb000 },
	{ 0x84, 0, 0x1000 },  { 0x88, 0, 0x1000 },  { 0x1030, 0 },
	{ 0x130, 15 },	      { 0xa4, 0 },	    { 0, 0xf60bf70 },
	{ 0xec, 1 }
};
static int check_frame(struct command_list *l)
{
	DECLARE_BITMAP(seen, ARRAY_SIZE(slots)) = {};
	unsigned int i, j;

	if (!frame_bs || l->count != 58 || l->op[47] != 1 ||
	    l->addr[47] != 0x17020058 || l->data[47] != 4 || l->op[48] != 3)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(frame_regs); i++) {
		const struct reg_template *r = &frame_regs[i];
		u64 v = l->data[i + 4];

		if (l->op[i + 4] != 1 ||
		    l->addr[i + 4] != 0x17020000 + r->reg ||
		    l->mask[i + 4] != U32_MAX || (!r->min_bytes && v != r->val))
			return -EINVAL;
		if (!r->min_bytes)
			continue;
		for (j = 0; j < used && (slots[j].addr >> 4) != v; j++)
			;
		if (j == used || slots[j].bytes < r->min_bytes ||
		    slots[j].retired || slots[j].scratch ||
		    test_and_set_bit(j, seen) ||
		    (r->reg == 0x64 && &slots[j] != frame_bs) ||
		    (r->reg == 0x6c && &slots[j] != frame_y) ||
		    (r->reg == 0x70 && &slots[j] != frame_uv))
			return -ERANGE;
	}
	return 0;
}

static int encode_one(struct command_list *list)
{
	struct device_node *node;
	struct platform_device *pdev, *larb;
	struct iommu_domain *domain;
	void __iomem *base, *smi;
	unsigned int i;
	u32 irq = 0, size = 0, busy;
	int ret;

	if (atomic_xchg(&attempted, 1))
		return -EBUSY;
	guard(mutex)(&pool_mutex);
	ret = check_frame(list);
	if (ret)
		return ret;
	node = of_find_compatible_node(NULL, NULL, "xiaomi,cannon-venc");
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -ENODEV;
	ret = -ENODEV;
	domain = iommu_get_domain_for_dev(&pdev->dev);
	if (!domain || !iommu_is_dma_domain(domain) ||
	    domain != iommu_get_domain_for_dev(pool_dev) || pdev->dev.driver)
		goto put;
	node = of_parse_phandle(pdev->dev.of_node, "mediatek,larb", 0);
	larb = of_find_device_by_node(node);
	of_node_put(node);
	if (!larb)
		goto put;
	if (!larb->dev.driver || !larb->dev.pm_domain)
		goto drop;
	base = ioremap(0x17020000, 0x2000);
	smi = ioremap(0x17010000, 0x1000);
	if (!base || !smi)
		goto unmap;
	ret = pm_runtime_resume_and_get(&larb->dev);
	if (ret)
		goto unmap;
	ret = -EIO;
	pr_info("cannon-vcu: frame idle=%x irq=%x mmu=%x,%x reset=%x\n",
		readl(smi), readl(base + 0x5c), readl(smi + 0x380),
		readl(smi + 0x3a0), readl(base + 0xa8));
	for (i = 0; i < 9; i++)
		if ((readl(smi + 0x380 + i * 4) & 0xff01) != 1)
			goto off;
	if (readl(smi) || readl(base + 0x5c))
		goto off;
	writel(0, base + 0xa8);
	readl(base + 0xa8);
	writel(1, base + 0xa8);
	pr_info("cannon-vcu: frame reset now=%x\n", readl(base + 0xa8));
	writel(0xf0014, base + 0x24);
	pr_info("cannon-vcu: frame geometry=%x\n", readl(base + 0x24));
	if (readl(base + 0x24) != 0xf0014)
		goto off;
	for (i = 0; i < ARRAY_SIZE(frame_regs); i++)
		writel(list->data[i + 4], base + frame_regs[i].reg);
	dma_wmb();
	writel(4, base + 0x58);
	ret = readl_poll_timeout(base + 0x5c, irq, irq & 4, 20, 200000);
	size = readl(base + 0x98);
	writel(irq & 0x3f, base + 0x60);
	writel(0, base + 0xec);
	writel(0, base + 0xa8);
	readl(base + 0xa8);
	if (readl_poll_timeout(smi, busy, !busy, 20, 100000)) {
		__module_get(THIS_MODULE);
		pr_err("cannon-vcu: LARB busy, keeping power and mappings until reboot\n");
		ret = -EBUSY;
		goto unmap;
	}
	dma_rmb();
	pr_info("cannon-vcu: frame irq=%x bytes=%u\n", irq, size);
	if (!ret && size && size <= frame_bs->bytes)
		WRITE_ONCE(frame_bytes, size);
off:
	pm_runtime_put_sync(&larb->dev);
unmap:
	if (smi)
		iounmap(smi);
	if (base)
		iounmap(base);
drop:
	platform_device_put(larb);
put:
	platform_device_put(pdev);
	return ret;
}
static ssize_t read_frame(struct file *f, char __user *out, size_t len,
			  loff_t *pos)
{
	int bytes = READ_ONCE(frame_bytes);

	if (!bytes || !capable(CAP_SYS_ADMIN))
		return -ENODATA;
	return simple_read_from_buffer(out, len, pos, frame_bs->cpu, bytes);
}
