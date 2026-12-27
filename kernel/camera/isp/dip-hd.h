// SPDX-License-Identifier: GPL-2.0-only
/* A strip starts on a four-pixel RAW10 boundary and retains Bayer phase.
 * Never put a camera or vb2 address into a DIP descriptor.
 */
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
static void crzo_store(struct cannon_dip *dip, u8 *dst, unsigned int x, bool nv12)
{
#ifdef CONFIG_KERNEL_MODE_NEON
	if (may_use_simd()) {
		const u8 *src = dip->strip_cache + (x ? 2 * CRZO_OVERLAP : 0);

		scoped_ksimd() {
			for (unsigned int y = 0; y < CRZO_HEIGHT; y += 2) {
				unsigned int pos = y * HD_Y_STRIDE + x;
				u8 *uv = dst + HD_Y_SIZE + y / 2 * HD_Y_STRIDE + x;

				memcpy(dip->strip_cache, dip->nv12.cpu + y * CRZO_PITCH,
					       2 * CRZO_PITCH);
				crzo_neon_pair(src,
					       dst + (nv12 ? pos : 2 * pos), uv, nv12);
			}
		}
		return;
	}
#endif
	for (unsigned int y = 0; y < CRZO_HEIGHT; y += 2) {
		u8 *a = dip->strip_cache + (x ? 2 * CRZO_OVERLAP : 0);
		const u8 *b = a + CRZO_PITCH;
		unsigned int pos = y * HD_Y_STRIDE + x;
		u8 *uv = dst + HD_Y_SIZE + y / 2 * HD_Y_STRIDE + x;

		memcpy(dip->strip_cache, dip->nv12.cpu + y * CRZO_PITCH, 2 * CRZO_PITCH);
		if (nv12) {
			for (unsigned int i = 0; i < HD_HALF; i++) {
				dst[pos + i] = limited_y(a[2 * i]);
				dst[pos + HD_Y_STRIDE + i] = limited_y(b[2 * i]);
				uv[i] = limited_c((a[2 * i + 1] + b[2 * i + 1] + 1) / 2);
			}
		} else {
			for (unsigned int i = 0; i < 2 * HD_HALF; i += 2) {
				unsigned int off = 2 * pos + i;

				dst[off] = limited_y(a[i]);
				dst[off + 1] = limited_c(a[i + 1]);
				dst[off + 2 * HD_Y_STRIDE] = limited_y(b[i]);
				dst[off + 2 * HD_Y_STRIDE + 1] = limited_c(b[i + 1]);
			}
		}
	}
}

static int dip_convert(const u8 *src, size_t bytes, u8 *dst, size_t capacity)
{
	struct cannon_dip *dip;
	int ret = -EINVAL;

	mutex_lock(&dip_lock);
	dip = stream;
	if (!dip || dip->failed || dip->quarantined || !src || !dst ||
	    bytes != HD_RAW_STRIDE * CRZO_HEIGHT ||
	    capacity < (stream_nv12 ? HD_Y_SIZE * 3 / 2 : HD_Y_SIZE * 2))
		goto out;

	/* One private frame, two overlapping IMGI windows. dip_process()
	 * checks the selected span before submission and waits for idle
	 * before the next descriptor update.
	 */
	if (dip->layout.plane[0].pitch != HD_RAW_STRIDE ||
	    dip->layout.input_size != bytes)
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
		crzo_store(dip, dst, x, stream_nv12);
	}
out:
	mutex_unlock(&dip_lock);
	return ret;
}
