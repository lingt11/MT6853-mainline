/* SPDX-License-Identifier: GPL-2.0-only */
/* Fixed NV12 IDR presets. Never execute user commands directly. */
#include <linux/iopoll.h>
#include <linux/pm_runtime.h>

static unsigned int height = 240;
module_param(height, uint, 0400);
static unsigned int width = 320, rate = 1000000;
static unsigned int y_alloc = SZ_128K, uv_alloc = SZ_128K, bs_alloc = SZ_1M;

static int select_profile(void)
{
	switch (height) {
	case 240:
		return 0;
	case 720:
		width = 1280;
		rate = 6000000;
		break;
	case 1080:
		width = 1920;
		rate = 12000000;
		break;
	case 2160:
		width = 3840;
		rate = 50000000;
		break;
	default:
		return -EINVAL;
	}
	y_alloc = ALIGN(width * ALIGN(height, 32), SZ_64K);
	uv_alloc = ALIGN(width * ALIGN(height, 32) / 2, SZ_64K);
	bs_alloc = height == 2160 ? SZ_16M : SZ_4M;
	pool_limit = height == 2160 ? SZ_64M + SZ_32M : SZ_32M;
	return 0;
}

static bool encode;
module_param(encode, bool, 0400);
#define NV12_BYTES (320 * 240 * 3 / 2)
#define BATCH_MAX 60
static u8 *input_frames, *encoded_frames;
static unsigned int frames;
module_param(frames, uint, 0400);
static size_t uploaded, upload_limit;
static ssize_t upload_frames(struct file *file, const char __user *src,
			     size_t n, loff_t *pos)
{
	if (!capable(CAP_SYS_ADMIN) || !input_frames)
		return -EPERM;
	guard(mutex)(&pool_mutex);
	if (uploaded >= upload_limit || n > upload_limit - uploaded)
		return -ENOSPC;
	if (copy_from_user(input_frames + uploaded, src, n))
		return -EFAULT;
	uploaded += n;
	return n;
}
static int frame_bytes;
module_param(frame_bytes, int, 0444);
static struct slot *frame_y, *frame_uv, *frame_bs;
static atomic_t attempted = ATOMIC_INIT(0);
#include "venc_regs.h"
#include "venc_hevc.h"

static struct cannon_workspace prepared;
static bool setup_valid;
static struct device *claimed;
static unsigned int users;

static int claim_prepared(struct device *dev, struct cannon_workspace *pool)
{
	guard(mutex)(&pool_mutex);
	if (users || (claimed && claimed != dev))
		return -EBUSY;
	if (encode || !setup_valid || !pool_dev || !iommu_get_domain_for_dev(dev) ||
	    iommu_get_domain_for_dev(dev) != iommu_get_domain_for_dev(pool_dev))
		return -ENODATA;
	/* Keep vpud locked out until unload. Only the exclusive V4L2
	 * device can reopen this same prepared workspace.
	 */
	claimed = dev;
	*pool = prepared;
	return 0;
}


int cannon_venc_claim(struct device *dev, struct cannon_workspace *pool)
{
	return hevc_encode ? -ENODATA : claim_prepared(dev, pool);
}

static int claim_hevc(struct device *dev, struct cannon_workspace *pool)
{
	return hevc_encode ? claim_prepared(dev, pool) : -ENODATA;
}

/* Accept a matching stock IDR configuration, never a userspace register
 * list for execution. Only retain DMA addresses owned by this pool. */
