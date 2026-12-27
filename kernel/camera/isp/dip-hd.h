// SPDX-License-Identifier: GPL-2.0-only
/* A strip starts on a four-pixel RAW10 boundary and retains Bayer phase.
 * Only the leased, domain-checked CAMSV path can bypass IMGI staging.
 */
#include "dip-mdp.h"

/* Scale the two chromatic rows of the signed Q9 demosaic correction.
 * The common pre-DM attenuation and green row remain unchanged. */
int cannon_dip_balance(u32 red, u32 blue)
{
	guard(mutex)(&dip_lock);
	if (!stream || stream->failed || stream->quarantined || !dip_idle(stream))
		return -EBUSY;
	if (red < 128 || red > 512 || blue < 128 || blue > 512)
		return -ERANGE;
	for (int i = 0; i + 5 < ARRAY_SIZE(stream->regs); i++) {
		if (stream->regs[i].offset != 0x3040)
			continue;
		stream->regs[i].value = ((-4U * red & 0x1fff) << 16) | (6 * red);
		stream->regs[i+4].value = (-4U * blue & 0x1fff) << 16;
		stream->regs[i+5].value = 6 * blue;
		for (int j = 0; j < 6; j++)
			stream->cq->ccm[j] = cpu_to_le32(stream->regs[i+j].value);
		return 0;
	}
	return -ENODEV;
}
EXPORT_SYMBOL_GPL(cannon_dip_balance);

#define HD_RAW_STRIDE (2 * HD_HALF * 5 / 4)
#define HD_Y_STRIDE (2 * HD_HALF)
#define HD_Y_SIZE (HD_Y_STRIDE * CRZO_HEIGHT)

#ifdef CONFIG_KERNEL_MODE_NEON
#include "dip-neon.h"
#endif

static inline u8 limited_y(unsigned int y)
{
	return 16 + (y * 219 + 127) / 255;
}

static inline u8 limited_c(unsigned int c)
{
	return 16 + (c * 224 + 127) / 255;
}

/* CRZO delivers full-range YUYV. Both V4L2 formats advertise limited
 * BT.601. NV12 shares each pair of chroma samples across two rows.
 */
static void crzo_store(struct cannon_dip *dip, const u8 *plane, u8 *dst, u32 x, bool nv12,
		       u32 width, u32 height, u32 top, u32 rows, u32 skip, u32 crop)
{
#ifdef CONFIG_KERNEL_MODE_NEON
	if (may_use_simd()) {
		const u8 *src = dip->strip_cache + 2 * crop;

		scoped_ksimd() {
			for (unsigned int y = 0; y < rows; y += 2) {
				unsigned int pos = (top + y) * width + x;
				u8 *uv = dst + (width * height) + (top + y) / 2 * width + x;

				memcpy(dip->strip_cache, plane + (skip + y) * CRZO_PITCH,
					       2 * CRZO_PITCH);
				crzo_neon_pair(src,
					       dst + (nv12 ? pos : 2 * pos), uv, nv12, width);
			}
		}
		return;
	}
#endif
	for (unsigned int y = 0; y < rows; y += 2) {
		u8 *a = dip->strip_cache + 2 * crop;
		const u8 *b = a + CRZO_PITCH;
		unsigned int pos = (top + y) * width + x;
		u8 *uv = dst + (width * height) + (top + y) / 2 * width + x;

		memcpy(dip->strip_cache, plane + (skip + y) * CRZO_PITCH, 2 * CRZO_PITCH);
		if (nv12) {
			for (unsigned int i = 0; i < HD_HALF; i++) {
				dst[pos + i] = limited_y(a[2 * i]);
				dst[pos + width + i] = limited_y(b[2 * i]);
				uv[i] = limited_c((a[2 * i + 1] + b[2 * i + 1] + 1) / 2);
			}
		} else {
			for (unsigned int i = 0; i < 2 * HD_HALF; i += 2) {
				unsigned int off = 2 * pos + i;

				dst[off] = limited_y(a[i]);
				dst[off + 1] = limited_c(a[i + 1]);
				dst[off + 2 * width] = limited_y(b[i]);
				dst[off + 2 * width + 1] = limited_c(b[i + 1]);
			}
		}
	}
}

/* One outstanding store owns the completed plane and strip cache.
 * The submitting thread prepares IMGI and runs the next DIP job on
 * the other plane. Join before reuse, software fallback or STREAMOFF.
 */
