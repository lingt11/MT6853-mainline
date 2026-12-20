/* SPDX-License-Identifier: GPL-2.0-only */
#include "../ov8856-ofilm/mode.h"

static bool bars;
module_param(bars, bool, 0400);
MODULE_PARM_DESC(bars, "Explicitly run a short OV8856 internal color-bar cycle");

static int write_byte(void *ctx, unsigned short reg, unsigned char value)
{
	struct i2c_adapter *ad = ctx;
	u8 data[] = { reg >> 8, reg & 255, value };
	struct i2c_msg msg = { .addr = 0x36, .buf = data, .len = 3 };
	int ret = i2c_transfer(ad, &msg, 1);

	if (ret != 1)
		return ret < 0 ? ret : -EIO;
	if (reg == 0x0103)
		usleep_range(3000, 3500);
	return 0;
}

static int test_bars(struct device *dev, struct i2c_adapter *ad, int id,
		     unsigned long rate)
{
	static const struct cannon_ov8856_reg pattern[] = {
		{ 0x5000, 0x57 }, { 0x5001, 0x02 }, { 0x5e00, 0x80 },
	};
	int ret, stop, final, mode, test, width, height, hts, vts;
	unsigned int i;

	if (id != CANNON_OV8856_CHIP_ID || read_byte(ad, 0x36, 0x0100) != 0)
		return -ENODEV;
	ret = cannon_ov8856_program_standby(ad, rate, 2, id, 0x36, 1, write_byte);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(pattern); ++i) {
		ret = write_byte(ad, pattern[i].addr, pattern[i].value);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(pattern); ++i)
		if (read_byte(ad, 0x36, pattern[i].addr) != pattern[i].value)
			return -EIO;
	width = get_id(ad, 0x36, 0x3808);
	height = get_id(ad, 0x36, 0x380a);
	hts = get_id(ad, 0x36, 0x380c);
	vts = get_id(ad, 0x36, 0x380e);
	dev_info(dev, "CAM2 bars layout=%dx%d HTS=%d VTS=%d\n",
		 width, height, hts, vts);
	if (width != CANNON_OV8856_WIDTH || height != CANNON_OV8856_HEIGHT ||
	    hts != CANNON_OV8856_HTS || vts != CANNON_OV8856_VTS ||
	    read_byte(ad, 0x36, 0x0100) != 0)
		return -EINVAL;
	ret = write_byte(ad, 0x0100, 1);
	if (!ret) {
		mode = read_byte(ad, 0x36, 0x0100);
		test = read_byte(ad, 0x36, 0x5e00);
		dev_info(dev, "CAM2 bars mode=%d test=%d\n", mode, test);
		if (mode != 1 || test != 0x80)
			ret = -EIO;
		else
			msleep(120);
	}
	stop = write_byte(ad, 0x0100, 0);
	msleep(40);
	final = read_byte(ad, 0x36, 0x0100);
	dev_info(dev, "CAM2 bars stop=%d standby=%d\n", stop, final);
	return ret ?: stop ?: (final ? -EIO : 0);
}
