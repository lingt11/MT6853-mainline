/* SPDX-License-Identifier: GPL-2.0-only */
/* CAMSV RAW10 to limited range BT.601. Share chroma across one Bayer cell. */
static u8 curve[3][1024];

static void init_curve(void)
{
	for (int i = 0; i < 1024; i++) {
		int v = max(i - 64, 0);

		curve[0][i] = scene ? min(255UL, int_sqrt(v * 117)) : i >> 2;
		curve[1][i] = scene ? min(255UL, int_sqrt(v * 68)) : i >> 2;
		curve[2][i] = scene ? min(255UL, int_sqrt(v * 126)) : i >> 2;
	}
}

static inline void yuv_cell(u8 *dst, u8 *uv, int g0, int a, int b, int g1, bool rear, unsigned int stride)
{
	int r = curve[0][rear ? a : b], blue = curve[2][rear ? b : a];
	int x = curve[1][g0], y = curve[1][g1], g = (x + y + 1) / 2;
	int base = 16 * 256 + 128 + 66 * r + 25 * blue;
	int luma = (base + 129 * g) >> 8;
	int u = (32896 - 38 * r - 74 * g + 112 * blue) >> 8;
	int v = (32896 + 112 * r - 94 * g - 18 * blue) >> 8;

	dst[0] = (base + 129 * x) >> 8;
	if (uv) {
		dst[1] = dst[stride] = luma;
		dst[stride + 1] = (base + 129 * y) >> 8;
		uv[0] = u;
		uv[1] = v;
		return;
	}
	dst[2] = luma;
	dst[stride] = luma;
	dst[stride + 2] = (base + 129 * y) >> 8;
	dst[1] = dst[stride + 1] = u;
	dst[3] = dst[stride + 3] = v;
}

static void make_yuv(u8 *dst, const u8 *src, bool rear, bool nv12)
{
	int w = full_hd ? 1920 : 1280, h = full_hd ? 1080 : 720;
	u8 *uv = nv12 ? dst + w * h : NULL;
	int stride = nv12 ? w : w * 2;

	for (int y = 0; y < h; y += 2) {
		for (int x = 0; x < w; x += 4) {
			const u8 *p = src + w * 5 / 4;

			yuv_cell(dst, uv, src[0] | ((src[1] & 3) << 8),
				  (src[1] >> 2) | ((src[2] & 15) << 6),
				  p[0] | ((p[1] & 3) << 8),
				  (p[1] >> 2) | ((p[2] & 15) << 6), rear, stride);
			yuv_cell(dst + (nv12 ? 2 : 4), uv ? uv + 2 : NULL,
				  (src[2] >> 4) | ((src[3] & 63) << 4),
				  (src[3] >> 6) | (src[4] << 2),
				  (p[2] >> 4) | ((p[3] & 63) << 4),
				  (p[3] >> 6) | (p[4] << 2), rear, stride);
			src += 5;
			dst += nv12 ? 4 : 8;
			if (uv)
				uv += 4;
		}
		dst += stride;
		src += w * 5 / 4;
	}
}

/* CAM2 RAW10 is a little-endian stream of four photosites per five bytes. */
static inline int wide_sample(const u8 *row, unsigned int x)
{
	unsigned int off = x * 10;

	row += off >> 3;
	return ((row[0] | (row[1] << 8)) >> (off & 7)) & 1023;
}

/* Preserve horizontal FOV. Scale a 1632x918 strip to 1280x720 by Bayer
 * cells. Starting at odd row 153 changes BGGR to GRBG.
 */
static void make_wide_yuv(u8 *dst, const u8 *src, bool macro, bool nv12)
{
	u8 *uv = nv12 ? dst + 1280 * 720 : NULL;
	unsigned int stride = nv12 ? 1280 : 2560;

	for (unsigned int y = 0; y < 360; y++) {
		const u8 *a = src + 4096 * y, *b = a + 2048;

		for (unsigned int x = 0; x < 640; x++) {
			unsigned int sx = macro ? 2 * ((x * 5 + 2) / 4) : 2 * ((x * 51 + 25) / 40);

			yuv_cell(dst, uv, wide_sample(a, sx), wide_sample(a, sx + 1),
				 wide_sample(b, sx), wide_sample(b, sx + 1), true, stride);
			dst += nv12 ? 2 : 4;
			if (uv)
				uv += 2;
		}
		dst += stride;
	}
}