struct dip_store {
	struct work_struct work;
	const struct cannon_blit *blit;
	dma_addr_t packed;
	int err;
	struct cannon_dip *dip;
	u8 *dst;
	const u8 *plane;
	u32 x, top, skip, crop;
	bool nv12;
};

static void dip_store_work(struct work_struct *work)
{
	struct dip_store *s = container_of(work, struct dip_store, work);

	if (s->blit) {
		s->err = s->blit->strip(s->packed + s->skip * CRZO_PITCH, s->blit->dst, s->x, s->crop,
				       s->blit->width, s->top, s->blit->hist);
		return;
	}
	crzo_store(s->dip, s->plane, s->dst, s->x, s->nv12, 3840, 2160,
		   s->top, 2160, s->skip, s->crop);
}

static void dip_swap_output(struct cannon_dip *dip)
{
	swap(dip->nv12, dip->back);
	dip->regs[ARRAY_SIZE(dip_fields)].value = lower_32_bits(dip->nv12.dma);
	dip->regs[2 * ARRAY_SIZE(dip_fields)].value =
		lower_32_bits(dip->nv12.dma + dip->layout.uv_offset);
}

/* FHD retains 640x540 per tile. UHD uses full-height 640x2160 strips.
 * Each inner edge has at least 32 pixels of Bayer context.
 * The leased slot uses the same geometry with the CAMSV row pitch.
 */
static int dip_tiled(struct cannon_dip *dip, const u8 *src, u8 *dst, u32 width, u32 height,
		     const struct cannon_blit *blit)
{
	struct dip_crzo_tile *tile = (void *)dip->tiles;
	const u32 pitch = dip->layout.plane[0].pitch, stride = width * 5 / 4;
	const u32 rows = dip->layout.plane[0].rows;
	const bool aux = cam2_width(width);
	const u32 step = aux ? 544 : HD_HALF;
	const u32 visible = aux ? cam2_split(width) : width == 1920 ? 540 : height;
	const u32 bytes = CRZO_WIDTH * 5 / 4;
	struct dip_store store = { .blit = blit, .dip = dip, .dst = dst, .nv12 = stream_nv12 };
	const u32 input = dip->regs[0].value;
	bool pipeline = (blit || width == 3840) && cpu_online(7);
	int ret = 0;

	if (pipeline && !dip->back.cpu &&
	    dip_alloc_buffer(dip, &dip->back, dip->layout.output_size))
		pipeline = false;
	if (!pipeline && blit)
		return -EAGAIN;
	if (pipeline)
		INIT_WORK_ONSTACK(&store.work, dip_store_work);
	tile->raw_offset = 0;
	for (u32 top = 0; top < height; top += visible) {
		u32 first = clamp_t(int, (int)top - 90, 0, height - rows);

		for (u32 x = 0; x < width; x += step) {
			/* Anchor the last tile at the right edge. Keep each
			 * starting column aligned to a packed RAW10 group. */
			u32 crop = !x ? 0 : x + step >= width ?
				CRZO_WIDTH - (width - x) : (CRZO_WIDTH - step) / 2;
			u32 left = (x - crop) * 5 / 4;

			if (dip->camsv) {
				/* Both tile rows stay inside the visible crop. */
				u32 offset = dip->camera_offset + left;

				dip->regs[0].value = input + first * dip->camera_pitch;
				if (offset + bytes > (width == 3840 ? 5000 : stride)) {
					ret = -ERANGE;
					goto out;
				}
				tile->raw_offset = cpu_to_le32(offset);
			} else {
				const u8 *row = src + first * stride + left;

				for (u32 y = 0; y < rows; y++)
					memcpy(dip->raw.cpu + y * pitch, row + y * stride, bytes);
			}
			ret = dip_process(dip);
			if (ret) {
				dip->failed = true;
				goto out;
			}
			if (pipeline) {
				flush_work(&store.work);
				if (store.err)
					goto out;
				store.packed = dip->nv12.dma;
				store.plane = dip->nv12.cpu;
				store.x = x;
				store.top = top;
				store.skip = top - first;
				store.crop = crop;
				dip_swap_output(dip);
				queue_work_on(blit && cpu_online(5) ? 5 : 7, system_highpri_wq, &store.work);
				continue;
			}
			crzo_store(dip, dip->nv12.cpu, dst, x, stream_nv12, width, height,
				   top, visible, top - first, crop);
		}
	}
out:
	if (pipeline) {
		flush_work(&store.work);
		destroy_work_on_stack(&store.work);
		ret = ret ?: store.err;
	}
	return ret;
}

