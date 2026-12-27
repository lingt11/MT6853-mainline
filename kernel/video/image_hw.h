/* SPDX-License-Identifier: GPL-2.0-only */
#include "image.h"

/* The board exposes JPG_ENC on VENC LARB7, ports 9..12.
 * Keep the distributor IRQ masked and poll this single job. */
static int image_jpeg(const struct transform *t, u32 src, u32 dst, u32 limit)
{
	struct device_node *np =
		of_find_compatible_node(NULL, NULL, "xiaomi,cannon-venc");
	struct platform_device *v = of_find_device_by_node(np), *larb;
	void __iomem *base, *cg, *smi;
	u32 w = t->src.width, h = t->src.height, status, old[4], busy, used = 0;
	u32 q = t->quality <= 60 ? 0 :
		t->quality <= 80 ? 1 :
		t->quality <= 90 ? 2 :
				   3;
	int ret = -ENODEV;
	of_node_put(np);
	if (!v)
		return ret;
	if (!v->dev.driver || iommu_get_domain_for_dev(&v->dev) !=
				      iommu_get_domain_for_dev(pool_dev))
		goto put;
	np = of_parse_phandle(v->dev.of_node, "mediatek,larb", 0);
	larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!larb)
		goto put;
	if (!larb->dev.driver || !larb->dev.pm_domain ||
	    !request_mem_region(0x17030000, SZ_4K, "cannon-jpeg"))
		goto drop;
	base = ioremap(0x17030000, SZ_4K);
	smi = ioremap(0x17010000, SZ_4K);
	cg = ioremap(0x17000000, SZ_4K);
	if (!base || !smi || !cg)
		goto unmap;
	ret = pm_runtime_resume_and_get(&larb->dev);
	if (ret)
		goto unmap;
	ret = -EBUSY;
	if (readl(smi) || readl(cg) & BIT(8))
		goto off;
	for (int i = 0; i < 4; i++) {
		old[i] = readl(smi + 0x3a4 + i * 4);
		if (old[i] & 0xff00)
			goto off;
	}
	/* As on the VENC ports, bank zero with translation mandatory. */
	for (int i = 0; i < 4; i++)
		writel(old[i] | 1, smi + 0x3a4 + i * 4);
	for (int i = 0; i < 4; i++)
		if ((readl(smi + 0x3a4 + i * 4) & 0xff01) != 1)
			goto restore;
	writel(BIT(8), cg + 4);
	if (readl_poll_timeout(cg, status, status & BIT(8), 1, 500))
		goto gate;
	writel(0, base + 0x100);
	writel(1, base + 0x100);
	writel(0, base + 0x314);
	writel(0, base + 0x11c);
	writel(0, base + 0x138);
	writel(0, base + 0x16c);
	writel(dst, base + 0x120);
	writel(dst + limit, base + 0x128);
	writel(src, base + 0x170);
	writel(src + w * ALIGN(h, 16), base + 0x174);
	writel(w << 16 | h, base + 0x154);
	writel((w / 16) * DIV_ROUND_UP(h, 16) * 6 - 1, base + 0x10c);
	writel(w, base + 0x178);
	writel(w, base + 0x17c);
	writel(q, base + 0x108);
	writel(0, base + 0x150);
	status = (readl(base + 0x104) & ~(BIT(10) | 0x3f)) |
		 (t->src.pixelformat == V4L2_PIX_FMT_NV12 ? 16 : 24);
	writel(status, base + 0x104);
	dma_wmb();
	writel(status | 5, base + 0x104);
	ret = readl_poll_timeout(base + 0x11c, status, status & 0x13, 10,
				 250000);
	used = readl(base + 0x124) - dst;
	if (!ret)
		ret = (status & 0x13) == 1 && used >= 4 && used <= limit ?
			      (int)used :
			      -EIO;
	if (ret < 0)
		pr_warn_ratelimited("cannon-jpeg: status=%x bytes=%u rc=%d\n",
				    status, used, ret);
	writel(0, base + 0x11c);
	writel(0, base + 0x100);
	writel(1, base + 0x100);
	readl(base + 0x100);
	if (readl_poll_timeout(smi, busy, !busy, 10, 100000)) {
		quarantined = true;
		return -ETIMEDOUT;
	}
gate:
	writel(BIT(8), cg + 8);
	readl(cg);
restore:
	for (int i = 0; i < 4; i++)
		writel(old[i], smi + 0x3a4 + i * 4);
	readl(smi + 0x3a4);
