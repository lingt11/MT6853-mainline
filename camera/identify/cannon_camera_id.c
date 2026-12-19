// SPDX-License-Identifier: GPL-2.0-only
/* One-shot diagnostic for Cannon without registered I2C8/9 adapters. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/iopoll.h>
#include <linux/of.h>

extern int cannon_pmic_read16(u16 reg);

static int read_id(void __iomem *bus, u8 addr, u16 reg, int len)
{
	const u8 offsets[] = { 4, 8, 16, 20, 24, 32, 40, 44, 48, 0x44, 0x48 };
	u16 old[ARRAY_SIZE(offsets)], irq, status;
	int i, ret;

	if (readw(bus + 0x24) || readw(bus + 12) ||
	    (readw(bus + 0x34) != 0x93 || readw(bus + 8) != 0x1ff))
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(old); i++)
		old[i] = readw(bus + offsets[i]);
	writew(0, bus + 8);
	writew(1, bus + 0x38);
	writew(0x3a, bus + 16);
	writew(0x8001, bus + 40);
	writew(0, bus + 48);
	writew(4, bus + 0x48);
	writew(0x33f, bus + 32);
	writew(0xff, bus + 44);
	writew(addr << 1, bus + 4);
	writew(len, bus + 20);
	writew(2, bus + 24);
	writew(1, bus + 0x44);
	if (len == 2)
		writew(reg >> 8, bus);
	writew(reg & 255, bus);
	writew(1, bus + 0x24);
	ret = readw_poll_timeout(bus + 12, irq, irq & 0x12f, 10, 15000);
	if (readw_poll_timeout(bus + 0x24, status, !status, 5, 2000)) {
		writew(1, bus + 0x50); /* dedicated controller soft reset */
		ret = -ETIMEDOUT;
	} else if (!ret) {
		if (irq & 6)
			ret = -ENXIO;
		else if ((irq & 0x12f) == 1)
			ret = readw(bus) & 255;
		else
			ret = -EIO;
	}
	if (ret < 0)
		writew(1, bus + 0x38);
	writew(readw(bus + 12) & 0x1ff, bus + 12);
	for (i = ARRAY_SIZE(old) - 1; i >= 0; i--)
		writew(old[i], bus + offsets[i]);
	return ret;
}

static void identify(void __iomem *wrap, void __iomem *gpio, int nr)
{
	unsigned long base = nr == 9 ? 0x11d03000 : 0x11d02000;
	u32 mask = nr == 9 ? BIT(3) : BIT(2);
	u32 lines = nr == 9 ? GENMASK(14,13) : GENMASK(18,17);
	void __iomem *bus;
	u32 mode, gated, v;
	int id;

	mode = nr == 9 ? readl(gpio + 0x410) >> 20 : readl(gpio + 0x3e0) >> 4;
	if ((mode & 255) != 0x11 ||
	    (readl(gpio + (nr == 9 ? 0x240 : 0x230)) & lines) != lines ||
	    !request_mem_region(base, 4096, "cannon-cam-id")) {
		pr_info("cam-id: bus%d not available\n", nr);
		return;
	}
	bus = ioremap(base, 4096);
	if (!bus)
		goto release;
	gated = readl(wrap + 0xe00) & mask;
	if (gated)
		writel(mask, wrap + 0xe04);
	if (readl_poll_timeout(wrap + 0xe00, v, !(v & mask), 5, 1000))
		goto close;
	pr_info("cam-id: bus%d start=%x mask=%x irq=%x io=%x fifo=%x\n", nr, readw(bus+0x24), readw(bus+8), readw(bus+12), readw(bus+0x34), readw(bus+0xf4));
	if (nr == 9) {
		id = read_id(bus, 0x35, 0, 1);
		pr_info("cam-id: FAN PID=%d\n", id);
		if (id == 1) {
			int en = read_id(bus, 0x35, 3, 1);
			int vsel = read_id(bus, 0x35, 9, 1);

			pr_info("cam-id: FAN enable=%d L6 selector=%d\n", en, vsel);
		}
	} else {
		/* This is a manufacturer byte, not a sensor ID. */
		id = read_id(bus, 0x51, 1, 2);
		pr_info("cam-id: EEPROM 51 vendor=%d\n", id);
	}
close:
	if (gated) {
		writel(mask, wrap + 0xe08);
		readl(wrap + 0xe00);
	}
	iounmap(bus);
release:
	release_mem_region(base, 4096);
}

static int __init camera_id_init(void)
{
	void __iomem *wrap, *gpio;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	wrap = ioremap(0x11d04000, 4096);
	gpio = ioremap(0x10005000, 4096);
	if (wrap && gpio) {
		int en = cannon_pmic_read16(0x1c52);
		int mon = cannon_pmic_read16(0x1c56);
		int sel = cannon_pmic_read16(0x2014);

		pr_info("cam-id: VCAMIO enable=%d mon=%d selector=%d reset_line=%d core_line=%d\n",
			en, mon, sel, !!(readl(gpio + 0x210) & BIT(24)),
			!!(readl(gpio + 0x220) & BIT(18)));
		identify(wrap, gpio, 9);
		identify(wrap, gpio, 8);
	}
	if (wrap)
		iounmap(wrap);
	if (gpio)
		iounmap(gpio);
	return wrap && gpio ? 0 : -ENOMEM;
}
static void __exit camera_id_exit(void) {}
module_init(camera_id_init);
module_exit(camera_id_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon camera component identification");
