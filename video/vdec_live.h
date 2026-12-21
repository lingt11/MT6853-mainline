/* SPDX-License-Identifier: GPL-2.0-only */
/* Lab-only single-process mapping for trusted vpud. Never install as a service. */
static bool live;
module_param(live, bool, 0400);
static int completed;
module_param(completed, int, 0444);
static struct platform_device *dec_larb;
static void __iomem *dec_smi, *dec_misc;
static atomic_t mapped = ATOMIC_INIT(0);

static int dec_setup(void)
{
	struct device_node *np;
	struct iommu_domain *domain = iommu_get_domain_for_dev(pool_dev);
	int i, ret;

	if (!domain || !iommu_is_dma_domain(domain) || pool_dev->driver ||
	    !of_machine_is_compatible("xiaomi,cannon") || PAGE_SIZE != 4096)
		return -ENODEV;
	np = of_parse_phandle(pool_dev->of_node, "mediatek,larb", 0);
	dec_larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!dec_larb)
		return -ENODEV;
	ret = -ENODEV;
	if (!dec_larb->dev.driver || !dec_larb->dev.pm_domain)
		goto drop;
	dec_smi = ioremap(0x1602e000, SZ_4K);
	dec_misc = ioremap(0x16025000, SZ_4K);
	if (!dec_smi || !dec_misc)
		goto unmap;
	ret = pm_runtime_resume_and_get(&dec_larb->dev);
	if (ret)
		goto unmap;
	for (i = 0; i < 11; i++)
		if ((readl(dec_smi + 0x380 + 4 * i) & 0xff01) != 1)
			goto off;
	if (!readl(dec_smi))
		return 0;
off:
	ret = -EIO;
	pm_runtime_put_sync(&dec_larb->dev);
unmap:
	if (dec_misc)
		iounmap(dec_misc);
	if (dec_smi)
		iounmap(dec_smi);
drop:
	platform_device_put(dec_larb);
	dec_larb = NULL;
	return ret;
}
static bool dec_shutdown(void)
{
	u32 busy;

	if (!dec_larb)
		return true;
	if (readl_poll_timeout(dec_smi, busy, !busy, 100, 250000)) {
		pr_err("cannon-vcu: decode still busy, retaining pool until reboot\n");
		return false;
	}
	pm_runtime_put_sync(&dec_larb->dev);
	iounmap(dec_smi);
	iounmap(dec_misc);
	platform_device_put(dec_larb);
	return true;
}

static int dec_map(struct vm_area_struct *vma)
{
	unsigned long i;

	if (!dec_larb || !raw_out || atomic_xchg(&mapped, 1) ||
	    !uid_eq(current_euid(), KUIDT_INIT(65534)) ||
	    strcmp(current->comm, "vdec_srv"))
		return -EPERM;
	vm_flags_set(vma, VM_DONTCOPY | VM_DONTDUMP | VM_DONTEXPAND);
	for (i = 0; i < SZ_256K; i += PAGE_SIZE) {
		unsigned long pfn = vmalloc_to_pfn(shadow + i);
		pgprot_t prot = vma->vm_page_prot;
		int ret;

		if (i == 0x20000 || i == 0x21000 || i == 0x22000 ||
		    i == 0x25000) {
			pfn = (0x16000000 + i) >> PAGE_SHIFT;
			prot = pgprot_noncached(prot);
		}
		ret = remap_pfn_range(vma, vma->vm_start + i, pfn, PAGE_SIZE,
				      prot);
		if (ret)
			return ret;
	}
	return 0;
}

static int dec_wait(struct packet *p, void __user *ptr)
{
	u32 status;
	int ret;

	ret = readl_poll_timeout(dec_misc + 0xa4, status, status & BIT(16), 20,
				 250000);
	if (!ret) {
		writel(status | 0x11, dec_misc + 0xa4);
		writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
		dma_rmb();
		WRITE_ONCE(completed, 1);
	}
	pr_info_ratelimited("cannon-vcu: decode irq=%x rc=%d\n", status, ret);
	p->payload[1] = ret;
	return copy_to_user(ptr, p, sizeof(*p)) ? -EFAULT : 0;
}

static ssize_t read_result(struct file *file, char __user *buf, size_t len,
			   loff_t *pos)
{
	if (!live)
		return read_frame(file, buf, len, pos);
	if (!capable(CAP_SYS_ADMIN) || !raw_out || !READ_ONCE(completed))
		return -ENODATA;
	return simple_read_from_buffer(buf, len, pos, raw_out->cpu,
				       320 * 256 * 3 / 2);
}
