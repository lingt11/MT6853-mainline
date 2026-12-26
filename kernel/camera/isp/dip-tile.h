/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_TILE_H
#define CANNON_DIP_TILE_H

/* Linear RAW10 -> NV12, two horizontal tiles, no crop or resampling. The first
 * six words enable blocks. Variable sections follow in hardware order,
 * including chroma before luma. Do not publish this as a CQ descriptor.
 */
struct dip_tile {
	__le32 ctrl[6];
	__le32 c42_edge;
	__le32 dm_edge;
	struct {
		__le32 offset;
		__le32 size;
		__le32 origin;
	} uv, y;
	__le32 unpack;
};

struct dip_strip {
	struct dip_tile tdr;
	u16 raw_offset;
	u16 raw_bytes;
};

/* Keep software-only input windows outside the hardware TDR stream. */
static inline int dip_pack_tiles(struct dip_strip strips[2], const struct dip_layout *l,
				u32 pixel_id)
{
	const struct dip_plane *raw = &l->plane[0];
	const struct dip_plane *y = &l->plane[1];
	const struct dip_plane *uv = &l->plane[2];
	const u32 width = 640;
	const u32 words = sizeof(struct dip_tile) / sizeof(__le32);

	if (pixel_id > 3 || y->row_bytes != 1280 || y->rows != 720 ||
	    raw->rows != y->rows || raw->row_bytes != 1600 ||
	    uv->rows * 2 != y->rows || uv->row_bytes != y->row_bytes ||
	    raw->pitch != raw->row_bytes || y->pitch != y->row_bytes ||
	    uv->pitch != uv->row_bytes || l->input_size != raw->rows * raw->pitch ||
	    l->uv_offset != y->rows * y->pitch ||
	    l->output_size != l->uv_offset + uv->rows * uv->pitch)
		return -EINVAL;

	/* Default DM width limit 744, four neighbouring samples per side.
	 * Round the halo to 16 pixels for word-aligned RAW10 input windows.
	 */
	for (int i = 0; i < 2; i++) {
		u32 x = width * i;
		u32 edges = BIT(2) | BIT(3) | BIT(i);
		u32 last_irq = i ? BIT(5) : 0;

		strips[i].raw_offset = (i ? x - 16 : 0) * 5 / 4;
		strips[i].raw_bytes = (width + 16) * 5 / 4;
		strips[i].tdr = (struct dip_tile) {
			.ctrl = {
				/* C42, load size minus one, Bayer phase, last IRQ, edges */
				cpu_to_le32(BIT(31) | ((words - 1) << 12) |
					    (pixel_id << 6) | last_irq | edges),
				cpu_to_le32(BIT(26) | BIT(1)), /* DM, CCM */
				/* IMGI, IMG3O, IMG3BO, GGM, G2C */
				cpu_to_le32(BIT(13) | BIT(10) | BIT(8) | BIT(3) | BIT(0)),
				0,
				cpu_to_le32(BIT(25) | BIT(10)), /* WB, UNP */
				0,
			},
			.c42_edge = cpu_to_le32(edges),
			.dm_edge = cpu_to_le32(edges),
			/* Offsets are relative to each plane's own base address. */
			.uv.offset = cpu_to_le32(x),
			.y.offset = cpu_to_le32(x),
			.uv.size = cpu_to_le32(((uv->rows - 1) << 16) | (width - 1)),
			.y.size = cpu_to_le32(((y->rows - 1) << 16) | (width - 1)),
			/* RAW10 rows are an integral number of 32-bit words. */
			.unpack = 0,
		};
	}
	return 0;
}
#endif
