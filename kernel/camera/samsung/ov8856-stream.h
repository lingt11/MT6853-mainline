/* SPDX-License-Identifier: GPL-2.0-only */
#include "../ov8856-ofilm/mode.h"

static unsigned int exposure = OFILM_EXP_DEFAULT, gain = OFILM_GAIN_DEFAULT;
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

#include "link.h"

static int ov_start(struct device *dev, struct i2c_adapter *ad, int id,
		     unsigned long rate)
{
	int ret, width, height, hts, vts;

	if (id != CANNON_OV8856_CHIP_ID || read_byte(ad, 0x36, 0x0100) != 0)
		return -ENODEV;
	ret = cannon_ov8856_program_standby(ad, rate, 2, id, 0x36, 1, write_byte);
	if (ret)
		return ret;
	if (read_byte(ad, 0x36, 0x5e00) != 0)
		return -EIO;
	if (scene) {
		ret = ofilm_exposure(ad, exposure, gain, write_byte);
		if (ret)
			return ret;
		if (read_byte(ad, 0x36, 0x3500) != 0 ||
		    get_id(ad, 0x36, 0x3501) != (exposure << 4) ||
		    get_id(ad, 0x36, 0x3508) != gain)
			return -EIO;
		dev_info(dev, "CAM2 shot exposure=%u gain=%u verified\n", exposure, gain);
	}
	width = get_id(ad, 0x36, 0x3808);
	height = get_id(ad, 0x36, 0x380a);
	hts = get_id(ad, 0x36, 0x380c);
	vts = get_id(ad, 0x36, 0x380e);
	dev_info(dev, "CAM2 layout=%dx%d HTS=%d VTS=%d\n",
		 width, height, hts, vts);
	if (width != CANNON_OV8856_WIDTH || height != CANNON_OV8856_HEIGHT ||
	    hts != CANNON_OV8856_HTS || vts != CANNON_OV8856_VTS ||
	    read_byte(ad, 0x36, 0x0100) != 0)
		return -EINVAL;
	return ov_open_link(dev, ad);
}
