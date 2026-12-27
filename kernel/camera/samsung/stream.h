/* SPDX-License-Identifier: GPL-2.0-only */
struct samsung_reg { u16 reg, value; };
#include "standby.h"

static int send_reg(struct i2c_adapter *ad, u16 addr, u16 reg, u16 val, bool byte)
{
	u8 data[] = { reg >> 8, reg, byte ? val : val >> 8, val };
	struct i2c_msg m = { .addr = addr, .len = byte ? 3 : 4, .buf = data };
	int ret = i2c_transfer(ad, &m, 1);

	return ret == 1 ? 0 : ret < 0 ? ret : -EIO;
}

static int send_table(struct i2c_adapter *ad, u16 addr,
		      const struct samsung_reg *table, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int ret = send_reg(ad, addr, table[i].reg, table[i].value, false);

		if (ret)
			return ret;
	}
	return 0;
}

#define TABLE(t) send_table(ad, addr, t, ARRAY_SIZE(t))
#include "receiver.h"

static int samsung_start(struct device *dev, struct i2c_adapter *ad, u16 addr)
{
	static const struct samsung_reg gm_reset[] = {
		{ 0x6028, 0x4000 }, { 0, 0 }, { 0, 0xf8d1 }, { 0x6010, 1 },
	};
	static const struct samsung_reg front_reset[] = {
		{ 0x100, 3 }, { 0x100, 0 }, { 0, 0x40 }, { 0, 0x30c6 },
	};
	static const struct samsung_reg gm_single_vc[] = {
		/* Vendor single-image VC variant, omit the PDAF stream. */
		{ 0x6028, 0x4000 }, { 0x0d02, 1 }, { 0x0114, 0x0300 },
		{ 0x6214, 0xf9f0 }, { 0x6218, 0xf9f0 },
	};
	bool main = addr == 0x10;
	int ret, w, h, pat;
	u16 frame_lines = main ? (ultra_hd ? 9594 : full_hd ? 6396 : 6529) : 3268;

	if (read_byte(ad, addr, 0x100) != 0)
		return -EBUSY;
	ret = main ? TABLE(gm_reset) : TABLE(front_reset);
	if (ret)
		return ret;
	msleep(7);
	ret = main ? TABLE(reg_init) : TABLE(reg_init_3l6);
	if (!ret) {
		if (ultra_hd)
			ret = TABLE(reg_preview);
		else if (full_hd)
			ret = main ? TABLE(reg_fhd_s5kgm1stofilm) : TABLE(reg_fhd_s5k3l6ofilm);
		else if (hd_frames)
			ret = main ? TABLE(reg_slim_video) : TABLE(reg_hs_video);
		else
			ret = main ? TABLE(reg_preview) : TABLE(reg_cap_3l6);
	}
	/* GM1ST full field: 482 MHz / 5024 / 9594 = 10 fps. */
	if (!ret && hd_frames)
		ret = send_reg(ad, addr, 0x340, frame_lines, false);
	if (!ret && hd_frames && (get_id(ad, addr, 0x340) != frame_lines ||
				    get_id(ad, addr, 0x342) != (main ? (ultra_hd ? 5024 : 2512) : 4896)))
		return -EIO;
	if (!ret && main)
		ret = send_table(ad, addr, gm_single_vc, ARRAY_SIZE(gm_single_vc));
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x600, 0, false);
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x0202, line_count, false);
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x0204, gain_code, false);
	if (ret)
		return ret;
	if (get_id(ad, addr, 0x0202) != line_count ||
	    get_id(ad, addr, 0x0204) != gain_code)
		return -EIO;
	w = get_id(ad, addr, 0x34c);
	h = get_id(ad, addr, 0x34e);
	pat = get_id(ad, addr, 0x600);
	dev_dbg(dev, "Samsung sensor %dx%d\n", w, h);
	if (pat != 0 || w != (ultra_hd ? 4000 : full_hd ? 1920 : hd_frames ? 1280 : main ? 4000 : 4208) ||
	    h != (ultra_hd ? 3000 : full_hd ? 1080 : hd_frames ? 720 : main ? 3000 : 3120) ||
	    read_byte(ad, addr, 0x100) != 0)
		return -EINVAL;
	return open_link(dev, ad, addr);
}
#undef TABLE
