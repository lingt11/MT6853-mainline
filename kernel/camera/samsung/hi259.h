// SPDX-License-Identifier: GPL-2.0-only
/* Cannon HI259 OFILM power, identification and preview. */
static int macro_read(struct i2c_adapter *ad, u8 reg)
{
	u8 val = 0;
	struct i2c_msg msgs[] = {
		{ .addr = 0x30, .len = 1, .buf = &reg },
		{ .addr = 0x30, .flags = I2C_M_RD, .len = 1, .buf = &val },
	};
	int ret = i2c_transfer(ad, msgs, 2);

	return ret == 2 ? val : (ret < 0 ? ret : -EIO);
}

#include "hi259-mode.h"

static int macro_write(struct i2c_adapter *ad, u8 reg, u8 val)
{
	u8 data[] = { reg, val };
	struct i2c_msg msg = { .addr = 0x30, .len = 2, .buf = data };
	int ret = i2c_transfer(ad, &msg, 1);

	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

static int macro_idle(struct i2c_adapter *ad, u16 addr)
{
	return macro_read(ad, 1) == 1 ? 0 : -EIO;
}

static int macro_check(struct i2c_adapter *ad, u16 addr)
{
	return macro_read(ad, 0x60) == (0) ? 0 : -EIO;
}

static int macro_stream(struct i2c_adapter *ad, u16 addr, bool enable)
{
	if (enable && macro_check(ad, addr))
		return -EIO;
	return macro_write(ad, 1, !enable);
}

static int ov_open_link(struct device *dev, struct i2c_adapter *ad);

static int macro_start(struct device *dev, struct i2c_adapter *ad)
{
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(macro_table); i++) {
		ret = macro_write(ad, macro_table[i][0], macro_table[i][1]);
		if (ret)
			return ret;
	}
	if (scene) {
		if (gain_code < 64 || gain_code > 512 || line_count < 4 || line_count > 1446)
			return -ERANGE;

		u8 ctrl[][2] = {
			{ 3, 0 }, { 0x1f, 1 }, { 3, 0x20 },
			{ 0x22, line_count >> 8 }, { 0x23, line_count & 255 },
			{ 0x60, 16384 / gain_code - 17 }, { 0x61, 0 },
			{ 3, 0 }, { 0x1f, 0 },
		};

		for (i = 0; i < ARRAY_SIZE(ctrl); i++) {
			ret = macro_write(ad, ctrl[i][0], ctrl[i][1]);
			if (ret)
				return ret;
		}
	}
	ret = macro_write(ad, 3, 0);
	if (!ret)
		ret = macro_write(ad, 0x60, 0);
	if (ret || macro_check(ad, 0x30) || macro_idle(ad, 0x30))
		return ret ?: -EIO;
	return ov_open_link(dev, ad);
}

static int acquire_macro(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pinctrl *pins;
	struct pinctrl_state *run, *stop;
	struct gpio_desc *reset, *core;
	struct regulator *io, *av;
	struct device_node *np;
	struct i2c_adapter *ad;
	struct clk *clk;
	int ret, id, second = -ENODATA, cleanup = 0;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	pins = devm_pinctrl_get(dev);
	if (IS_ERR(pins))
		return PTR_ERR(pins);
	run = pinctrl_lookup_state(pins, "run");
	stop = pinctrl_lookup_state(pins, "stop");
	if (IS_ERR(run) || IS_ERR(stop))
		return -EINVAL;
	clk = devm_clk_get(dev, "xclk");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	io = devm_regulator_get_exclusive(dev, "dovdd");
	if (IS_ERR(io))
		return PTR_ERR(io);
	av = devm_regulator_get_exclusive(dev, "avdd");
	if (IS_ERR(av))
		return PTR_ERR(av);
	reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(reset))
		return PTR_ERR(reset);
	core = devm_gpiod_get(dev, "core", GPIOD_ASIS);
	if (IS_ERR(core))
		return PTR_ERR(core);
	if (gpiod_get_direction(core) != 0 || gpiod_get_value_cansleep(core) != 1 ||
	    gpiod_get_direction(reset) != 0 || gpiod_get_value_cansleep(reset) != 0 ||
	    gpiod_is_active_low(reset) || regulator_is_enabled(io) ||
	    regulator_is_enabled(av) || regulator_get_voltage(io) != 1800000 ||
	    regulator_get_voltage(av) != 2804000 || clk_get_rate(clk) != 24000000)
		return dev_err_probe(dev, -EBUSY, "unexpected CAM3 initial state\n");
	np = of_parse_phandle(dev->of_node, "i2c-bus", 0);
	if (!np)
		return -EINVAL;
	ad = of_get_i2c_adapter_by_node(np);
	of_node_put(np);
	if (!ad)
		return -ENODEV;
	ret = clk_rate_exclusive_get(clk);
	if (ret)
		goto put;
	ret = pinctrl_select_state(pins, stop);
	if (ret)
		goto release;
	ret = gpiod_set_value_cansleep(reset, 1);
	if (ret)
		goto release;
	msleep(10);
	ret = regulator_enable(io);
	if (ret)
		goto restore;
	msleep(10);
	ret = regulator_enable(av);
	if (ret)
		goto off_io;
	msleep(11);
	ret = pinctrl_select_state(pins, run);
	if (ret)
		goto hold;
	ret = clk_prepare_enable(clk);
	if (ret)
		goto hold;
	usleep_range(1000, 1500);
	ret = gpiod_set_value_cansleep(reset, 0);
	if (!ret) {
		msleep(10);
		id = macro_read(ad, 4);
		second = macro_read(ad, 4);
		dev_info(dev, "HI259 ID %d/%d\n", id, second);
		ret = id == 0xe1 && second == id ? 0 : -ENODEV;
		if (!ret)
			read_color(ad, MACRO_HI259);
		if (!ret)
			ret = macro_start(dev, ad);
	}
	cleanup |= gpiod_set_value_cansleep(reset, 1);
	msleep(10);
	clk_disable_unprepare(clk);
hold:
	cleanup |= pinctrl_select_state(pins, stop);
	msleep(2);
	cleanup |= regulator_disable(av);
off_io:
	msleep(10);
	cleanup |= regulator_disable(io);
restore:
	msleep(10);
	cleanup |= gpiod_set_value_cansleep(reset, 0);
release:
	clk_rate_exclusive_put(clk);
put:
	i2c_put_adapter(ad);
	dev_info(dev, "CAM3 result=%d cleanup=%d io=%d avdd=%d reset_asserted=%d core=%d\n",
		 ret, cleanup, regulator_is_enabled(io), regulator_is_enabled(av),
		 gpiod_get_value_cansleep(reset), gpiod_get_value_cansleep(core));
	return cleanup ? -EIO : ret;
}
