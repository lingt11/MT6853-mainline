// SPDX-License-Identifier: GPL-2.0-only
/* Cannon-only I2C7 LM36273. No writes to panel bias or HBM. */
#include "bus.inc"
#include <linux/device.h>
#include <linux/mutex.h>
#include "curve.inc"
static DEFINE_MUTEX(lock);
static struct class *leds;
static struct device *dev;
static int last = 208, original;
static int read_code(void)
{
	int en = get_reg(8), lo, hi;

	if (en < 0 || en == 0)
		return en;
	if (en != 0x17)
		return -ENODEV;
	lo = get_reg(4);
	hi = get_reg(5);
	if (lo < 0 || hi < 0)
		return -EIO;
	return hi * 8 + (lo & 7);
}
static int level(int code)
{
	int i;

	for (i = 0; i < 2047 && curve[i] < code; i++)
		;
	return i;
}
static int apply_code(int code)
{
	int en = get_reg(8);

	if (en != 0 && en != 0x17)
		return -EIO;
	if (transfer(4, code & 7) || transfer(5, code >> 3))
		return -EIO;
	if (!code && en && transfer(8, 0))
		return -EIO;
	if (code && !en && (transfer(8, 0x17) || transfer(3, 0xcd)))
		return -EIO;
	return read_code() == code ? 0 : -EIO;
}
static int change(int code)
{
	int ret = bus_open(), prev;

	if (!ret) {
		prev = read_code();
		if (prev < 0)
			ret = prev;
		else if (prev != code) {
			ret = apply_code(code);
			if (ret && apply_code(prev))
				pr_warn("cannon-bl: restore failed\n");
		}
	}
	bus_close();
	return ret;
}
static ssize_t brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	int code;

	mutex_lock(&lock);
	code = bus_open();
	if (!code)
		code = read_code();
	bus_close();
	if (code >= 0)
		code = code && code == curve[last] ? last : level(code);
	mutex_unlock(&lock);
	return code < 0 ? code : sysfs_emit(buf, "%d\n", code);
}
static ssize_t brightness_store(struct device *d, struct device_attribute *a,
				const char *buf, size_t count)
{
	unsigned int v;
	int ret;

	if (kstrtouint(buf, 10, &v) || v >= ARRAY_SIZE(curve))
		return -EINVAL;
	mutex_lock(&lock);
	ret = change(curve[v]);
	if (!ret && v)
		last = v;
	mutex_unlock(&lock);
	return ret ? ret : count;
}
static ssize_t max_brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "2047\n");
}
static ssize_t resume_brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(last));
}
static DEVICE_ATTR_RW(brightness);
static DEVICE_ATTR_RO(max_brightness);
static DEVICE_ATTR_RO(resume_brightness);
static struct attribute *bl_attrs[] = { &dev_attr_brightness.attr,
	&dev_attr_max_brightness.attr, &dev_attr_resume_brightness.attr, NULL };
ATTRIBUTE_GROUPS(bl);
static void release(void)
{
	if (bus) iounmap(bus);
	if (wrap) iounmap(wrap);
	release_mem_region(0x11d01000, 0x1000);
}
static int __init start(void)
{
	void __iomem *gpio;
	u32 pins;
	int ret;
	if (!of_machine_is_compatible("xiaomi,cannon") || !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x11d01000, 0x1000, "cannon-i2c7"))
		return -EBUSY;
	wrap = ioremap(0x11d04000, 4096);
	bus = ioremap(0x11d01000, 4096);
	gpio = ioremap(0x10005000, 4096);
	if (!gpio || !wrap || !bus) {
		if (gpio) iounmap(gpio);
		release();
		return -ENOMEM;
	}
	pins = (readl(gpio + 0x3d0) >> 28) | ((readl(gpio + 0x3e0) & 15) << 4);
	iounmap(gpio);
	ret = bus_open();
	if (!ret) {
		if (pins != 0x11 || readw(bus+0x34) != 3 || readw(bus+0x24) ||
		    get_reg(1) != 5 || get_reg(2) != 0x60 || get_reg(3) != 0xcd)
			ret = -ENODEV;
		else {
			original = read_code();
			if (original < 0 || original > curve[2047])
				ret = -ERANGE;
			else if (original)
				last = level(original);
		}
	}
	bus_close();
	if (ret)
		goto fail;
	leds = class_create("leds");
	if (IS_ERR(leds)) {
		ret = PTR_ERR(leds);
		goto fail;
	}
	dev = device_create_with_groups(leds, NULL, 0, NULL, bl_groups, "lcd-backlight");
	if (IS_ERR(dev)) {
		ret = PTR_ERR(dev);
		class_destroy(leds);
		goto fail;
	}
	return 0;
fail:
	release();
	return ret;
}
static void __exit stop(void)
{
	device_unregister(dev);
	class_destroy(leds);
	change(original);
	release();
}
module_init(start);
module_exit(stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon LM36273 LED brightness compatibility for kernel #28");
