/* SPDX-License-Identifier: GPL-2.0-only */
/* GM1ST OFILM Xiaomi 2A record, big-endian. Never retain module IDs. */
static int infinity_code, macro_code;
static bool factory_af, factory_wb;
static u32 reference_r, reference_b;
module_param(factory_af, bool, 0444);
module_param(factory_wb, bool, 0444);

static void read_factory(struct i2c_adapter *ad)
{
	u8 wb[20];
	u32 sum = 0, c[8];

	factory_af = factory_wb = false;
	if (read_byte(ad, 0x50, 0x42) == 1) {
		infinity_code = get_id(ad, 0x50, 0x4c);
		macro_code = get_id(ad, 0x50, 0x48);
		factory_af = infinity_code >= 320 && macro_code <= 800 &&
			macro_code - infinity_code >= 80 &&
			infinity_code == get_id(ad, 0x50, 0x4c) &&
			macro_code == get_id(ad, 0x50, 0x48);
	}
	if (read_byte(ad, 0x50, 0x62) != 1)
		return;
	for (int i = 0; i < ARRAY_SIZE(wb); i++) {
		int val = read_byte(ad, 0x50, 0x63 + i);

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
	factory_wb = reference_r >= 128 && reference_r <= 512 &&
		     reference_b >= 128 && reference_b <= 512 &&
		     abs((int)reference_r - (int)((c[5] + c[6]) * 128 / c[4])) < 64 &&
		     abs((int)reference_b - (int)((c[5] + c[6]) * 128 / c[7])) < 64;
}
