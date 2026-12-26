/* SPDX-License-Identifier: GPL-2.0-only */
/* Lab-only single-process mapping for trusted vpud. Never install as a service. */
static bool live, dec_suspended;
module_param(live, bool, 0400);
static int completed;
module_param(completed, int, 0444);
static struct platform_device *dec_larb;
static void __iomem *dec_smi, *dec_misc;
/* The MV register bank remains kernel-only. No new vpud mapping. */
static void __iomem *mv_reg, *mc_regs;
static unsigned int mv_bytes;
static dma_addr_t active_mv;
static void *mv_cpu;
static dma_addr_t mv_dma;
static unsigned int mv_ok;
static u64 wait_us;
module_param(wait_us, ullong, 0444);
module_param(mv_ok, uint, 0444);

static atomic_t mapped = ATOMIC_INIT(0);

static bool mc_ref_ok(unsigned int slot, unsigned int y, unsigned int uv)
{
	u32 addr = raw_out->addr + slot * dec_bank;

	return readl(mc_regs + y) == addr &&
	       readl(mc_regs + uv) == addr + dec_y;
}

static unsigned int second_ref_ok, third_ref_ok, b_second_ok;
module_param(b_second_ok, uint, 0444);
module_param(third_ref_ok, uint, 0444);
module_param(second_ref_ok, uint, 0444);

/* POC type 0 selects only the first reference in each list. The shadow
 * supplies POC metadata, never an address or a register selector.
 * The co-located MV reader uses our private future anchor.
 */
static int program_direct(void)
{
	u32 *meta = shadow + 0x23000;
	u32 offset = (READ_ONCE(meta[0x220 / 4]) & BIT(5)) ? 2 : 4;
	unsigned int i;

	if (offset == 2)
		writel(readl(mv_reg + 0x220) | BIT(5), mv_reg + 0x220);
	for (i = 0x200; i <= 0x208; i += 4)
		writel(READ_ONCE(meta[i / 4]) & GENMASK(17, 0), mv_reg + i);
	if (job.kind == CANNON_P) {
		for (i = 0; i < 2 * (dpb.middle ? 2 : after.active_refs); i++)
			writel(READ_ONCE(meta[i]), mv_reg + 4 * i);
	} else if (job.kind == CANNON_B) {
		u32 addr = (mv_dma + dpb.future * mv_size) >> 4;
		static const u16 poc[] = { 0x80, 0x84, 0x100, 0x104 };

		for (i = 0; i < ARRAY_SIZE(poc); i++)
			writel(READ_ONCE(meta[poc[i] / 4]), mv_reg + poc[i]);
		if (after.active_refs == 2) {
			writel(READ_ONCE(meta[0x88 / 4]), mv_reg + 0x88);
			writel(READ_ONCE(meta[0x8c / 4]), mv_reg + 0x8c);
		}
		writel(addr, mv_reg + 0x180);
		writel(addr + offset, mv_reg + 0x184);
		if (readl(mv_reg + 0x180) != addr ||
		    readl(mv_reg + 0x184) != addr + offset) {
			pr_err("cannon-vcu: AVC MV reference rejected\n");
			return -EIO;
		}
	}
	return 0;
}

/* Called at the HAL's address write, after the core reset. No address
 * or register number is accepted from userspace. */
