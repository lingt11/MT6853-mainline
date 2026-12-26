/* SPDX-License-Identifier: GPL-2.0-only */
/* Single daemon. Allocation alone never submits jobs. Keep slots until last mapping closes
 * and the engine drains. Never import arbitrary IOVAs or return kernel pointers. */
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/iommu.h>
#include <linux/of_platform.h>
struct mem_req {
	__aligned_u64 iova;
	u32 len, pad;
	__aligned_u64 pa, cookie;
};
#define ALLOC _IOWR('v', 1, struct mem_req)
#define PAGE_REQ _IOWR('v', 6, struct mem_req)
#define PAGE_RELEASE _IOWR('v', 7, struct mem_req)
#define RELEASE _IOWR('v', 2, struct mem_req)
static struct device *pool_dev;
static struct slot {
	void *cpu;
	dma_addr_t addr;
	size_t bytes;
	bool retired, scratch;
} slots[64];
static unsigned int used, total;
static unsigned int pool_limit = SZ_32M;
static DEFINE_MUTEX(pool_mutex);

static int pool_open(void)
{
	struct device_node *node =
		of_find_compatible_node(NULL, NULL, "xiaomi,cannon-vdec");
	struct platform_device *pdev = of_find_device_by_node(node);

	of_node_put(node);
	if (!pdev)
		return -ENODEV;
	if (!device_iommu_mapped(&pdev->dev) ||
	    pdev->dev.coherent_dma_mask > DMA_BIT_MASK(32)) {
		put_device(&pdev->dev);
		return -ENODEV;
	}
	pool_dev = &pdev->dev;
	return 0;
}

static void pool_close(void)
{
	if (!pool_dev)
		return;
	while (used) {
		struct slot *s = &slots[--used];

		dma_free_coherent(pool_dev, s->bytes, s->cpu, s->addr);
	}
	put_device(pool_dev);
	pool_dev = NULL;
	total = 0;
	memset(slots, 0, sizeof(slots));
}

static long pool_request(unsigned int cmd, void __user *ptr)
{
	struct mem_req req;
	struct slot *s;
	size_t size;

	if (!pool_dev || copy_from_user(&req, ptr, sizeof(req)))
		return -EFAULT;
	guard(mutex)(&pool_mutex);
	if (cmd == RELEASE || cmd == PAGE_RELEASE) {
		if (!req.cookie || req.cookie > used)
			return -EINVAL;
		s = &slots[req.cookie - 1];
		if (s->addr != req.iova)
			return -EINVAL;
		s->retired = true;
		return 0;
	}
	if (cmd == PAGE_REQ)
		req.len = PAGE_SIZE;
	if (!req.len || req.len > SZ_16M || used == ARRAY_SIZE(slots))
		return -EINVAL;
	size = PAGE_ALIGN(req.len);
	if (total + size > pool_limit)
		return -ENOMEM;
	s = &slots[used];
	s->bytes = size;
	s->cpu = dma_alloc_coherent(pool_dev, size, &s->addr, GFP_KERNEL);
	if (!s->cpu)
		return -ENOMEM;
	total += size;
	req.cookie = ++used;
	s->scratch = cmd == PAGE_REQ;
	/* Represent command scratch pages with local handles, never real PAs. */
	req.pa = s->scratch ? (0x40000000ULL + used * PAGE_SIZE) : 0;
	req.iova = s->addr;
	pr_info_ratelimited("cannon-vcu: slot=%u len=%u task=%s\n", used,
			    req.len, current->comm);
	return copy_to_user(ptr, &req, sizeof(req)) ? -EFAULT : 0;
}

static int pool_map(struct vm_area_struct *vma, unsigned long off)
{
	unsigned int i;

	guard(mutex)(&pool_mutex);
	for (i = 0; i < used; i++) {
		struct slot *s = &slots[i];

		if (s->retired ||
		    (off != s->addr &&
		     !(s->scratch &&
		       off == 0x40000000UL + (i + 1) * PAGE_SIZE)) ||
		    vma->vm_end - vma->vm_start > s->bytes)
			continue;
		vm_flags_clear(vma, VM_MAYEXEC);
		vma->vm_pgoff = 0;
		return dma_mmap_coherent(pool_dev, vma, s->cpu, s->addr,
					 s->bytes);
	}
	return -EINVAL;
}
