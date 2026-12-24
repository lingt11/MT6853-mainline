// SPDX-License-Identifier: GPL-2.0-only
/* ID only by default. Optional internal test pattern, optional CSI counters, no DMA. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>

static int read_byte(struct i2c_adapter *ad, u16 addr, u16 reg)
{
	u8 cmd[] = { reg >> 8, reg }, val = 0;
	bool wide = addr == 0x36;
	struct i2c_msg m[] = {
		{ .addr = addr, .len = wide ? 2 : 1, .buf = cmd + !wide },
		{ .addr = addr, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	int ret = i2c_transfer(ad, m, 2);

	return ret == 2 ? val : (ret < 0 ? ret : -EIO);
}

static int get_id(struct i2c_adapter *ad, u16 addr, u16 reg)
{
	int hi = read_byte(ad, addr, reg);
	int lo;

	if (hi < 0)
		return hi;
	lo = read_byte(ad, addr, reg + 1);
	return lo < 0 ? lo : (hi << 8) | lo;
}

#include "bars.h"

#include "acquire.h"

static const struct of_device_id match[] = {
	{ .compatible = "xiaomi,cannon-cam2-id" }, {}
};
static struct platform_driver cam = {
	.driver = { .name = "cannon-cam2-id", .of_match_table = match,
		    .suppress_bind_attrs = true },
	.probe = acquire_ov,
};
module_platform_driver(cam);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon temporary CAM2 identification");
