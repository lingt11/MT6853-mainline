/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_TILE_H
#define CANNON_DIP_TILE_H

/* Linear RAW10 -> NV12, two horizontal tiles, full-frame crop and chroma resampling. The first
 * six words enable blocks. Variable sections follow in hardware order,
 * including chroma before luma. Do not publish this as a CQ descriptor.
 */
struct dip_tile {
	__le32 ctrl[6];
	__le32 c42_edge;
	__le32 crop_x, crop_y;
	__le32 crsp_x_width, crsp_height, crsp_crop_x, crsp_crop_y;
	__le32 dm_edge;
	struct {
		__le32 offset;
		__le32 size;
		__le32 origin;
	} uv, y;
	__le32 raw_offset;
	__le32 raw_size;
	__le32 unpack;
};

static inline int dip_pack_tiles(struct dip_tile tiles[2], const struct dip_layout *l,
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
	 * IMGI reads whole words, UNP selects the exact RAW10 bit range.
	 */
	for (int i = 0; i < 2; i++) {
		u32 x = width * i;
		u32 edges = BIT(2) | BIT(3) | BIT(i);
		u32 last_irq = i ? BIT(5) : 0;
		u32 first_bit = (i ? x - 4 : 0) * 10;
		u32 end_bit = first_bit + (width + 4) * 10;
		u32 raw_offset = (first_bit / 32) * 4;
		u32 raw_bytes = ((end_bit + 31) / 32) * 4 - raw_offset;

		if (raw_offset + raw_bytes > raw->row_bytes ||
		    ((raw_offset | raw_bytes) & 3))
			return -EINVAL;
		tiles[i] = (struct dip_tile) {
			.ctrl = {
				/* load size minus one, Bayer phase, last IRQ, edges */
				cpu_to_le32(((words - 1) << 12) |
					    (pixel_id << 6) | last_irq | edges),
				/* DM, CRSP, CRP, CCM and C42_D2 */
				cpu_to_le32(BIT(26) | BIT(16) | BIT(12) | BIT(1) | BIT(0)),
				/* IMGI, IMG3O, IMG3BO, GGM, G2C */
				cpu_to_le32(BIT(13) | BIT(10) | BIT(8) | BIT(3) | BIT(0)),
				cpu_to_le32(BIT(8)), /* PLNW1 */
				cpu_to_le32(BIT(10)), /* UNP, bypass untuned WB */
				0,
			},
			.c42_edge = cpu_to_le32(edges),
			/* Crop windows are local. Only the DMA bases advance. */
			.crop_x = cpu_to_le32((width - 1) << 16),
			.crop_y = cpu_to_le32((y->rows - 1) << 16),
			.crsp_x_width = cpu_to_le32(width << 16),
			.crsp_height = cpu_to_le32(y->rows),
			.crsp_crop_x = cpu_to_le32(width - 1),
			.crsp_crop_y = cpu_to_le32(y->rows - 1),
			.dm_edge = cpu_to_le32(edges),
			/* Offsets are relative to each plane's own base address. */
			.uv.offset = cpu_to_le32(x),
			.y.offset = cpu_to_le32(x),
			.uv.size = cpu_to_le32(((uv->rows - 1) << 16) | (width - 1)),
			.y.size = cpu_to_le32(((y->rows - 1) << 16) | (width - 1)),
			.raw_offset = cpu_to_le32(raw_offset),
			.raw_size = cpu_to_le32(((raw->rows - 1) << 16) | (raw_bytes - 1)),
			/* Exclusive end bit modulo 32, then first bit. */
			.unpack = cpu_to_le32(((end_bit & 31) << 16) | (first_bit & 31)),
		};
	}
	return 0;
}
#endif
