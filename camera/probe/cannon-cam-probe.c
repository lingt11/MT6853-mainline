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

static int probe_cam(struct platform_device *pdev)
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
	    gpiod_get_direction(reset) != 0 || gpiod_get_value_cansleep(reset) != 1 ||
	    !gpiod_is_active_low(reset) || regulator_is_enabled(io) ||
	    regulator_is_enabled(av) || regulator_get_voltage(io) != 1800000 ||
	    regulator_get_voltage(av) != 2804000 || clk_get_rate(clk) != 24000000)
		return dev_err_probe(dev, -EBUSY, "unexpected CAM2 initial state\n");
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
	usleep_range(10000, 11000);
	ret = regulator_enable(io);
	if (ret)
		goto release;
	usleep_range(1000, 1500);
	ret = regulator_enable(av);
	if (ret)
		goto off_io;
	usleep_range(5000, 6000);
	ret = gpiod_set_value_cansleep(reset, 0);
	if (ret)
		goto hold;
	usleep_range(10000, 11000);
	ret = pinctrl_select_state(pins, run);
	if (ret)
		goto hold;
	ret = clk_prepare_enable(clk);
	if (ret)
		goto hold;
	usleep_range(2000, 2500);
	id = get_id(ad, 0x36, 0x300b);
	if (id == -ENXIO)
		second = get_id(ad, 0x3c, 2);
	dev_info(dev, "CAM2 OV8856=%d OV02B10=%d (negative means errno)\n", id, second);
	if (scene && (bars || !single || !tg_test || !cam_mux || !mux_size || !link_test))
		ret = -EINVAL;
	else if (bars || scene)
		ret = test_bars(dev, ad, id, clk_get_rate(clk));
	clk_disable_unprepare(clk);
hold:
	cleanup |= pinctrl_select_state(pins, stop);
	cleanup |= gpiod_set_value_cansleep(reset, 1);
	usleep_range(1000, 1500);
	cleanup |= regulator_disable(av);
off_io:
	usleep_range(1000, 1500);
	cleanup |= regulator_disable(io);
release:
	clk_rate_exclusive_put(clk);
put:
	i2c_put_adapter(ad);
	dev_info(dev, "CAM2 result=%d cleanup=%d io=%d avdd=%d reset_asserted=%d core=%d\n",
		 ret, cleanup, regulator_is_enabled(io), regulator_is_enabled(av),
		 gpiod_get_value_cansleep(reset), gpiod_get_value_cansleep(core));
	return cleanup ? -EIO : ret;
}

static const struct of_device_id match[] = {
	{ .compatible = "xiaomi,cannon-cam2-id" }, {}
};
static struct platform_driver cam = {
	.driver = { .name = "cannon-cam2-id", .of_match_table = match,
		    .suppress_bind_attrs = true },
	.probe = probe_cam,
};
module_platform_driver(cam);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon temporary CAM2 identification");
