/* SPDX-License-Identifier: GPL-2.0-only */

static int ov_check(struct i2c_adapter *ad, u16 addr)
{
	return read_byte(ad, addr, 0x5e00) != 0 ? -EIO : 0;
}

static int ov_stream(struct i2c_adapter *ad, u16 addr, bool enable)
{
	return write_byte(ad, 0x100, enable);
}

static int capture_one(struct device *dev, struct i2c_adapter *ad,
		       void __iomem *sv, void __iomem *r)
{
	struct shot_mode mode = {
		.width = 1632, .height = 1224, .pitch = 2048, .stride_flags = 0x08010000,
		.addr = 0x36,
		.drop_late = true, .count = INT_MAX, .deliver = queue_hd, .publish = publish_hd,
		.meter = standard ? meter_hd : NULL,
		.consume = direct_camsv ? consume_camsv : NULL,
		.quarantined = &quarantined,
		.check = ov_check, .stream = ov_stream,
	};

	if (is_macro(dev)) {
		mode.width = 1600;
		mode.height = 1200;
		mode.addr = 0x30;
		mode.idle = macro_idle;
		mode.check = macro_check;
		mode.stream = macro_stream;
	}
	return capture_mode(dev, ad, sv, r, &mode);
}
