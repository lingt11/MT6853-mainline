// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/iopoll.h>
#include <linux/ioport.h>
#include <linux/delay.h>
static void __iomem *wrap, *bus;
static bool gated;
static int bus_open(void)
{
	u32 v;
	gated = readl(wrap + 0xe00) & 2;
	if (gated)
		writel(2, wrap + 0xe04);
	return readl_poll_timeout(wrap + 0xe00, v, !(v & 2), 5, 1000);
}
static void bus_close(void)
{
	if (gated) {
		writel(2, wrap + 0xe08);
		readl(wrap + 0xe00);
	}
}
#include "pio.inc"