off:
	pm_runtime_put_sync(&larb->dev);
unmap:
	if (cg)
		iounmap(cg);
	if (smi)
		iounmap(smi);
	if (base)
		iounmap(base);
	release_mem_region(0x17030000, SZ_4K);
drop:
	platform_device_put(larb);
put:
	platform_device_put(v);
	return ret;
}

static int image_strip(const struct strip *s, u32 y, u32 uv, u32 oh)
{
	u32 val;
	int ret;
	mw(0xa02c, y);
	mw(0xa038, uv);
	mw(0xa068, uv);
	mw(0xa078, s->rot_in);
	mw(0xa024, s->rot_out);
	mw(0xa020, s->clip);
	mw(0xa008, s->buf);
	mw(0xa01c, 1);
	mmask(0xa07c, 1, 1);
	mw(0xec50, s->color);
	mw(0xec54, oh);
	mw(0xc120, s->sharp_in);
	mw(0xc124, s->sharp_clip);
	mw(0xc128, s->sharp_out);
	mw(0xc064, s->sharp_edge);
	mw(0xc068, (oh - 1) << 16);
	mmask(0x8008, 0x3800, s->mode);
	mw(0x8010, s->rsz_in);
	for (int i = 0; i < 6; i++)
		mw(0x8020 + i * 4, s->phase[i]);
	mw(0x8014, s->rsz_out);
	mw(0x5030, s->aal_in);
	mw(0x5038, s->aal_clip);
	mw(0x5034, s->aal_out);
	mw(0x710c, s->hdr_x);
	mw(0x7014, s->hdr_in);
	mw(0x7018, s->hdr_edge);
	mw(0x701c, ((s->hdr_in >> 16) - 1) << 16);
	mmask(MDP_RD, 1, 1);
	mw(0x3118, s->offset);
	mw(0x3120, s->offset);
	mw(0x3128, s->offset);
	mw(0x3070, s->fetch);
	mw(0x3078, s->roi);
	mw(0x3080, s->crop);
	mw(MDP_MUTEX, 1);
	ret = readl_poll_timeout(mdp_base + 0xa01c, val, !(val & 1), 10, 60000);
	mw(MDP_MUTEX, 0);
	mmask(MDP_RD, 1, 0);
	mmask(0xa07c, 1, 0);
	return ret;
}

#include "image_plan.h"

static int image_mdp(const struct transform *t, u32 src, u32 dst)
{
	const struct scaling *scale = t->rotate ? NULL : find_scale(t);
	struct scaling *plan __free(kfree) = NULL;
	u32 pitch = t->src.width, plane = pitch * t->src.height;
	u32 w = t->crop.width, h = t->crop.height, ow = t->dst.width,
	    oh = t->dst.height;
	u32 y = t->crop.top * pitch + t->crop.left,
	    uv = t->crop.top / 2 * pitch + t->crop.left;
	u32 rot[] = { 0, 0x40100000, 0x50200000, 0x10300000 };
	struct mdp_source in = { src, pitch, plane };
	int ret;
	if (!scale && !t->rotate && (w != ow || h != oh)) {
		plan = kzalloc(sizeof(*plan), GFP_KERNEL);
		if (!plan)
			return -ENOMEM;
		ret = image_plan(t, plan);
		if (ret)
			return ret;
		scale = plan;
	}
	if (read_core_uv() < mdp_min_uv || mr(MDP_LARB) ||
	    clk_get_rate(mdp_clk) != mdp_hz)
		return -EAGAIN;
	ret = mdp_reset();
	if (ret)
		return ret;
	mdp_frame(&in, dst, ow, ow * oh);
	mw(0x3f00, src + y);
	mw(0x3f08, src + plane + uv);
	mw(0x3060, pitch);
	mw(0x3090, pitch);
	mw(0x3020, 0x1010);
	mmask(0x3030, 0x38cfe0f, 0x60c);
	mmask(0x3258, 0x77f003f, 0x1000014);
	mmask(0xa000, 0xf131510f,
	      (t->dst.pixelformat == t->src.pixelformat ? 0x500c : 0x510c) |
		      rot[t->rotate / 90]);
	dma_wmb();
	if (scale) {
		const struct image_reg *r = filters[scale->filter];
		mmask(0x8000, 1, 1);
		for (; r->reg; r++)
			mmask(r->reg, r->mask, r->value);
		mw(0x8018, scale->dx);
		mw(0x801c, scale->dy);
		for (int i = 0; i < scale->count; i++) {
			const struct strip *s = scale->tile + i;
			ret = image_strip(s, s->x, s->x, oh);
			if (ret)
				break;
		}
	} else
		for (u32 x = 0; x < w; x += 512) {
			u32 n = min(512U, w - x), wh = h << 16 | n,
			    hw = n << 16 | h;
			struct strip s = { .rot_in = wh,
					   .rot_out = wh,
					   .buf = n << 16 | 0x4000,
					   .color = n,
					   .sharp_in = hw,
					   .sharp_out = hw,
					   .sharp_edge = (n - 1) << 16,
					   .mode = 0x1000,
					   .rsz_in = wh,
					   .rsz_out = wh,
					   .aal_in = hw,
					   .aal_out = hw,
					   .hdr_x = x,
					   .hdr_in = wh,
					   .hdr_edge = (n - 1) << 16,
					   .offset = x,
					   .fetch = wh,
					   .roi = wh };
			u32 a = x, b = x;
			switch (t->rotate) {
			case 90:
				a = x * ow + ow - 1;
				b = x / 2 * ow + ow - 1;
				break;
			case 180:
				a = ow * oh - 1 - x;
				b = ow * oh / 2 - 1 - x;
				break;
			case 270:
				a = ow * (oh - 1 - x);
				b = ow * (oh / 2 - 1 - x / 2);
				break;
			}
			ret = image_strip(&s, a, b, h);
			if (ret)
				break;
		}
	mw(0xf20, 0);
	mw(0xf70, 0);
	mw(MDP_MUTEX + 0x10, 0);
	if (mdp_reset()) {
		quarantined = true;
		return -ETIMEDOUT;
	}
	return ret ? ret : (int)t->dst.sizeimage;
}

