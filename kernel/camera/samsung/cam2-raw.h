/* SPDX-License-Identifier: GPL-2.0-only */
/* Both CAM2 sensors start at BGGR. queue_hd selects pairs of rows
 * starting at an odd line, so the packed result is GRBG like GM1ST.
 * Each Bayer pair occupies 20 consecutive bits in CAMSV memory.
 */
static inline u32 cam2_pair(const u8 *row, u32 cell)
{
	const u8 *p = row + cell * 5 / 2;
	u32 v = p[0] | (p[1] << 8) | (p[2] << 16);

	return (v >> ((cell & 1) * 4)) & 0xfffff;
}

static inline u32 cam2_cell(u32 x, bool macro)
{
	return macro ? (x * 5 + 2) / 4 : (x * 51 + 25) / 40;
}

/* Shrink 720 private rows in place. The source index never trails x,
 * and the output pitch is smaller. Fetch both pairs before overwriting
 * any bytes, including the first five bytes shared by both views.
 */
static void cam2_compact(u8 *buf, bool macro)
{
	u8 *dst = buf;

	for (u32 y = 0; y < 720; y++) {
		const u8 *row = buf + y * 2048;

		for (u32 x = 0; x < 640; x += 2) {
			u32 a = cam2_pair(row, cam2_cell(x, macro));
			u32 b = cam2_pair(row, cam2_cell(x + 1, macro));

			dst[0] = a;
			dst[1] = a >> 8;
			dst[2] = (a >> 16) | (b << 4);
			dst[3] = b >> 4;
			dst[4] = b >> 12;
			dst += 5;
		}
	}
}