static int check_hevc_job(const struct command_list *l)
{
	const struct henc_preset *p = henc_preset(height);
	struct henc_reg regs[HE_REGS];
	DECLARE_BITMAP(seen, ARRAY_SIZE(slots)) = {};
	struct slot *input[] = { frame_bs, frame_y, frame_uv };
	unsigned int slot = 0;

	if (!p || !frame_bs || l->count != HE_REGS + 10 || l->op[64] != 1 ||
	    l->addr[64] != 0x17020058 || l->data[64] != 4 || l->op[65] != 3)
		return -EINVAL;
	prepared.width = width;
	prepared.height = height;
	prepared.target_rate = rate;
	prepared.bs_size = bs_alloc;
	prepared.header_size = sizeof(p->header);
	while (prepared.header_size && !p->header[prepared.header_size - 1])
		prepared.header_size--;
	henc_template(regs, p, &prepared);
	for (int i = 0; i < HE_REGS; i++) {
		u32 n = i + 4, reg = regs[i].reg;
		u64 v = l->data[n];
		u32 bytes, j;

		if (l->op[n] != 1 || l->addr[n] != 0x17020000 + reg ||
		    l->mask[n] != U32_MAX)
			return -EINVAL;
		if (slot == HE_COUNT || reg != henc_ports[slot]) {
			if (v != regs[i].val)
				return -EINVAL;
			continue;
		}
		switch (slot) {
		case HE_BS: bytes = bs_alloc; break;
		case HE_Y: bytes = y_alloc; break;
		case HE_UV: bytes = uv_alloc; break;
		case HE_REC: case HE_REF: bytes = p->ref; break;
		case HE_REC_UV: case HE_REF_UV: bytes = p->chroma; break;
		case HE_MV: case HE_LAST_MV: bytes = p->mv; break;
		case HE_CTX: bytes = 0x9000; break;
		default: bytes = SZ_4K; break;
		}
		for (j = 0; j < used && (slots[j].addr >> 4) != v; j++)
			;
		if (j == used || slots[j].bytes < bytes || slots[j].retired ||
		    slots[j].scratch || test_and_set_bit(j, seen) ||
		    (slot < ARRAY_SIZE(input) && &slots[j] != input[slot]) ||
		    (slot == HE_CTX && !memchr_inv(slots[j].cpu, 0, bytes)))
			return -ERANGE;
		prepared.regs[slot] = (struct reg_template){ reg, 0, bytes };
		prepared.dma[slot] = slots[j].addr;
		prepared.cpu[slot++] = slots[j].cpu;
	}
	return slot == HE_COUNT ? 0 : -EINVAL;
}

/* vpud parameter sets for the selected presets. The 2160p SPS needs
 * Level 5.1 for 32400 macroblocks at 30 Hz; vpud clamps it to 4.1.
 */
static const u8 sps_720[] = { 0x0,  0x0,  0x0,	0x1,  0x67, 0x42, 0x0,	0x1f,
			      0x8d, 0x8d, 0x40, 0x28, 0x2,  0xdd, 0x35, 0x1,
			      0x1,  0x1,  0x7,	0x84, 0x42, 0x35, 0x0,	0x0,
			      0x0,  0x1,  0x68, 0xca, 0x43, 0xc8 };
static const u8 sps_1080[] = { 0x0,  0x0,  0x0,	 0x1,  0x67, 0x42, 0x0,	 0x28,
			       0x8d, 0x8d, 0x40, 0x3c, 0x1,  0x13, 0xf2, 0xcd,
			       0x40, 0x40, 0x40, 0x41, 0xe1, 0x10, 0x8d, 0x40,
			       0x0,  0x0,  0x0,	 0x1,  0x68, 0xca, 0x43, 0xc8 };
static const u8 sps_2160[] = { 0x0,  0x0,  0x0,	 0x1,  0x67, 0x42, 0x0,	 0x33,
			       0x8d, 0x8d, 0x40, 0x1e, 0x0,  0x21, 0xf4, 0xd4,
			       0x24, 0x4,  0x4,	 0x1e, 0x11, 0x8,  0xd4, 0x0,
			       0x0,  0x0,  0x1,	 0x68, 0xca, 0x43, 0xc8 };