static int arm_mv(void)
{
	unsigned int n = READ_ONCE(delivered);
	u32 check;

	if (!atomic_read(&mapped) || dec_suspended || !READ_ONCE(parsed) ||
	    strcmp(current->comm, "vdec_srv") ||
	    !uid_eq(current_euid(), KUIDT_INIT(65534)))
		return -EPERM;
	if (!dec_clock_ready())
		return -EAGAIN;
	if ((readl(dec_smi + 0x3a4) & 0xff01) != 1)
		return -EIO;
	if (inter && job.kind != CANNON_IDR) {
		bool b = job.kind == CANNON_B;
		bool reorder = !b && dpb.middle;

		/* The engine applies the parsed list edit to the default
		 * short-term list. Check both the skipped B and selected P.
		 */
		if (reorder && (!ip_cfg.pyramid ||
				!mc_ref_ok(dpb.oldest, 0x3dc, 0xb60) ||
				!mc_ref_ok(dpb.future, 0x3e0, 0xb64))) {
			pr_err("cannon-vcu: reference mismatch reordered P n=%u B0=%d P1=%d P0=%d\n",
			       n, mc_ref_ok(dpb.oldest, 0x3dc, 0xb60),
			       mc_ref_ok(dpb.future, 0x3e0, 0xb64),
			       mc_ref_ok(dpb.future, 0x3dc, 0xb60));
			return -EIO;
		}

		if (!n || completed != n || !dpb.valid ||
		    (!b && !reorder && !mc_ref_ok(dpb.future, 0x3dc, 0xb60)) ||
		    (b && (!mc_ref_ok(dpb.middle ? dpb.oldest : dpb.past, 0x45c, 0xbe0) ||
			   !mc_ref_ok(dpb.future, 0x4dc, 0xc60)))) {
			pr_err("cannon-vcu: reference mismatch frame=%u kind=%u\n",
			       n, job.kind);
			return -EIO;
		}
		if (b && after.active_refs == 2) {
			if (dpb.retained != 3 || job.slot == dpb.oldest ||
			    !mc_ref_ok(dpb.oldest, 0x460, 0xbe4)) {
				pr_err("cannon-vcu: reference mismatch B L0[1] frame=%u\n", n);
				return -EIO;
			}
			b_second_ok++;
		} else if (after.active_refs >= 2) {
			if (b || dpb.retained < 2 || dpb.past == dpb.future ||
			    job.slot == dpb.past || job.slot == dpb.future ||
			    !mc_ref_ok(dpb.past, 0x3e0, 0xb64)) {
				pr_err("cannon-vcu: reference mismatch L0[1] frame=%u\n", n);
				return -EIO;
			}
			second_ref_ok++;
		}
		if (after.active_refs == 3) {
			if (dpb.retained < 3 || dpb.oldest == dpb.past ||
			    dpb.oldest == dpb.future || job.slot == dpb.oldest ||
			    !mc_ref_ok(dpb.oldest, 0x3e4, 0xb68)) {
				pr_err("cannon-vcu: reference mismatch L0[2] frame=%u\n", n);
				return -EIO;
			}
			third_ref_ok++;
		}
		if (b)
			b_ok++;
		else
			reference_ok++;
	}
	if (inter && ip_cfg.poc_bits && program_direct())
		return -EIO;
	active_mv = mv_dma;
	if (inter)
		active_mv += job.slot * mv_size;
	writel(active_mv >> 4, mv_reg + 0x20c);
	check = readl(mv_reg + 0x20c);
	if (check != active_mv >> 4) {
		pr_err("cannon-vcu: AVC MV rejected, zero=%d\n", !check);
		return -EIO;
	}
	return 0;
}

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
	mv_reg = ioremap(0x16023000, 0x2d8);
	if (inter)
		mc_regs = ioremap(0x16021000, SZ_4K);
	if (!dec_smi || !dec_misc || !mv_reg || (inter && !mc_regs))
		goto unmap;
	mv_bytes = inter ? ARRAY_SIZE(copies) * mv_size : mv_size;
	mv_cpu = dma_alloc_coherent(pool_dev, mv_bytes, &mv_dma, GFP_KERNEL);
	if (!mv_cpu || !mv_dma || !IS_ALIGNED(mv_dma, 16) ||
	    upper_32_bits(mv_dma + mv_bytes - 1))
		goto unmap;
	ret = dec_clock_prepare(&dec_larb->dev);
	if (ret)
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
	dec_clock_restore();
	if (mv_cpu)
		dma_free_coherent(pool_dev, mv_bytes, mv_cpu, mv_dma);
	if (mc_regs)
		iounmap(mc_regs);
	if (mv_reg)
		iounmap(mv_reg);
	if (dec_misc)
		iounmap(dec_misc);
	if (dec_smi)
		iounmap(dec_smi);
drop:
	platform_device_put(dec_larb);
	dec_larb = NULL;
	return ret;
}

/* The HEVC broker loads before S_FMT. Select the VDEC parent only
 * after accepting an IDR, while the decoder is powered down anyway.
 * Leave AVC clock policy to its broker. */
static bool hevc_fast = true;
module_param(hevc_fast, bool, 0400);
MODULE_PARM_DESC(hevc_fast, "Use the stock 416 MHz VDEC OPP above 1080p");