#include "image_dma.h"
MODULE_IMPORT_NS("DMA_BUF");
static unsigned long image_direct_frames;
module_param_named(image_direct_frames, image_direct_frames, ulong, 0444);

struct device *cannon_venc_acquire(void)
{
	mutex_lock(&session_lock);
	if (!quarantined && venc_dma.dev)
		return venc_dma.dev;
	if (quarantined || !owner || !configure || !pool_dev) {
		mutex_unlock(&session_lock);
		return ERR_PTR(-EIO);
	}
	return pool_dev;
}

void cannon_venc_release(bool stuck)
{
	if (stuck)
		quarantined = true;
	mutex_unlock(&session_lock);
}

/* The second pass reads only the first pass's private output. Never
 * rotate directly over a producer's shared buffer. */
static int image_rotate_scaled(const struct transform *t,
			       const struct transform *first,
			       void *cpu, dma_addr_t tmp, dma_addr_t dst)
{
	struct transform last = *t;

	dma_rmb();
	if (memchr_inv(cpu + t->dst.sizeimage, 0xa5, SZ_64K))
		return -EOVERFLOW;
	last.src = first->dst;
	last.crop = (struct v4l2_rect){ 0, 0, last.src.width, last.src.height };
	return image_mdp(&last, tmp, dst);
}

static int image_direct_split(const struct transform *t,
			      const struct transform *first,
			      dma_addr_t src, dma_addr_t dst)
{
	size_t size = PAGE_ALIGN(t->dst.sizeimage) + SZ_64K;
	dma_addr_t tmp;
	void *cpu;
	int ret = -ERANGE;

	cpu = dma_alloc_coherent(pool_dev, size, &tmp, GFP_KERNEL);
	if (!cpu)
		return -ENOMEM;
	if (tmp && !upper_32_bits(tmp + size - 1)) {
		memset(cpu + t->dst.sizeimage, 0xa5, SZ_64K);
		ret = image_mdp(first, src, tmp);
		if (ret == t->dst.sizeimage)
			ret = image_rotate_scaled(t, first, cpu, tmp, dst);
		else if (ret >= 0)
			ret = -EOVERFLOW;
	}
	if (!quarantined)
		dma_free_coherent(pool_dev, size, cpu, tmp);
	return ret;
}

