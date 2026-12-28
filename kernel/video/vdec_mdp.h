/* SPDX-License-Identifier: GPL-2.0-only */
/* Cannon MT6853 MDP0. Private to the decoder, no user supplied commands
 * or DMA addresses. Pin SMI common across VDEC power cycles. Both
 * engines use M4U0's single translated 32-bit domain. No display routing.
 */
#include <linux/ioport.h>
#include "../cannon-clocks.h"
#include <linux/highmem.h>
#include <linux/scatterlist.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#define MDP_PHYS 0x1f000000
#define MDP_GATES (BIT(0) | BIT(1) | GENMASK(11, 6) | BIT(15) | BIT(17))
#define MDP_LARB 0x2000
#define MDP_RD 0x3000
#define MDP_MUTEX 0x1080 /* MDPSYS mutex 3, single-shot */
#define MDP_RPORT 0x2380
#define MDP_WPORT 0x2388
/* Lock order: session_lock before mdp_engine. Conversion workers take
 * only mdp_engine and must never wait on session teardown. */
static DEFINE_MUTEX(mdp_engine);
static struct platform_device *encoder_larb;
static void __iomem *mdp_base;
static struct clk *mdp_clk, *mdp_old, *mdp_slow;
static bool mdp_enabled;
static struct clk *mdp_leaf;
static u32 mdp_rport, mdp_wport;
static bool mdp_wedged, mdp_limits;
static u32 mdp_ostd_r, mdp_ostd_w, mdp_min_uv;
static unsigned long mdp_hz;
static struct platform_device *mdp_common;
static bool mdp = true;
static unsigned int mdp_frames, mdp_fallbacks;
static unsigned long vdec_direct_frames;
module_param_named(vdec_direct_frames, vdec_direct_frames, ulong, 0444);
static u64 mdp_us, mdp_map_us;
module_param(mdp, bool, 0400);
MODULE_PARM_DESC(mdp, "Use MT6853 MDP to unpack H.264/HEVC MM21 when available");
#define MDP_TAIL SZ_64K
#define MDP_GUARD (PAGE_SIZE + MDP_TAIL)
static u8 *mdp_guard;

static u32 mr(u32 reg)
{
	return readl(mdp_base + reg);
}

static void mw(u32 reg, u32 val)
{
	writel(val, mdp_base + reg);
}

static void mdp_close(void)
{
	if (mdp_wedged)
		return;
	vfree(mdp_guard);
	mdp_guard = NULL;
	if (mdp_limits) {
		mw(0x2200, mdp_ostd_r);
		mw(0x2208, mdp_ostd_w);
		mr(0x2208);
		mdp_limits = false;
	}
	cannon_clk_drop(mdp_leaf);
	mdp_leaf = NULL;
	if (mdp_old && clk_is_match(clk_get_parent(mdp_clk), mdp_slow) &&
	    clk_set_parent(mdp_clk, mdp_old))
		pr_err("cannon-mdp: cannot restore MDP parent\n");
	mdp_old = NULL;
	if (mdp_enabled) {
		clk_disable_unprepare(mdp_clk);
		mdp_enabled = false;
	}
	if (!IS_ERR_OR_NULL(mdp_clk))
		clk_put(mdp_clk);
	if (!IS_ERR_OR_NULL(mdp_slow))
		clk_put(mdp_slow);
	mdp_clk = mdp_slow = NULL;
	if (mdp_common) {
		pm_runtime_put_sync(&mdp_common->dev);
		platform_device_put(mdp_common);
		mdp_common = NULL;
	}
	if (mdp_base) {
		iounmap(mdp_base);
		mdp_base = NULL;
		release_mem_region(MDP_PHYS, SZ_64K);
	}
}

/* Keep the stock 594 MHz source only at the matching MT6853 OPP.
 * On lower voltage boards use index 1, shared by MT6853 and MT8192.
 * Never change a PLL, VCORE, or the display clock. */
static int mdp_clock(void)
{
	void __iomem *reg;
	u32 mode;

	reg = ioremap(0x10012610, sizeof(u32));
	if (!reg)
		return -ENOMEM;
	mode = readl(reg) & 3;
	iounmap(reg);
	mdp_hz = clk_get_rate(mdp_clk);
	mdp_min_uv = mode == 1 ? 762500 : 725000;
	if (mode != 2 && mdp_hz >= 593000000 && mdp_hz <= 594000000 &&
	    read_core_uv() >= mdp_min_uv)
		return 0;
	mdp_min_uv = DEC_OPP1_MIN_UV;
	mdp_hz = 218400000;
	mdp_old = clk_get_parent(mdp_clk);
	if (clk_set_parent(mdp_clk, mdp_slow) || clk_get_rate(mdp_clk) != mdp_hz)
		return -EIO;
	return 0;
}