static int dec_rearm_mode(bool hevc)
{
	unsigned int i;
	u32 busy;
	int ret;
	struct device *dev = &dec_larb->dev;

	if (readl_poll_timeout(dec_smi, busy, !busy, 10, 50000))
		return -EBUSY;
	ret = pm_runtime_put_sync_suspend(dev);
	if (ret < 0) {
		pm_runtime_get_noresume(dev);
		return ret;
	}
	if (hevc && stock_clock != (hevc_fast && width * height > 1920U * 1080)) {
		if (stock_clock) {
			dec_clock_restore();
			dec_rate = 0;
			stock_clock = false;
		} else {
			stock_clock = true;
			vcore_uv = read_core_uv();
			ret = dec_clock_prepare(dev);
			if (ret) {
				dec_clock_restore();
				dec_rate = 0;
				stock_clock = false;
				hevc_fast = false;
				pr_info("cannon-vcu: keeping boot VDEC clock (%d)\n", ret);
			}
		}
	}
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0) {
		dec_suspended = true;
		return ret;
	}
	for (i = 0; i < 11; i++)
		if ((readl(dec_smi + 0x380 + 4 * i) & 0xff01) != 1)
			return -EIO;
	return 0;
}

static int dec_rearm(void)
{
	return dec_rearm_mode(false);
}

/* Queried only after client, workers and firmware have relinquished
 * their module references. Do not unload while the SMI port is busy. */
static int read_dec_idle(char *buf, const struct kernel_param *kp)
{
	u32 busy;
	bool idle;

	if (module_refcount(THIS_MODULE) > 1)
		return -EBUSY;
	idle = !dec_larb || dec_suspended ||
		!readl_poll_timeout(dec_smi, busy, !busy, 100, 250000);
	return sysfs_emit(buf, "%u\n", idle);
}
static const struct kernel_param_ops dec_idle_ops = { .get = read_dec_idle };
module_param_cb(dec_idle, &dec_idle_ops, NULL, 0400);

static bool dec_shutdown(void)
{
	u32 busy;

	if (!dec_larb)
		return true;
	if (dec_suspended)
		goto unmap;
	if (readl_poll_timeout(dec_smi, busy, !busy, 100, 250000)) {
		pr_err("cannon-vcu: decode still busy, retaining pool until reboot\n");
		return false;
	}
	pm_runtime_put_sync(&dec_larb->dev);
unmap:
	dec_clock_restore();
	dma_free_coherent(pool_dev, mv_bytes, mv_cpu, mv_dma);
	if (mc_regs)
		iounmap(mc_regs);
	iounmap(mv_reg);
	iounmap(dec_smi);
	iounmap(dec_misc);
	platform_device_put(dec_larb);
	return true;
}

static int dec_map(struct vm_area_struct *vma)
{
	unsigned long i;

	if (!dec_larb || !smp_load_acquire(&dec_stream_ready) ||
	    atomic_xchg(&mapped, 1) ||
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
	u64 start_ns = ktime_get_ns();
	int ret;

	ret = readl_poll_timeout(dec_misc + 0xa4, status, status & BIT(16), 20,
				 250000);
	wait_us += (ktime_get_ns() - start_ns) / 1000;
	if (!ret) {
		writel(status | 0x11, dec_misc + 0xa4);
		writel(readl(dec_misc + 0xa4) & ~0x10, dec_misc + 0xa4);
		dma_rmb();
		if (readl(mv_reg + 0x20c) != active_mv >> 4) {
			pr_err("cannon-vcu: AVC MV destination lost\n");
			ret = -EIO;
		} else {
			mv_ok++;
			WRITE_ONCE(completed, completed + 1);
		}
	}
	pr_info_ratelimited("cannon-vcu: decode irq=%x rc=%d\n", status, ret);
	p->payload[1] = ret;
	return copy_to_user(ptr, p, sizeof(*p)) ? -EFAULT : 0;
}

static ssize_t read_result(struct file *file, char __user *buf, size_t len,
			   loff_t *pos)
{
	if (m2m_decode)
		return -EOPNOTSUPP;
	if (!live)
		return read_frame(file, buf, len, pos);
	if (!capable(CAP_SYS_ADMIN) || !raw_out || !READ_ONCE(completed))
		return -ENODATA;
	if (frames) {
		if (smp_load_acquire(&delivered) != frames)
			return -ENODATA;
		return simple_read_from_buffer(buf, len, pos, encoded_frames,
					       frames * MT21_FRAME);
	}
	return simple_read_from_buffer(buf, len, pos, raw_out->cpu,
				       320 * 256 * 3 / 2);
}