static int dip_blit(void *src, const struct cannon_blit *blit)
{
	/* G2CX converts to limited BT.601 before WROT. The high half
	 * of the second word adds 64 in the ten-bit luma domain. */
	static const u32 limited[] = {
		0x01020083, 0x00400032, 0x076b07b5, 0x00e0, 0x074400e0, 0x07dc,
	};
	int ret;

	static_assert(ARRAY_SIZE(limited) == ARRAY_SIZE(g2c_d1));
	for (int i = 0; i <= ARRAY_SIZE(stream->regs) - ARRAY_SIZE(limited); i++)
		if (stream->regs[i].offset == 0x4180) {
			for (int j = 0; j < ARRAY_SIZE(limited); j++)
				stream->regs[i + j].value = limited[j];
			ret = dip_tiled(stream, src, NULL, blit->width, blit->width * 9 / 16, blit);
			for (int j = 0; j < ARRAY_SIZE(limited); j++)
				stream->regs[i + j].value = g2c_d1[j];
			return ret;
		}
	return -EINVAL;
}

static int dip_nv12(const u8 *src, size_t bytes, struct vb2_buffer *vb)
{
	typeof(&cannon_camera_hist) run;
	int ret;

	guard(mutex)(&dip_lock);
	if (!stream || !stream_nv12 || stream->quarantined || stream->failed ||
	    !src || !vb || bytes != 4800U * 2160 || stream->layout.plane[0].rows != 2160)
		return -EINVAL;
	run = symbol_get(cannon_camera_hist);
	if (!run)
		return -ENODEV;
	ret = run(stream->dev, vb, dip_blit, (void *)src, 3840, 0, NULL);
	symbol_put(cannon_camera_hist);
	if (ret == -EHWPOISON)
		dip_quarantine(stream, ret);
	return ret;
}

static unsigned long camsv_direct_frames;
module_param(camsv_direct_frames, ulong, 0444);

/* The mapping driver checks every IOVA page at allocation. Hold the
 * CAMSV slot until the final DIP event and LARB drain, including on
 * fallback. Leave both domains pinned if hardware cannot be stopped.
 */
int cannon_camera_window(struct device *owner, dma_addr_t dma, size_t capacity,
		     struct vb2_buffer *vb, u32 width, u32 *hist, u32 left, u32 top)
{
	typeof(&cannon_camera_hist) run;
	struct dip_crzo_tile *tile;
	struct cannon_dip *dip;
	struct iommu_domain *domain;
	u32 base, stride, input;
	const bool aux = cam2_width(width);
	const u32 pitch = aux ? 2048 : width == 3840 ? 5056 : width * 5 / 4;
	const u32 first = aux ? (width == 1632 ? 153 : 151) : width == 3840 ? top : 0;
	const u32 pixels = width * (width * 9 / 16);
	const u32 size = pitch * (first + width * 9 / 16);
	int ret;

	guard(mutex)(&dip_lock);
	dip = stream;
	if (width == 3840 ? (top > 840 || left > 160 || (top & 1) || (left & 15)) :
			    (top || left))
		return -EINVAL;
	if (!dip || !stream_nv12 || dip->failed || dip->quarantined ||
	    (!aux && width != 1280 && width != 1920 && width != 3840) ||
	    dip->layout.plane[0].rows != (width == 3840 ? 2160 : 720) || !vb || !owner ||
	    !dma || !IS_ALIGNED(dma, PAGE_SIZE) || capacity < size ||
	    dma > U32_MAX - size)
		return -EINVAL;
	domain = iommu_get_domain_for_dev(owner);
	if (!domain || !iommu_is_dma_domain(domain) ||
	    domain != iommu_get_domain_for_dev(dip->dev))
		return -EXDEV;
	/* CAM2 starts at BGGR. An odd top row selects GRBG and
	 * preserves the full horizontal field for the hardware scaler. */
	if (aux) {
		if (!dip->cam2.cpu && dip_alloc_buffer(dip, &dip->cam2, 1632 * 918 * 3 / 2))
			return -ENOMEM;
		memset(dip->cam2.cpu + pixels * 3 / 2, 0xa5, SZ_64K);
	}
	run = symbol_get(cannon_camera_hist);
	if (!run)
		return -ENODEV;
	tile = (void *)dip->tiles;
	base = dip->regs[0].value;
	stride = dip->regs[4].value;
	input = lower_32_bits(dma) + first * pitch;
	dip->camera_pitch = pitch;
	dip->camera_offset = left * 5 / 4;
	dip->regs[0].value = input;
	dip->regs[4].value = (stride & ~DIP_FIELD) | pitch;
	dip->cq->planes[0].stride = cpu_to_le32(dip->regs[4].value);
	dip->camsv = true;
	ret = run(dip->dev, vb, dip_blit, NULL, width, aux ? dip->cam2.dma : 0, hist);
	symbol_put(cannon_camera_hist);
	if (ret == -EHWPOISON || dip->quarantined || !dip_idle(dip) ||
	    readl(dip->base + DIP_DMA_EN1) || readl(dip->base + DIP_DMA_EN2)) {
		dip_quarantine(dip, -EIO);
		return -EHWPOISON;
	}

