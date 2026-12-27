// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/iopoll.h>
#include <linux/ioport.h>
#include <linux/delay.h>
#include "../cannon-clocks.h"
static struct clk *supply_clk;
static void __iomem *bus;
static struct clk *leaf;
static bool opened;
static int bus_open(void)
{
	int ret = clk_prepare_enable(leaf);

	opened = !ret;
	return ret;
}
static void bus_close(void)
{
	if (opened) {
		clk_disable_unprepare(leaf);
		opened = false;
	}
}
#include "pio.inc"
#include "read.inc"
static bool otg_busy;
#include "guard.inc"
#include "fled.inc"
#include "white.inc"
#include "sd.inc"
#include "otg.inc"
static bool fled_ready;
static void cleanup(void)
{
	if (flash_registered)
		led_classdev_flash_unregister(&rear_flash);
	stop_white();
	stop_otg();
	if (fled_ready)
		device_remove_groups(parent, fled_groups);
	stop_guard();
	if (!IS_ERR_OR_NULL(leaf))
		clk_put(leaf);
	if (bus)
		iounmap(bus);
	cannon_clk_drop(supply_clk);
	release_mem_region(0x11d00000, 0x1000);
}
static int __init start(void)
{
	int clkret;
	void __iomem *gpio;
	u32 pins;
	struct chip_state st;
	int ret;
	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x11d00000, 0x1000, "cannon-i2c5"))
		return -EBUSY;
	clkret = cannon_clk_hold(&supply_clk, "mediatek,mt8192-topckgen", CLK_TOP_I2C_SEL, 124800000);
	if (clkret) {
		cleanup();
		return clkret;
	}
	leaf = cannon_clk_get(CANNON_LOCAL, 0);
	if (IS_ERR(leaf)) {
		cleanup();
		return PTR_ERR(leaf);
	}
	bus = ioremap(0x11d00000, 0x1000);
	gpio = ioremap(0x10005000, 0x1000);
	if (!bus || !gpio) {
		if (gpio)
			iounmap(gpio);
		cleanup();
		return -ENOMEM;
	}
	pins = (readl(gpio + 0x3d0) >> 12) & 255;
	iounmap(gpio);
	ret = bus_open();
	if (!ret) {
		pr_info("cannon-chg: start=%x mask=%x irq=%x ctrl=%x timing=%x lt=%x hs=%x div=%x io=%x fifo=%x\n",
			readw(bus + 0x24), readw(bus + 8), readw(bus + 12),
			readw(bus + 16), readw(bus + 32), readw(bus + 0x2c),
			readw(bus + 0x30), readw(bus + 0x48), readw(bus + 0x34),
			readw(bus + 0xf4));

		if (pins != 0x11 || readw(bus + 0x34) != 0)
			ret = -ENODEV;
		else
			ret = sample(&st);
		if (!ret)
			report(&st);
	}
	bus_close();
	if (!ret && guard) {
		if (resume_hold) {
			if (st.ctrl & 1)
				ret = -EBUSY;
			else
				owned = holding = true;
		}
		if (!ret)
			ret = start_guard();
		if (!ret) {
			ret = device_add_groups(parent, fled_groups);
			fled_ready = !ret;
			if (!ret) {
				start_otg();
				start_white();
				register_flash();
			}
		}
	}
	if (ret)
		cleanup();
	return ret;
}
module_init(start);
module_exit(cleanup);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6360 charging control");