int cannon_image_run(const struct transform *t, struct vb2_buffer *input,
		     struct vb2_buffer *output)
{
	struct image_map rd = {}, wr = {};
	struct dma_buf *import = input->planes[0].dbuf;
	void *src = vb2_plane_vaddr(input, 0);
	void *dst = vb2_plane_vaddr(output, 0);
	bool jpeg = t->dst.pixelformat == V4L2_PIX_FMT_JPEG;
	u32 w = t->src.width, h = t->src.height, src_uv = w * ALIGN(h, 16);
	size_t in = PAGE_ALIGN(src_uv * 3 / 2) + SZ_64K,
	       out = PAGE_ALIGN(t->dst.sizeimage) + SZ_64K;
	dma_addr_t bus;
	size_t total;
	struct transform first = *t;
	bool split = false, borrowed;
	u8 *mem;
	int ret;

	if (!src || !dst || src == dst ||
	    vb2_plane_size(output, 0) < t->dst.sizeimage + SZ_64K)
		return -EINVAL;
	if (import) {
		long ready = dma_resv_wait_timeout(import->resv,
			DMA_RESV_USAGE_WRITE, true, msecs_to_jiffies(500));
		if (ready <= 0)
			return ready ?: -ETIMEDOUT;
	}

	/* Match the scaler in sensor coordinates, before WROT. */
	if (!jpeg) {
		if (t->rotate % 180)
			swap(first.dst.width, first.dst.height);
		first.dst.bytesperline = first.dst.width;
		if (first.crop.width != first.dst.width ||
		    first.crop.height != first.dst.height) {
			split = t->rotate != 0;
		}
	}
	if (split) {
		first.rotate = 0;
		in = max(in, out);
	}
	guard(mutex)(&session_lock);
	if (drain_pending)
		return -EBUSY;
	if (quarantined)
		return -EIO;
	borrowed = !!owner;
	/* session_lock also covers VENC submission and power transitions.
	 * JPEG may borrow its domain between pictures without touching
	 * reference slots or changing the owner's stream state. */
	if (borrowed && !pool_dev)
		return -ENODEV;
	if (!borrowed) {
		reset_stream();
		decode = m2m_decode = live = inter = hevc_stream = vp8_stream =
			vp9_stream = false;
		mpeg_stream = 0;
		ret = jpeg ? pool_open() : vld_open(SZ_64K);
		if (ret) {
			release_session();
			return ret;
		}
	}
	scoped_guard(mutex, &mdp_engine) {
		if (borrowed && !jpeg && configure) {
			ret = mdp_for_encoder();
			if (ret)
				return ret;
		}
		if (!jpeg && (!mdp_guard || mdp_wedged)) {
			ret = -ENODEV;
			goto close;
		}
		/* Capture is always driver-owned. Keep both attachments alive if
		 * a failed reset leaves DMA running, even after userspace closes.
		 */
		if (!jpeg || IS_ALIGNED(h, 16)) {
			memset(dst + t->dst.sizeimage, 0xa5, SZ_64K);
			if (image_map_plane(&rd, pool_dev, input, t->src.sizeimage, DMA_TO_DEVICE) &&
			    image_map_plane(&wr, pool_dev, output, t->dst.sizeimage + SZ_64K,
					    DMA_BIDIRECTIONAL)) {
				if (jpeg)
					ret = image_jpeg(t, rd.addr, wr.addr, t->dst.sizeimage);
				else if (split)
					ret = image_direct_split(t, &first, rd.addr, wr.addr);
				else
					ret = image_mdp(t, rd.addr, wr.addr);
				if (quarantined)
					goto retain;
				image_unmap(&wr);
				image_unmap(&rd);
				mem = dst;
				in = 0;
				goto validate;
			}
			image_unmap(&wr);
			image_unmap(&rd);
		}
		total = in + out;
		mem = dma_alloc_coherent(pool_dev, total, &bus, GFP_KERNEL);
		if (!mem) {
			ret = -ENOMEM;
			goto close;
		}
		ret = -ERANGE;
		if (!bus || upper_32_bits(bus + in + out - 1))
			goto free;
		if (import) {
			ret = dma_buf_begin_cpu_access(import, DMA_FROM_DEVICE);
			if (ret)
				goto free;
		}
		if (jpeg) {
			memcpy(mem, src, w * h);
			memcpy(mem + src_uv, src + w * h, w * h / 2);
		} else
			memcpy(mem, src, t->src.sizeimage);
		if (import) {
			ret = dma_buf_end_cpu_access(import, DMA_FROM_DEVICE);
			if (ret)
				goto free;
		}
		memset(mem + in + t->dst.sizeimage, 0xa5, SZ_64K);
		ret = jpeg ? image_jpeg(t, bus, bus + in, t->dst.sizeimage) :
			     image_mdp(split ? &first : t, bus, bus + in);
		if (split && ret > 0) {
			if (ret != t->dst.sizeimage) {
				ret = -EOVERFLOW;
				goto free;
			}
			/* The first pass is idle. Reuse its private input as output. */
			memset(mem, 0, t->dst.sizeimage);
			memset(mem + t->dst.sizeimage, 0xa5, SZ_64K);
			ret = image_rotate_scaled(t, &first, mem + in, bus + in, bus);
			in = 0;
		}
		dma_rmb();
		if (quarantined) {
	retain:
			if (!jpeg)
				mdp_wedged = true;
			__module_get(THIS_MODULE);
			pr_err("cannon-image: DMA not idle, retaining buffers and power\n");
			return -EIO;
		}
	validate:
		if (memchr_inv(mem + in + t->dst.sizeimage, 0xa5, SZ_64K) ||
		    ret > (int)t->dst.sizeimage)
			ret = -EOVERFLOW;
		if (ret > 0 && jpeg) {
			/* BSP reports the aligned DMA end, not the end of the JFIF. */
			while (ret > 2 && !mem[in + ret - 1])
				ret--;
			if (ret < 4 || mem[in] != 0xff || mem[in + 1] != 0xd8 ||
			    mem[in + ret - 2] != 0xff || mem[in + ret - 1] != 0xd9)
				ret = -EBADMSG;
		}
		if (mem == dst) {
			if (ret > 0)
				image_direct_frames++;
			goto close;
		}
		if (ret > 0)
			memcpy(dst, mem + in, ret);
	free:
		dma_free_coherent(pool_dev, total, mem, bus);
	}
close:
	if (!borrowed)
		release_session();
	return ret;
}

