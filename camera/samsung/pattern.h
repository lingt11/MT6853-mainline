/* SPDX-License-Identifier: GPL-2.0-only */
static bool bars;
module_param(bars, bool, 0400);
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
static int samsung_stream(struct device *dev, struct i2c_adapter *ad, u16 addr);
#include "receiver.h"

static int samsung_bars(struct device *dev, struct i2c_adapter *ad, u16 addr)
{
	static const struct samsung_reg gm_reset[] = {
		{ 0x6028, 0x4000 }, { 0, 0 }, { 0, 0xf8d1 }, { 0x6010, 1 },
	};
	static const struct samsung_reg front_reset[] = {
		{ 0x100, 3 }, { 0x100, 0 }, { 0, 0x40 }, { 0, 0x30c6 },
	};
	static const struct samsung_reg front_pattern[] = {
		{ 0x3202, 128 }, { 0x3204, 128 }, { 0x3206, 128 }, { 0x3208, 128 },
		{ 0x3232, 0 }, { 0x3234, 0 }, { 0x32a0, 256 }, { 0x3300, 1 },
		{ 0x3400, 1 }, { 0x3402, 0x4e00 }, { 0x3268, 0 }, { 0x0600, 2 },
	};
	static const struct samsung_reg gm_pattern[] = {
		/* Vendor single-image VC variant, omit the PDAF stream. */
		{ 0x6028, 0x4000 }, { 0x0d02, 1 }, { 0x0114, 0x0300 },
		{ 0x6214, 0xf9f0 }, { 0x6218, 0xf9f0 }, { 0x0600, 2 },
	};
	bool main = addr == 0x10;
	int ret, w, h, pat;

	if (read_byte(ad, addr, 0x100) != 0)
		return -EBUSY;
	ret = main ? TABLE(gm_reset) : TABLE(front_reset);
	if (ret)
		return ret;
	msleep(7);
	ret = main ? TABLE(reg_init) : TABLE(reg_init_3l6);
	if (!ret)
		ret = main ? (hd_frames ? TABLE(reg_slim_video) : TABLE(reg_preview)) :
			(hd_frames ? TABLE(reg_hs_video) : TABLE(reg_cap_3l6));
	/* GM1ST 492 MHz / 2512 / 6529, 3L6 480 MHz / 4896 / 3268 = 30 fps (nominal). */
	if (!ret && hd_frames)
		ret = send_reg(ad, addr, 0x340, main ? 6529 : 3268, false);
	if (!ret && hd_frames && (get_id(ad, addr, 0x340) != (main ? 6529 : 3268) ||
				    get_id(ad, addr, 0x342) != (main ? 2512 : 4896)))
		return -EIO;
	if (!ret && !scene)
		ret = main ? TABLE(gm_pattern) : TABLE(front_pattern);
	if (!ret && scene && main)
		ret = send_table(ad, addr, gm_pattern, ARRAY_SIZE(gm_pattern) - 1);
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x600, 0, false);
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x0202, line_count, false);
	if (!ret && scene)
		ret = send_reg(ad, addr, 0x0204, gain_code, false);
	if (ret)
		return ret;
	if (scene && (get_id(ad, addr, 0x0202) != line_count ||
		      get_id(ad, addr, 0x0204) != gain_code))
		return -EIO;
	w = get_id(ad, addr, 0x34c);
	h = get_id(ad, addr, 0x34e);
	pat = get_id(ad, addr, 0x600);
	dev_info(dev, "Samsung bars %dx%d pattern=%d\n", w, h, pat);
	if (pat != (scene ? 0 : 2) || w != (hd_frames ? 1280 : main ? 4000 : 4208) || h != (hd_frames ? 720 : main ? 3000 : 3120) ||
	    read_byte(ad, addr, 0x100) != 0)
		return -EINVAL;
	return (receiver || video) ? test_link(dev, ad, addr) : samsung_stream(dev, ad, addr);
}

static int samsung_stream(struct device *dev, struct i2c_adapter *ad, u16 addr)
{
	bool main = addr == 0x10;
	int ret = 0, a, b, i, stop, count = -1;

	if (!main)
		ret = send_reg(ad, addr, 0x3c1e, 1, true);
	if (!ret)
		ret = send_reg(ad, addr, 0x100, main ? 1 : 0x103, main);
	if (!main && send_reg(ad, addr, 0x3c1e, 0, true))
		ret = -EIO;
	if (!ret && get_id(ad, addr, 0x600) != 2)
		ret = -EIO;
	a = b = -1;
	if (!ret) {
		msleep(55);
		a = read_byte(ad, addr, 5);
		msleep(55);
		b = read_byte(ad, addr, 5);
		if (a < 0 || b < 0 || a == b || a == 255 || b == 255)
			ret = -EIO;
	}
	stop = send_reg(ad, addr, 0x100, main ? 0 : 3, main);
	for (i = 0; i < 20; i++) {
		msleep(5);
		count = read_byte(ad, addr, 5);
		if (count == 255)
			break;
	}
	dev_info(dev, "Samsung frames=%d,%d stop=%d idle=%d\n", a, b, stop, count);
	return ret ?: stop ?: (count == 255 ? 0 : -ETIMEDOUT);
}
#undef TABLE
