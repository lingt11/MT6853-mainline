// SPDX-License-Identifier: GPL-2.0-only
/* On-demand V4L2 camera capture. */
#include "../camera.h"
#include <linux/clk.h>
#include "../../cannon-clocks.h"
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
	struct i2c_msg m[] = {
		{ .addr = addr, .len = 2, .buf = cmd },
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

#include "camsv-raw10.h"
static bool video = true, scene = true, quarantined;
module_param(video, bool, 0400);
module_param(scene, bool, 0400);
MODULE_PARM_DESC(video, "Enable on-demand V4L2 read nodes");
MODULE_PARM_DESC(scene, "Permit live sensor input for V4L2 reads and streams");
static bool standard = true;
module_param(standard, bool, 0400);
MODULE_PARM_DESC(standard, "Register both 720p YUYV and NV12 nodes with exclusive streaming");
static bool hd_main;
module_param(hd_main, bool, 0400);
MODULE_PARM_DESC(hd_main, "Use the GM1ST rear camera for 720p recording");
/* Set under camera_lock, only while the Samsung worker owns capture. */
static bool full_hd, ultra_hd, direct_camsv;
struct cam_shot;
static int consume_camsv(struct device *, struct cam_shot *, struct i2c_adapter *,
		       u16, u32, u64);
static unsigned int hd_frames;
module_param(hd_frames, uint, 0400);
MODULE_PARM_DESC(hd_frames, "720p30 recording frame limit per open; zero selects still mode");
static unsigned int line_count, gain_code;
static u8 *frame_out;
static size_t frame_len;

static int deliver_frame(const u8 *src, u32 pitch, u32 bytes, u32 rows)
{
	if (!frame_out || frame_len != (size_t)bytes * rows || bytes % 5)
		return -EINVAL;
	for (u32 y = 0; y < rows; y++)
		cannon_pack10(frame_out + y * bytes, src + y * pitch, bytes / 5);
	return 0;
}

static bool auto_exposure = true;
module_param(auto_exposure, bool, 0400);
static int meter_hd(struct i2c_adapter *ad, u16 addr, u32 frame);
static int publish_hd(u32 frame, u64 stamp);
static int queue_hd(const u8 *, u32, u32, u32);
#include "factory.h"
#include "focus.h"
#include "stream.h"

static int acquire_cam(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pinctrl *pins;
	struct pinctrl_state *run, *stop;
	struct gpio_desc *reset, *core;
	struct regulator *rails[4];
	static const char * const names[] = { "avdd", "dvdd", "dovdd", "afvdd" };
	const int volts[] = { 2804000, 1104000, 1800000, 2804000 };
	bool main = of_device_is_compatible(dev->of_node, "xiaomi,cannon-main-id");
	int nr = main ? 4 : 3, count = 0, i;
	u16 addr = main ? 0x10 : 0x2d;
	struct device_node *np;
	struct i2c_adapter *ad;
	struct clk *clk;
	int ret, id = -1, cleanup = 0;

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
	for (i = 0; i < nr; i++) {
		rails[i] = devm_regulator_get_exclusive(dev, names[i]);
		if (IS_ERR(rails[i]))
			return PTR_ERR(rails[i]);
		if (regulator_is_enabled(rails[i]) || regulator_get_voltage(rails[i]) != volts[i])
			return -EBUSY;
	}
	reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(reset))
		return PTR_ERR(reset);
	core = devm_gpiod_get(dev, "core", GPIOD_ASIS);
	if (IS_ERR(core))
		return PTR_ERR(core);
	if (gpiod_get_direction(core) != 0 || gpiod_get_value_cansleep(core) != 1 ||
	    gpiod_get_direction(reset) != 0 || gpiod_get_value_cansleep(reset) != 1 ||
	    !gpiod_is_active_low(reset) || clk_get_rate(clk) != 24000000)
		return dev_err_probe(dev, -EBUSY, "unexpected Samsung initial state\n");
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
	for (i = 0; i < nr; i++) {
		ret = regulator_enable(rails[i]);
		if (ret)
			goto unwind;
		count++;
		if (i >= 2)
			usleep_range(1000, 1500);
	}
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
	id = get_id(ad, addr, 0);
	ret = id < 0 ? id : id == (main ? 0xf8d1 : 0x30c6) ? 0 : -ENODEV;
	if (!ret && main && hd_frames) {
		read_focus(ad);
		ret = lens_start(ad);
	}
	if (!ret)
		read_color(ad, main ? GM1ST : FRONT_3L6);
	if (!ret)
		ret = samsung_start(dev, ad, addr);
	if (lens.active && lens_stop(ad) && !ret)
		ret = -EIO;
	clk_disable_unprepare(clk);
hold:
	cleanup |= pinctrl_select_state(pins, stop);
	cleanup |= gpiod_set_value_cansleep(reset, 1);
	usleep_range(1000, 1500);
unwind:
	while (count) {
		count--;
		cleanup |= regulator_disable(rails[count]);
		usleep_range(1000, 1500);
	}
release:
	clk_rate_exclusive_put(clk);
put:
	i2c_put_adapter(ad);
	for (i = 0; i < nr; i++)
		if (regulator_is_enabled(rails[i]))
			cleanup = -EIO;
	dev_info(dev, "Samsung addr=%x id=%x ret=%d cleanup=%d reset=%d\n",
		 addr, id, ret, cleanup, gpiod_get_value_cansleep(reset));
	if (!ret && !cleanup)
		return 0;
	/* Release shared VCAMIO and GPIO82 before the next probe. */
	return ret ?: (cleanup ? -EIO : -ENXIO);
}

#include "hi259.h"
#include "ov8856-stream.h"
#include "ov8856-power.h"
#include "video.h"

static const struct of_device_id match[] = {
	{ .compatible = "xiaomi,cannon-main-id" },
	{ .compatible = "xiaomi,cannon-front-id" },
	{ .compatible = "xiaomi,cannon-macro-id" },
	{ .compatible = "xiaomi,cannon-wide-id" }, {}
};
static struct platform_driver cam = {
	.driver = { .name = "cannon-samsung-id", .of_match_table = match,
		    .suppress_bind_attrs = true },
	.probe = probe_cam,
	.remove = remove_cam,
};
static int __init cannon_camera_init(void)
{
	int ret;

	if (standard) {
		if (hd_frames || hd_main || !video)
			return -EINVAL;
		hd_frames = INT_MAX;
	}
	ret = platform_driver_register(&cam_driver);
	if (ret)
		return ret;
	ret = i2c_add_driver(&cam_power_driver);
	if (ret)
		goto bus;
	ret = install_overlay();
	if (ret)
		goto power;
	ret = platform_driver_register(&cam);
	if (!ret)
		return 0;
	uninstall_overlay();
power:
	i2c_del_driver(&cam_power_driver);
bus:
	platform_driver_unregister(&cam_driver);
	return ret;
}
module_init(cannon_camera_init);

static void __exit cannon_camera_exit(void)
{
	platform_driver_unregister(&cam);
	uninstall_overlay();
	i2c_del_driver(&cam_power_driver);
	platform_driver_unregister(&cam_driver);
}
module_exit(cannon_camera_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon Samsung dual V4L2 capture");