static int mdp_start(struct platform_device *larb, struct device *dma_dev)
{
	struct of_phandle_args spec = { .args_count = 1 };
	struct iommu_domain *dom = iommu_get_domain_for_dev(dma_dev);
	int ret = -ENODEV;

	if (!dom || !iommu_is_dma_domain(dom) || !of_machine_is_compatible("xiaomi,cannon") ||
	    !pm_runtime_active(&larb->dev) || read_core_uv() < DEC_OPP1_MIN_UV)
		return -ENODEV;
	if (!request_mem_region(MDP_PHYS, SZ_64K, "cannon-mdp"))
		return -EBUSY;
	mdp_base = ioremap(MDP_PHYS, SZ_64K);
	if (!mdp_base) {
		release_mem_region(MDP_PHYS, SZ_64K);
		return -ENOMEM;
	}
	spec.np = of_parse_phandle(larb->dev.of_node, "mediatek,smi", 0);
	mdp_common = of_find_device_by_node(spec.np);
	of_node_put(spec.np);
	if (!mdp_common)
		goto fail;
	if (!mdp_common->dev.pm_domain || !mdp_common->dev.driver ||
	    pm_runtime_resume_and_get(&mdp_common->dev)) {
		platform_device_put(mdp_common);
		mdp_common = NULL;
		goto fail;
	}
	spec.np = of_find_compatible_node(NULL, NULL, "mediatek,mt8192-topckgen");
	if (!spec.np)
		goto fail;
	spec.args[0] = CLK_TOP_MDP_SEL;
	mdp_clk = of_clk_get_from_provider(&spec);
	spec.args[0] = CLK_TOP_MAINPLL_D5_D2;
	mdp_slow = of_clk_get_from_provider(&spec);
	of_node_put(spec.np);
	if (IS_ERR(mdp_clk) || IS_ERR(mdp_slow) ||
	    clk_get_rate(mdp_slow) != 218400000 || !clk_get_parent(mdp_clk))
		goto fail;
	ret = mdp_clock();
	if (ret)
		goto fail;
	ret = clk_prepare_enable(mdp_clk);
	if (ret)
		goto fail;
	mdp_enabled = true;
	ret = -EIO;
	if (!mdp_hz || clk_get_rate(mdp_clk) != mdp_hz)
		goto fail;
	ret = cannon_clk_hold(&mdp_leaf, CANNON_LOCAL, 8, mdp_hz);
	if (ret)
		goto fail;
	ret = -EIO;
	if (mr(0x100) & MDP_GATES)
		goto fail;
	mdp_rport = mr(MDP_RPORT);
	mdp_wport = mr(MDP_WPORT);
	ret = -EBUSY;
	if (mr(MDP_LARB) || (mr(MDP_RD) & 1) || (mr(0xa07c) & 1) ||
	    mr(MDP_MUTEX) || mr(0xf20) || mr(0xf70) || mr(0xf30) || mr(0xf80) ||
	    ((mdp_rport | mdp_wport) & 0xff00))
		goto fail;
	/* LARB2 port 0 RDMA0 and port 2 WROT0. Require bank zero and
	 * translation on both ports, exactly as for the decoder's LARB4. */
	if ((mdp_rport & 0xff01) != 1 || (mdp_wport & 0xff01) != 1)
		goto fail;
	/* Stock LARB2 outstanding transaction limits, ports 0 and 2 only. */
	mdp_ostd_r = mr(0x2200);
	mdp_ostd_w = mr(0x2208);
	mdp_limits = true;
	mw(0x2200, 5);
	mw(0x2208, 5);
	ret = -ENOMEM;
	mdp_guard = vzalloc(MDP_GUARD);
	if (!mdp_guard)
		goto fail;
	return 0;
fail:
	mdp_close();
	return ret;
}

static void mmask(u32 reg, u32 mask, u32 val)
{
	mw(reg, (mr(reg) & ~mask) | (val & mask));
}

static int mdp_open(void)
{
	guard(mutex)(&mdp_engine);
	return mdp_start(dec_larb, pool_dev);
}

/* VENC has a DMA domain but no decoder workspace. Take just the runtime
 * power reference required by MDP, without modifying VDEC clock state. */
