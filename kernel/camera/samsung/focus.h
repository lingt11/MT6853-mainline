/* SPDX-License-Identifier: GPL-2.0-only */
static int lens_read(struct i2c_adapter *ad, u8 reg)
{
	u8 val;
	struct i2c_msg m[] = {
		{ .addr = 0x0c, .len = 1, .buf = &reg },
		{ .addr = 0x0c, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	int ret = i2c_transfer(ad, m, 2);

	return ret == 2 ? val : (ret < 0 ? ret : -EIO);
}

/* Serialized by camera_lock. DW9800W on the rear module only. */
static struct {
	bool active, automatic;
	int pos, best, next, end, step, weak, far, near;
	u32 peak;
} lens;

static int lens_write(struct i2c_adapter *ad, u8 reg, u16 val)
{
	u8 buf[] = { reg, reg == 3 ? val >> 8 : val, val };
	struct i2c_msg msg = { .addr = 0x0c, .len = reg == 3 ? 3 : 2, .buf = buf };
	int ret = i2c_transfer(ad, &msg, 1);

	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

static int lens_move(struct i2c_adapter *ad, int pos)
{
	int ret;

	if (pos < 320 || pos > 800)
		return -ERANGE;
	ret = lens_write(ad, 3, pos);
	if (ret)
		return ret;
	for (int i = 0; i < 4; i++) {
		if (lens_read(ad, 3) == pos >> 8 && lens_read(ad, 4) == (pos & 255)) {
			lens.pos = pos;
			return 0;
		}
		usleep_range(1500, 2000);
	}
	return -EIO;
}

static int lens_start(struct i2c_adapter *ad)
{
	if (lens_read(ad, 0) != 0xf2)
		return -ENODEV;
	memset(&lens, 0, sizeof(lens));
	lens.active = true;
	if (lens_write(ad, 2, 1) || lens_write(ad, 2, 0))
		return -EIO;
	usleep_range(100, 200);
	if (lens_write(ad, 2, 2) || lens_write(ad, 6, 0x40) || lens_write(ad, 7, 0x60))
		return -EIO;
	usleep_range(100, 200);
	lens.far = 320;
	lens.near = 800;
	if (factory_af) {
		lens.far = max(320, infinity_code - 40);
		lens.near = min(800, macro_code + 40);
	}
	return lens_move(ad, factory_af ? infinity_code : 448);
}

static int lens_stop(struct i2c_adapter *ad)
{
	int ret = 0;

	lens.active = false;
	while (lens.pos > 320) {
		ret = lens_move(ad, max(320, lens.pos - 64));
		if (ret)
			break;
		usleep_range(20000, 21000);
	}
	if (ret)
		pr_warn("lens park failed at %d: %d\n", lens.pos, ret);
	return lens_write(ad, 2, 1) ?: ret;
}