#include "../camera/isp/dip-mdp.h"

static bool camera_nr = true;
static bool filter_frame;
static unsigned long filtered_frames;
module_param(camera_nr, bool, 0644);
module_param(filtered_frames, ulong, 0444);
static unsigned long camera_nv12_frames;
module_param(camera_nv12_frames, ulong, 0444);

/* One CRZO YUYV strip. RDMA0 uses byte offsets, WROT0
 * uses separate, full-width Y and UV strides. Two 320px transactions
 * stay inside the MDP line store. FHD uses two rows of tiles.
 */
static int camera_strip(dma_addr_t packed, u32 dst, u32 x, u32 crop, u32 width, u32 top, u32 *hist)
{
	const bool aux = cam2_width(width);
	const u32 step = aux ? 544 : 640;
	const u32 span = min(step, width - x);
	const u32 split = aux ? cam2_split(width) : width == 1920 ? 540 : width * 9 / 16;
	const u32 h = top ? width * 9 / 16 - top : split, w = span / 2, pitch = 1408;
	const u32 wh = h << 16 | w, hw = w << 16 | h;
	struct mdp_source in = { packed, pitch, pitch * h };
	int ret;

	if (!packed || packed > U32_MAX - pitch * h || x >= width || x % step ||
	    (top && (top != split || top >= width * 9 / 16)) ||
	    crop > 704 - span || crop % 16 || mdp_wedged || !mdp_guard ||
	    read_core_uv() < mdp_min_uv || mr(MDP_LARB) ||
	    clk_get_rate(mdp_clk) != mdp_hz)
		return -EAGAIN;
	ret = mdp_reset();
	if (ret)
		return ret;
	mdp_frame(&in, dst, width, width * (width * 9 / 16));
	mw(0x3f08, 0);
	mw(0x3108, packed + pitch * h);
	mw(0x3060, pitch);
	mw(0x3090, 0);
	mw(0x3020, 0x1010);
	mmask(0x3030, 0x38cfe0f, 0x605);
	mmask(0x3258, 0x77f003f, 0);
	dma_wmb();
	/* Use the MDP polyphase filter at unity sampling with a quarter-line
	 * vertical phase (Q15). The DMA extents are unchanged. */
	if (filter_frame) {
		const struct image_reg *r = filters[3];

		mmask(0x8000, 1, 1);
		for (; r->reg; r++)
			mmask(r->reg, r->mask, r->value);
		mw(0x8018, BIT(15));
		mw(0x801c, BIT(15));
	}
	for (u32 i = 0; i < span; i += w) {
		struct strip s = {
			.rot_in = wh, .rot_out = wh, .buf = w << 16 | 0x4000,
			.color = w, .sharp_in = hw, .sharp_out = hw,
			.sharp_edge = (w - 1) << 16, .mode = 0x1000,
			.rsz_in = wh, .rsz_out = wh, .aal_in = hw, .aal_out = hw,
			.hdr_x = x + i, .hdr_in = wh, .hdr_edge = (w - 1) << 16,
			.offset = 2 * (crop + i), .fetch = wh, .roi = wh,
		};

		if (filter_frame)
			s.phase[3] = BIT(13);
		/* MT6853 TDSHP ADL uses 17 weighted luma bins per strip.
		 * Reset the write bank only while the engine is idle. */
		if (hist) {
			mmask(0xc100, 4, 0);
			for (int j = 0; j < 17; j++)
				mw(0xc200 + 4 * j, 0);
		}
		ret = image_strip(&s, top * width + x + i, top / 2 * width + x + i, h);
		if (hist) {
			/* The read bank skips 0xc088. Do not read a busy engine. */
			if (!ret)
				for (int j = 0; j < 17; j++)
					hist[j] += mr(0xc06c + 4 * (j + (j >= 7)));
			mmask(0xc100, 4, 4);
		}
		if (ret)
			break;
	}
	mw(0xf20, 0);
	mw(0xf70, 0);
	mw(MDP_MUTEX + 0x10, 0);
	if (mdp_reset()) {
		mdp_wedged = true;
		return -EIO;
	}
	return ret;
}

