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

static inline void yuyv_cell(u8 *dst, int g0, int a, int b, int g1, bool rear)
{
	int r = curve[0][rear ? a : b], blue = curve[2][rear ? b : a];
	int x = curve[1][g0], y = curve[1][g1], g = (x + y + 1) / 2;
	int base = 16 * 256 + 128 + 66 * r + 25 * blue;
	int luma = (base + 129 * g) >> 8;
	int u = (32896 - 38 * r - 74 * g + 112 * blue) >> 8;
	int v = (32896 + 112 * r - 94 * g - 18 * blue) >> 8;

	dst[0] = (base + 129 * x) >> 8;
	dst[2] = luma;
	dst[2560] = luma;
	dst[2562] = (base + 129 * y) >> 8;
	dst[1] = dst[2561] = u;
	dst[3] = dst[2563] = v;
}

static void make_yuyv(u8 *dst, const u8 *src, bool rear)
{
	for (int y = 0; y < 720; y += 2) {
		for (int x = 0; x < 1280; x += 4) {
			const u8 *p = src + 1600;

			yuyv_cell(dst, src[0] | ((src[1] & 3) << 8),
				  (src[1] >> 2) | ((src[2] & 15) << 6),
				  p[0] | ((p[1] & 3) << 8),
				  (p[1] >> 2) | ((p[2] & 15) << 6), rear);
			yuyv_cell(dst + 4, (src[2] >> 4) | ((src[3] & 63) << 4),
				  (src[3] >> 6) | (src[4] << 2),
				  (p[2] >> 4) | ((p[3] & 63) << 4),
				  (p[3] >> 6) | (p[4] << 2), rear);
			src += 5;
			dst += 8;
		}
		dst += 2560;
		src += 1600;
	}
}