static int mdp_for_encoder(void)
{
	struct device_node *np;
	struct platform_device *p;
	int ret;

	if (!mdp || mdp_wedged)
		return -ENODEV;
	if (mdp_guard)
		return 0;
	np = of_parse_phandle(pool_dev->of_node, "mediatek,larb", 0);
	p = of_find_device_by_node(np);
	of_node_put(np);
	if (!p)
		return -ENODEV;
	ret = -ENODEV;
	if (!p->dev.driver || !p->dev.pm_domain)
		goto put;
	ret = pm_runtime_resume_and_get(&p->dev);
	if (ret < 0)
		goto put;
	ret = mdp_start(p, pool_dev);
	if (!ret) {
		encoder_larb = p;
		return 0;
	}
	pm_runtime_put_sync(&p->dev);
put:
	platform_device_put(p);
	return ret;
}

static int mdp_reset(void)
{
	u32 v;

	mw(0x3008, 1);
	if (readl_poll_timeout(mdp_base + 0x3408, v, (v & 0x7ff00) == 0x100, 5, 20000))
		return -ETIMEDOUT;
	mw(0x3008, 0);
	mw(0xa010, 1);
	if (readl_poll_timeout(mdp_base + 0xa014, v, v & 1, 5, 20000))
		return -ETIMEDOUT;
	mw(0xa010, 0);
	if (readl_poll_timeout(mdp_base + 0xa014, v, !(v & 1), 5, 20000))
		return -ETIMEDOUT;
	/* Reset is acknowledged. Wait for late writes without issuing
	 * another reset to the shared path. */
	if (readl_poll_timeout(mdp_base + MDP_LARB, v, !v, 5, 20000))
		return readl_poll_timeout(mdp_base + MDP_LARB, v, !v, 100, 50000);
	return 0;
}

/* RDMA0 reads 16x32 luma and 16x16 interleaved chroma blocks.
 * HDR, AAL, RSZ, TDSHP and COLOR are in relay mode, no scaling or CSC.
 * WROT0 writes NV12 into the guarded, driver-owned CAPTURE buffer.
 * The AVC firmware can narrow the negotiated pitch. Never derive
 * the chroma offset from the visible dimensions of a capture buffer. */
struct mdp_source {
	u32 addr, stride, plane;
};

static void mdp_frame(const struct mdp_source *in, u32 dst, u32 w, u32 out)
{
	u32 src = in->addr, plane = in->plane;

	mmask(0x7000, 0x30000001, 0x10000001);
	mw(0x7004, 1);
	mw(0x5000, 1);
	mmask(0x5200, 0x80, 0x80);
	mmask(0x5020, 1, 1);
	mmask(0x8000, BIT(16), BIT(16));
	mmask(0x8000, BIT(16) | 1, 0);
	mw(0x822c, 0);
	mmask(0xc100, 5, 5);
	mmask(0xc110, 2, 2);
	mw(0xec00, 3);
	mmask(0xec60, 1, 0);
	mmask(0xeca0, 1, 0);
	mmask(0xe400, 15, 0);

	mmask(0x32a8, 7, 0);
	mmask(0x3028, 0x30071, 0x10071);
	mmask(0x3030, 0x38cfe0f, 0x860c);
	mmask(0x3038, 0xb0603000, 0);
	mw(0x3020, 0x10);
	mw(0x3f00, src);
	mw(0x3f08, src + plane);
	mw(0x3f10, 0);
	mw(0x3100, src + plane);
	mw(0x3108, src + plane + plane / 2);
	mw(0x3110, 0);
	mw(0x3060, in->stride * 32);
	mw(0x3090, in->stride * 16);
	mmask(0x3200, 0xf810000, 0);
	mmask(0x3240, 0x7ff007f, 0x3000020);
	mmask(0x3258, 0x77f003f, 0x1000010);
	mmask(0x3270, 0x73f003f, 0);
	mmask(0x3288, 0x73f003f, 0);

	mw(0xaf00, dst);
	mw(0xaf04, dst + out);
	mw(0xaf08, 0);
	mmask(0xa000, 0xf131510f, 0x500c);
	mw(0xa0dc, 0);
	mmask(0xa0e0, BIT(26), 0);
	mmask(0xa048, 7, 0);
	mw(0xa0d8, 0);
	mw(0xa074, 0xd80c4);
	mw(0xa030, w);
	mw(0xa03c, w);
	mw(0xa06c, w);
	mw(0xa084, 0);
	mw(0xa054, 0xff000000);
	mmask(0xa070, BIT(31), BIT(31));
	mw(0xa080, 0x100);
	mmask(0xa07c, 0x900000, 0x900000);

	mw(MDP_MUTEX + 0x10, 0x22b5);
	mw(MDP_MUTEX + 0x14, 0);
	mw(MDP_MUTEX + 0xc, 0);
	mw(0xf20, 1);
	mw(0xf70, 1);
}