/* Serialize MDP for one camera frame, without acquiring session_lock
 * or changing VENC ownership. The producer joins its worker before
 * returning, including on partial frame errors.
 */
int cannon_camera_hist(struct device *dev, struct vb2_buffer *vb,
		    int (*run)(void *, const struct cannon_blit *), void *ctx, u32 width, dma_addr_t intermediate,
		    u32 *hist)
{
	const bool aux = cam2_width(width);
	const u32 bytes = aux ? 1280 * 720 * 3 / 2 : width * (width * 9 / 16) * 3 / 2;
	struct cannon_blit b = { .strip = camera_strip, .width = width, .hist = hist };
	struct image_map wr = {};
	struct device_node *np;
	struct platform_device *larb;
	int ret = -EAGAIN;

	if ((!aux && width != 1280 && width != 1920 && width != 3840) ||
	    (aux && (!intermediate || intermediate > U32_MAX - width * (width * 9 / 16) * 3 / 2)) ||
	    !mdp || vb2_plane_size(vb, 0) < bytes + SZ_64K ||
	    !of_device_is_compatible(dev->of_node, "mediatek,mt6853-dip"))
		return ret;
	guard(mutex)(&mdp_engine);
	if (mdp_guard || mdp_wedged)
		return ret;
	np = of_parse_phandle(dev->of_node, "mediatek,larb", 0);
	larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!larb)
		return ret;
	ret = mdp_start(larb, dev);
	platform_device_put(larb);
	if (ret)
		return ret;
	memset(vb2_plane_vaddr(vb, 0) + bytes, 0xa5, SZ_64K);
	if (!image_map_plane(&wr, dev, vb, bytes + SZ_64K, DMA_BIDIRECTIONAL)) {
		ret = -EAGAIN;
		goto unmap;
	}
	b.dst = aux ? intermediate : wr.addr;
	filter_frame = READ_ONCE(camera_nr);
	ret = run(ctx, &b);
	if (!ret && aux) {
		/* Scale the assembled frame once so all six tiles share
		 * the same filter phase across their boundaries. */
		struct transform t = {
			.src = { .width = width, .height = width * 9 / 16,
				 .pixelformat = V4L2_PIX_FMT_NV12 },
			.crop = { 0, 0, width, width * 9 / 16 },
			.dst = { .width = 1280, .height = 720, .sizeimage = bytes,
				 .pixelformat = V4L2_PIX_FMT_NV12 },
		};

		ret = image_mdp(&t, b.dst, wr.addr);
		if (ret == bytes)
			ret = 0;
		if (ret == -ETIMEDOUT || quarantined)
			mdp_wedged = true;
	}
	if (mdp_wedged) {
		__module_get(THIS_MODULE);
		return -EHWPOISON;
	}
unmap:
	image_unmap(&wr);
	mdp_close();
	if (!ret && memchr_inv(vb2_plane_vaddr(vb, 0) + bytes, 0xa5, SZ_64K))
		ret = -EOVERFLOW;
	if (!ret) {
		camera_nv12_frames++;
		if (filter_frame)
			filtered_frames++;
	}
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_camera_hist);