static void prepare_profile(void)
{
	const u8 *hdr = bars_full_h264;
	unsigned int len = 29, i;
	unsigned int ref = SZ_128K, chroma = 0xb000, aux = SZ_4K;

	switch (height) {
	case 720:
		hdr = sps_720;
		len = sizeof(sps_720);
		ref = 0x15f000;
		chroma = 0x74000;
		aux = 0x8000;
		break;
	case 1080:
		hdr = sps_1080;
		len = sizeof(sps_1080);
		ref = 0x30a000;
		chroma = SZ_1M;
		aux = SZ_64K;
		break;
	case 2160:
		hdr = sps_2160;
		len = sizeof(sps_2160);
		ref = 0xc1f000;
		chroma = 0x3fd000;
		aux = SZ_256K;
		break;
	}
	prepared.target_rate = rate;
	prepared.width = width;
	prepared.height = height;
	prepared.bs_size = bs_alloc;
	prepared.header_size = len;
	memcpy(prepared.sps_pps, hdr, len);
	/* Original UHD VUI signals BT.2020 primaries with BT.709 matrix
	 * and transfer. Match the REC709 NV12 preset in the encoded SPS.
	 * Retain sps_2160 above for reading older recordings.
	 */
	if (height == 2160)
		prepared.sps_pps[16] = 0x04;
	memcpy(prepared.regs, frame_regs, sizeof(frame_regs));
	if (height == 240)
		return;
	for (i = 0; i < ARRAY_SIZE(frame_regs); i++) {
		struct reg_template *r = &prepared.regs[i];

		switch (r->reg) {
		case 8:
			if (height == 2160)
				r->val = 0x626e5fae;
			break;
		case 12:
			if (height == 2160)
				r->val = 0x0c478000;
			else if (height == 1080)
				r->val = 0x104f8000;
			break;
		case 0x24:
			r->val = (DIV_ROUND_UP(height, 16) << 16) |
				 (width / 16);
			break;
		case 0x28:
			r->val = ((width << 16) + (width << 7)) |
				 (ALIGN(height, 16) - height);
			break;
		case 0x2c:
			r->val = DIV_ROUND_UP(height, 16) * (width / 16);
			break;
		case 0x30:
			if (height == 2160)
				r->val = 0xa400001;
			else if (height == 1080)
				r->val = 0xa000000;
			break;
		case 0x48:
			r->val = 0x40000 | (rate / 1000);
			break;
		case 0x1c4:
			r->val = height == 2160 ? 0x2da0223 :
				 height == 1080 ? 0x16e0112 :
						  0xf400b7;
			break;
		case 0x10:
			if (height == 2160)
				r->val = 0x382b406;
			else if (height == 1080)
				r->val = 0x312b406;
			break;
		case 0x68:
			r->val = bs_alloc >> 7;
			break;
		case 0x64:
			r->min_bytes = bs_alloc;
			break;
		case 0x6c:
			r->min_bytes = y_alloc;
			break;
		case 0x70:
			r->min_bytes = uv_alloc;
			break;
		case 0x74:
		case 0x7c:
			r->min_bytes = ref;
			break;
		case 0x78:
		case 0x80:
			r->min_bytes = chroma;
			break;
		case 0x84:
		case 0x88:
			r->min_bytes = aux;
			break;
		}
	}
}

static int check_frame(struct command_list *l)
{
	DECLARE_BITMAP(seen, ARRAY_SIZE(slots)) = {};
	unsigned int i, j;

	prepare_profile();
	if (!frame_bs || l->count != 58 || l->op[47] != 1 ||
	    l->addr[47] != 0x17020058 || l->data[47] != 4 || l->op[48] != 3)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(frame_regs); i++) {
		const struct reg_template *r = &prepared.regs[i];
		u64 v = l->data[i + 4];

		if (l->op[i + 4] != 1 ||
		    l->addr[i + 4] != 0x17020000 + r->reg ||
		    l->mask[i + 4] != U32_MAX ||
		    (!r->min_bytes && v != r->val)) {
			pr_err("cannon-vcu: profile mismatch at reg %x\n",
			       r->reg);
			return -EINVAL;
		}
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
		if (!encode) {
			if (r->reg == 0x8c &&
			    !memchr_inv(slots[j].cpu, 0, r->min_bytes))
				return -ENODATA;
			prepared.cpu[i] = slots[j].cpu;
			prepared.dma[i] = slots[j].addr;
		}
	}
	return 0;
}

static int encode_one(struct command_list *list)
{
	struct device_node *node;
	struct platform_device *pdev, *larb;
	struct iommu_domain *domain;
	void __iomem *base, *smi;
	unsigned int i, f, bytes = 0;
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
	if (frames && uploaded != frames * NV12_BYTES) {
		ret = -ENODATA;
		goto off;
	}
	for (f = 0; f < max(1u, frames); f++) {
		if (frames) {
			u8 *src = input_frames + f * NV12_BYTES;
			memcpy(frame_y->cpu, src, 320 * 240);
			memcpy(frame_uv->cpu, src + 320 * 240, 320 * 120);
			memset(frame_bs->cpu, 0, frame_bs->bytes);
		}
		ret = -EIO;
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

		if (ret || !size || size > frame_bs->bytes) {
			ret = ret ?: -EIO;
			goto off;
		}
		if (frames) {
			/* AUD followed by the verified 320x240 SPS and PPS. */
			static const u8 aud[] = { 0, 0, 0, 1, 9, 0x10 };
			if (bytes + sizeof(aud) + 29 + size > SZ_8M) {
				ret = -ENOSPC;
				goto off;
			}
			memcpy(encoded_frames + bytes, aud, sizeof(aud));
			bytes += sizeof(aud);
			memcpy(encoded_frames + bytes, bars_full_h264, 29);
			bytes += 29;
			memcpy(encoded_frames + bytes, frame_bs->cpu, size);
			bytes += size;
		}
	}
	smp_store_release(&frame_bytes, frames ? bytes : size);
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
	int bytes = smp_load_acquire(&frame_bytes);

	if (!bytes || !capable(CAP_SYS_ADMIN))
		return -ENODATA;
	return simple_read_from_buffer(
		out, len, pos, frames ? encoded_frames : frame_bs->cpu, bytes);
}