/* Each strip is an independent 1:1 blit. Offsets follow block geometry,
 * not scanline pitch. Never give WROT an unaligned right edge. */
static int mdp_tile(u32 x, u32 w, u32 h)
{
	u32 wh = (h << 16) | w, hw = (w << 16) | h;
	u32 val;
	int ret;

	mw(0xa02c, x);
	mw(0xa038, x);
	mw(0xa068, x);
	mw(0xa078, wh);
	mw(0xa024, wh);
	mw(0xa020, 0);
	mw(0xa008, (w << 16) | 0x4000);
	mw(0xa01c, 1);
	mmask(0xa07c, 1, 1);
	mw(0xec50, w);
	mw(0xec54, h);
	mw(0xc120, hw);
	mw(0xc124, 0);
	mw(0xc128, hw);
	mw(0xc064, (w - 1) << 16);
	mw(0xc068, (h - 1) << 16);
	mmask(0x8008, 0x3800, 0x1000);
	mw(0x8010, wh);
	mw(0x8014, wh);
	mw(0x5030, hw);
	mw(0x5038, 0);
	mw(0x5034, hw);
	mw(0x710c, 0);
	mw(0x7014, wh);
	mw(0x7018, (w - 1) << 16);
	mw(0x701c, (h - 1) << 16);
	mmask(MDP_RD, 1, 1);
	mw(0x3118, x * 32);
	mw(0x3120, x * 16);
	mw(0x3128, x * 16);
	/* Fetch full tiles, clip bottom padding before any downstream block. */
	mw(0x3070, (ALIGN(h, 32) << 16) | w);
	mw(0x3078, wh);
	mw(0x3080, 0);
	/* VIDO_INT bit 0 is armed high and self-clears on completion. */
	if (!(mr(0xa01c) & 1)) {
		ret = -EIO;
		goto off;
	}
	mw(MDP_MUTEX, 1);
	ret = readl_poll_timeout(mdp_base + 0xa01c, val, !(val & 1), 10, 30000);
off:
	mw(MDP_MUTEX, 0);
	mmask(MDP_RD, 1, 0);
	mmask(0xa07c, 1, 0);
	return ret;
}

static int mdp_run(const struct mdp_source *src, u32 dst, u32 w, u32 h)
{
	int ret;

	if (!mdp_guard || mdp_wedged ||
	    (mr(MDP_RPORT) & 0xff01) != 1 || (mr(MDP_WPORT) & 0xff01) != 1 ||
	    mr(MDP_LARB) || clk_get_rate(mdp_clk) != mdp_hz ||
	    read_core_uv() < mdp_min_uv)
		return -EINVAL;
	ret = mdp_reset();
	if (ret)
		return ret;
	mdp_frame(src, dst, w, w * h);
	dma_wmb();
	for (u32 x = 0; x < w; x += 512) {
		ret = mdp_tile(x, min(512U, w - x), h);
		if (ret)
			break;
	}
	mw(0xf20, 0);
	mw(0xf70, 0);
	mw(MDP_MUTEX + 0x10, 0);
	if (mdp_reset()) {
		pr_err("cannon-mdp: stop timeout, retaining DMA buffers and power\n");
		WRITE_ONCE(mdp_wedged, true);
		__module_get(THIS_MODULE);
		return -ETIMEDOUT;
	}
	dma_rmb();
	return ret;
}

/* VB2_MMAP only. Map the vmalloc pages owned by the active CAPTURE
 * buffer as a single IOVA interval. No imported buffers or user pointers.
 * Account for the last partial page and allow a full chroma tile of
 * padding in the trailing canary. This is a check, not DMA isolation.
 */
