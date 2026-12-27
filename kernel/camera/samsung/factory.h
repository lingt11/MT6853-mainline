/* SPDX-License-Identifier: GPL-2.0-only */
/* Cannon OFILM Xiaomi 2A record, big-endian. Never retain module IDs. */
static int infinity_code, macro_code;
static bool factory_af, factory_wb;
enum factory_module { GM1ST, FRONT_3L6, WIDE_OV8856, MACRO_HI259 };
#include "shading.h"
struct factory_color {
	u32 red, blue;
};

/* Bound to the soldered module, never just the shared bus address.
 * Only cache validated records, retry missing ones on the next stream. */
static struct factory_color colors[4];
static unsigned int factory_wb_mask;
module_param(factory_wb_mask, uint, 0444);
static void start_balance(const struct factory_color *color);
module_param(factory_af, bool, 0444);
module_param(factory_wb, bool, 0444);

static void read_focus(struct i2c_adapter *ad)
{
	factory_af = false;
	if (read_byte(ad, 0x50, 0x42) == 1) {
		infinity_code = get_id(ad, 0x50, 0x4c);
		macro_code = get_id(ad, 0x50, 0x48);
		factory_af = infinity_code >= 320 && macro_code <= 800 &&
			macro_code - infinity_code >= 80 &&
			infinity_code == get_id(ad, 0x50, 0x4c) &&
			macro_code == get_id(ad, 0x50, 0x48);
	}
}

static void read_color(struct i2c_adapter *ad, enum factory_module module)
{
	struct factory_color *color = &colors[module];
	u16 addr = module == GM1ST || module == WIDE_OV8856 ? 0x50 : 0x51;
	u32 sum = 0, c[8], reference_r, reference_b;
	u8 wb[20];

	if (!scene || !standard || !hd_frames)
		return;
	load_shading(ad, addr, module);
	if (factory_wb_mask & BIT(module)) {
		start_balance(color);
		return;
	}
	if (read_byte(ad, addr, 0x62) != 1)
		return;
	for (int i = 0; i < ARRAY_SIZE(wb); i++) {
		int val = read_byte(ad, addr, 0x63 + i);

		if (val < 0)
			return;
		wb[i] = val;
		if (i < 19)
			sum += val;
	}
	if (wb[0] != 16 || sum % 255 + 1 != wb[19])
		return;
	for (int i = 0; i < 8; i++) {
		c[i] = wb[3 + i * 2] * 256 + wb[4 + i * 2];
		if (c[i] < 32 || c[i] > 1023)
			return;
	}
	/* Unit and golden R/Gr/Gb/B. Reject implausible golden ratios. */
	if (abs((int)c[1] - (int)c[2]) > 16 || abs((int)c[5] - (int)c[6]) > 16)
		return;
	reference_r = (c[1] + c[2]) * 128 / c[0];
	reference_b = (c[1] + c[2]) * 128 / c[3];
	/* Front factory red can exceed 2x. Compare before clipping to Q8 controls. */
	if (reference_r < 128 || reference_r > (module == FRONT_3L6 ? 576 : 512) ||
	    reference_b < 128 || reference_b > 512 ||
	    abs((int)reference_r - (int)((c[5] + c[6]) * 128 / c[4])) >= 64 ||
	    abs((int)reference_b - (int)((c[5] + c[6]) * 128 / c[7])) >= 64)
		return;
	color->red = min(reference_r, 512U);
	color->blue = reference_b;
	factory_wb_mask |= BIT(module);
	if (module == GM1ST)
		factory_wb = true;
	start_balance(color);
}
