// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/iopoll.h>
#include <linux/ioport.h>
#include <linux/delay.h>
#include "../cannon-clocks.h"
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