	/* Restore both the hardware and the templates before releasing
	 * the lease. The next job may use the private packed input. */
	dip->camsv = false;
	tile->raw_offset = 0;
	dip->regs[0].value = base;
	dip->regs[4].value = stride;
	dip->cq->planes[0].stride = cpu_to_le32(stride);
	writel(base, dip->base + DIP_IMGI);
	writel(0, dip->base + DIP_IMGI + 4);
	writel(stride, dip->base + DIP_IMGI + DIP_STRIDE);
	if (readl(dip->base + DIP_IMGI) != base) {
		dip_quarantine(dip, -EIO);
		return -EHWPOISON;
	}
	if (aux && memchr_inv(dip->cam2.cpu + pixels * 3 / 2, 0xa5, SZ_64K))
		return -EOVERFLOW;
	if (!ret)
		camsv_direct_frames++;
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_camera_window);

static int dip_convert(const u8 *src, size_t bytes, u8 *dst, size_t capacity)
{
	struct cannon_dip *dip;
	int ret = -EINVAL;

	mutex_lock(&dip_lock);
	dip = stream;
	if (!dip || dip->failed || dip->quarantined || !src || !dst)
		goto out;

	/* One private frame, two overlapping IMGI windows. dip_process()
	 * checks the selected span before submission and waits for idle
	 * before the next descriptor update.
	 */
	if (dip->layout.plane[0].rows == 2160) {
		if (bytes == 4800U * 2160 && capacity >= 3840U * 2160 * (stream_nv12 ? 3 : 4) / 2)
			ret = dip_tiled(dip, src, dst, 3840, 2160, NULL);
		goto out;
	}
	if (dip->layout.plane[0].pitch != HD_RAW_STRIDE ||
	    dip->layout.input_size != HD_RAW_STRIDE * CRZO_HEIGHT)
		goto out;
	if (bytes == 2400U * 1080) {
		u32 width = 1920;
		u32 height = width * 9 / 16;

		if (capacity >= width * height * (stream_nv12 ? 3 : 4) / 2)
			ret = dip_tiled(dip, src, dst, width, height, NULL);
		goto out;
	}
	if (bytes != dip->layout.input_size ||
	    capacity < (stream_nv12 ? HD_Y_SIZE * 3 / 2 : HD_Y_SIZE * 2))
		goto out;
	memcpy(dip->raw.cpu, src, bytes);
	for (unsigned int x = 0; x < HD_Y_STRIDE; x += HD_HALF) {
		struct dip_crzo_tile *tile = (void *)dip->tiles;
		const unsigned int right = HD_RAW_STRIDE - CRZO_WIDTH * 5 / 4;

		BUILD_BUG_ON(right % 4);
		tile->raw_offset = cpu_to_le32(x ? right : 0);
		ret = dip_process(dip);
		if (ret) {
			/* The caller replaces the entire frame, including a
			 * previously completed left strip, from its RAW copy.
			 */
			dip->failed = true;
			break;
		}
		crzo_store(dip, dip->nv12.cpu, dst, x, stream_nv12, HD_Y_STRIDE, CRZO_HEIGHT,
			   0, CRZO_HEIGHT, 0, x ? CRZO_OVERLAP : 0);
	}
out:
	mutex_unlock(&dip_lock);
	return ret;
}
