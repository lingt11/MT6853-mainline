/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_LAYOUT_H
#define CANNON_DIP_LAYOUT_H

/* MT6853 DIP1 linear byte dimensions. IMGI is CAMSV's tightly packed
 * RAW10, IMG3O and IMG3BO carry Y and interleaved UV respectively.
 * Do not use this geometry for the padded 2048-byte CAM2 streams.
 */
#define DIP_IMGI	0x200
#define DIP_IMG3O	0x890
#define DIP_IMG3BO	0x900
#define DIP_XSIZE	0x0c
#define DIP_YSIZE	0x10
#define DIP_STRIDE	0x14
#define DIP_FIELD	GENMASK(15, 0)

struct dip_plane {
	u16 reg;
	u16 row_bytes;
	u16 rows;
	u16 pitch;
};

struct dip_layout {
	struct dip_plane plane[3];
	u32 input_size;
	u32 uv_offset;
	u32 output_size;
};

static int dip_layout_init(struct dip_layout *layout, u32 width, u32 height)
{
	if (width != 1280 || height != 720)
		return -EINVAL;

	*layout = (struct dip_layout) {
		.plane = {
			{ DIP_IMGI, width * 5 / 4, height, width * 5 / 4 },
			{ DIP_IMG3O, width, height, width },
			{ DIP_IMG3BO, width, height / 2, width },
		},
		.input_size = width * 5 / 4 * height,
		.uv_offset = width * height,
		.output_size = width * height * 3 / 2,
	};
	return 0;
}

#endif
