// SPDX-License-Identifier: GPL-2.0-only
/* Accept only the verified cannon LK overlay layout. Leave DSI clocks alone. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/platform_device.h>
#include <linux/platform_data/simplefb.h>
#define BASE 0x7c854000
#define STRIDE 4320
#define HEIGHT 2340
#define SIZE_FB (STRIDE * HEIGHT)
static struct platform_device *panel;
static const struct simplefb_platform_data mode = {
	.width = 1080, .height = HEIGHT, .stride = STRIDE, .format = "a8r8g8b8",
};
static const struct resource region = DEFINE_RES_MEM(BASE, SIZE_FB);
#define R(o) readl(a + (o))
static int __init attach(void)
{
	void __iomem *a;
	u32 line;
	bool ok;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (region_intersects(BASE, PAGE_ALIGN(SIZE_FB), IORESOURCE_SYSTEM_RAM,
			      IORES_DESC_NONE) != REGION_DISJOINT)
		return -EBUSY;
	a = ioremap(0x10006000, 4096);
	if (!a)
		return -ENOMEM;
	ok = (R(0x16c) & R(0x170) & BIT(20)) != 0;
	iounmap(a);
	if (!ok)
		return -EHOSTDOWN;
	a = ioremap(0x14000000, 0x14000);
	if (!a)
		return -ENOMEM;
	ok = !(R(0x100) & (BIT(2) | BIT(3) | BIT(19))) && !(R(0x110) & 1) &&
	     (R(0x13000) & 1) && R(0x13014) == 2 && R(0x1302c) == HEIGHT &&
	     (R(0x7010) & 3) == 1 && R(0x7014) == 1080 && R(0x7018) == HEIGHT &&
	     R(0x500c) == 1 && R(0x502c) == 2 && R(0x5050) == 0x21ff &&
	     R(0x5058) == 0x9240438 && R(0x5f60) == BASE && R(0x5064) == STRIDE;
	if (ok) {
		line = R(0x712c);
		usleep_range(900, 1100);
		ok = line != R(0x712c);
	}
	iounmap(a);
	if (!ok)
		return -ENODEV;
	panel = platform_device_register_resndata(NULL, "simple-framebuffer",
			PLATFORM_DEVID_AUTO, &region, 1, &mode, sizeof(mode));
	if (IS_ERR(panel))
		return PTR_ERR(panel);
	if (!panel->dev.driver) {
		platform_device_unregister(panel);
		return -ENXIO;
	}
	return 0;
}
static void __exit detach(void)
{
	platform_device_unregister(panel);
}
module_init(attach);
module_exit(detach);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon active LK overlay to simpledrm");