static int mdp_blit(const struct mdp_source *src, u8 *dst, u32 bytes)
{
	struct sg_table table;
	struct scatterlist *sg;
	u32 size = PAGE_ALIGN(bytes);
	unsigned int count = (size + MDP_GUARD) >> PAGE_SHIFT;
	dma_addr_t first, next;
	unsigned int i;
	u64 start, end;
	int ret;

	if (!PAGE_ALIGNED(dst) || !is_vmalloc_addr(dst))
		return -EINVAL;
	ret = sg_alloc_table(&table, count, GFP_KERNEL);
	if (ret)
		return ret;
	memset(mdp_guard, 0xa5, MDP_GUARD);
	for_each_sgtable_sg(&table, sg, i) {
		u32 off = i * PAGE_SIZE;
		struct page *page;

		if (!i)
			page = vmalloc_to_page(mdp_guard);
		else if (off <= size)
			page = vmalloc_to_page(dst + off - PAGE_SIZE);
		else
			page = vmalloc_to_page(mdp_guard + off - size);
		if (!page) {
			ret = -EFAULT;
			goto free_table;
		}
		sg_set_page(sg, page, PAGE_SIZE, 0);
	}
	flush_kernel_vmap_range(dst, size);
	flush_kernel_vmap_range(mdp_guard, MDP_GUARD);
	ret = dma_map_sgtable(pool_dev, &table, DMA_FROM_DEVICE, 0);
	if (ret)
		goto free_table;
	ret = -ERANGE;
	first = next = sg_dma_address(table.sgl);
	if (!first || upper_32_bits(first + size + MDP_GUARD - 1))
		goto unmap;
	for_each_sgtable_dma_sg(&table, sg, i) {
		if (sg_dma_address(sg) != next)
			goto unmap;
		next += sg_dma_len(sg);
	}
	if (next != first + size + MDP_GUARD)
		goto unmap;
	start = ktime_get_ns();
	ret = mdp_run(src, first + PAGE_SIZE, width, height);
	end = ktime_get_ns();
	mdp_us += div_u64(end - start, 1000);
	if (mdp_wedged) {
		/* Keep hardware-owned pages alive even after VB2 closes.
		 * The module and decoder allocation remain pinned until reboot. */
		for_each_sgtable_sg(&table, sg, i)
			get_page(sg_page(sg));
		return -ETIMEDOUT;
	}
unmap:
	dma_unmap_sgtable(pool_dev, &table, DMA_FROM_DEVICE, 0);
	invalidate_kernel_vmap_range(dst, size);
	invalidate_kernel_vmap_range(mdp_guard, MDP_GUARD);
	if (memchr_inv(mdp_guard, 0xa5, MDP_GUARD))
		ret = -EOVERFLOW;
free_table:
	sg_free_table(&table);
	return ret;
}

/* Slot, pitch, plane offset and allocation length are all kernel-owned.
 * Do the address arithmetic in dma_addr_t before narrowing to 32 bits. */
static bool mdp_unpack(dma_addr_t base, size_t capacity, u32 stride, u32 plane, u8 *dst)
{
	struct mdp_source src;
	u64 start, before;
	int ret;

	guard(mutex)(&mdp_engine);
	/* QCIF and other legacy pictures may be smaller than the AVC floor.
	 * Keep the tiled pitch, allocation and WROT checks for all formats. */
	if (!mdp_guard || mdp_wedged ||
	    (!cannon_size_ok(width, height) && !mpeg_size_ok(263, width, height) &&
	     !mpeg_size_ok(2, width, height)) ||
	    width % 16 || height % 8 || stride < width || stride > ALIGN(width, 64) ||
	    stride % 16 || plane < stride * ALIGN(height, 32) ||
	    plane > stride * ALIGN(height, 64) || !IS_ALIGNED(plane, 512) ||
	    plane * 3 / 2 > capacity || !base || !IS_ALIGNED(base, 512) ||
	    base > U32_MAX - plane * 3 / 2)
		return false;
	src = (struct mdp_source){ .addr = base, .stride = stride, .plane = plane };
	before = mdp_us;
	start = ktime_get_ns();
	ret = mdp_blit(&src, dst, width * height * 3 / 2);
	mdp_map_us += div_u64(ktime_get_ns() - start, 1000) - (mdp_us - before);
	if (ret) {
		pr_warn("cannon-mdp: disabling hardware conversion (%d)\n", ret);
		mdp_close();
		return false;
	}
	mdp_frames++;
	vdec_direct_frames++;
	return true;
}

static void mdp_report(void)
{
	if (mdp_frames || mdp_fallbacks)
		pr_info("cannon-mdp: %u frames at %lu Hz, blit %llu us, map %llu us, cpu %u\n",
			mdp_frames, mdp_hz, mdp_us, mdp_map_us, mdp_fallbacks);
	mdp_close();
	if (encoder_larb) {
		pm_runtime_put_sync(&encoder_larb->dev);
		platform_device_put(encoder_larb);
		encoder_larb = NULL;
	}
}
