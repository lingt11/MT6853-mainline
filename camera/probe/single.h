/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_WIDE_VIDEO
#include "../rx/capture.h"
#endif

static int ov_check(struct i2c_adapter *ad, u16 addr)
{
	return read_byte(ad, addr, 0x5e00) != (scene ? 0 : 0x80) ? -EIO : 0;
}

static int ov_stream(struct i2c_adapter *ad, u16 addr, bool enable)
{
	return write_byte(ad, 0x100, enable);
}

static int capture_one(struct device *dev, struct i2c_adapter *ad,
		       void __iomem *sv, void __iomem *r)
{
	const struct shot_mode mode = {
		.width = 1632, .height = 1224, .pitch = 2048, .stride_flags = 0x08010000,
		.addr = 0x36, .scene = scene,
#ifdef CANNON_WIDE_VIDEO
		.drop_late = true, .count = INT_MAX, .deliver = queue_hd, .publish = publish_hd,
		.quarantined = &quarantined,
#endif
		.name = scene ? "cannon-ov8856-scene" : "cannon-ov8856-bars",
		.check = ov_check, .stream = ov_stream,
	};

	return capture_mode(dev, ad, sv, r, &mode);
}
