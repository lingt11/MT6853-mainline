// SPDX-License-Identifier: GPL-2.0-only
/* Cannon-only I2C7 LM36273. No writes to panel bias or HBM. */
#include "bus.inc"
#include <linux/device.h>
#include <linux/leds.h>
#include <linux/backlight.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include "curve.inc"
static struct clk *supply_clk;
static DEFINE_MUTEX(lock);
static struct backlight_device *bdev;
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

int cannon_lm36273_backlight_set(int on)
{
	int ret;

	mutex_lock(&lock);
	ret = change(on ? curve[last] : 0);
	mutex_unlock(&lock);
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_lm36273_backlight_set);

int cannon_lm36273_bias_enable(int enable, int delay_ms)
{
	int ret = 0;

	if (delay_ms > 100)
		delay_ms = 100;
	mutex_lock(&lock);
	if (bus_open()) {
		ret = -EIO;
		goto out;
	}
	if (enable) {
		/* enable VPOS then VNEG */
		ret = transfer(0x09, 0x9c);
		mdelay(delay_ms);
		if (!ret)
			ret = transfer(0x09, 0x9e);
	} else {
		/* disable VNEG then VPOS, then bias supply */
		ret = transfer(0x09, 0x9c);
		mdelay(delay_ms);
		if (!ret)
			ret = transfer(0x09, 0x98);
		if (!ret)
			ret = transfer(0x09, 0x18);
	}
	bus_close();
out:
	mutex_unlock(&lock);
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_lm36273_bias_enable);

int cannon_lm36273_bias_conf(void)
{
	static const u8 conf[][2] = {
		{ 0x02, 0x60 }, /* BC1: disable PWM */
		{ 0x03, 0x85 }, /* BC2: disable dimming */
		{ 0x0c, 0x24 }, /* bias boost voltage */
		{ 0x0d, 0x1e }, /* VPOS +5.5V */
		{ 0x0e, 0x1e }, /* VNEG -5.5V */
	};
	int i, ret = 0;

	mutex_lock(&lock);
	if (bus_open()) {
		ret = -EIO;
		goto out;
	}
	for (i = 0; i < ARRAY_SIZE(conf); i++) {
		ret = transfer(conf[i][0], conf[i][1]);
		if (ret)
			break;
	}
	bus_close();
out:
	mutex_unlock(&lock);
	return ret;
}
EXPORT_SYMBOL_GPL(cannon_lm36273_bias_conf);
static int bl_get_brightness(struct backlight_device *bd);

static enum led_brightness lcd_get(struct led_classdev *led)
{
	return bl_get_brightness(bdev);
}

static int lcd_set(struct led_classdev *led, enum led_brightness v)
{
	if (v >= ARRAY_SIZE(curve))
		return -EINVAL;
	return backlight_device_set_brightness(bdev, v);
}

static ssize_t resume_brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "%d\n", READ_ONCE(last));
}
static DEVICE_ATTR_RO(resume_brightness);
static struct attribute *bl_attrs[] = { &dev_attr_resume_brightness.attr, NULL };
ATTRIBUTE_GROUPS(bl);

static struct led_classdev lcd = {
	.name = "lcd-backlight",
	.max_brightness = ARRAY_SIZE(curve) - 1,
	.flags = LED_RETAIN_AT_SHUTDOWN | LED_REJECT_NAME_CONFLICT,
	.brightness_get = lcd_get,
	.brightness_set_blocking = lcd_set,
	.groups = bl_groups,
};

static int bl_get_brightness(struct backlight_device *bd)
{
	int code, v;

	mutex_lock(&lock);
	code = bus_open();
	if (!code)
		code = read_code();
	bus_close();
	if (code < 0)
		v = bd->props.brightness;
	else
		v = code && code == curve[last] ? last : level(code);
	mutex_unlock(&lock);
	return v;
}

static int bl_update_status(struct backlight_device *bd)
{
	unsigned int v = bd->props.brightness;
	int ret;

	if (v >= ARRAY_SIZE(curve))
		return -EINVAL;
	mutex_lock(&lock);
	ret = change(curve[v]);
	if (!ret && v)
		last = v;
	mutex_unlock(&lock);
	return ret;
}

static const struct backlight_ops bl_ops = {
	.get_brightness = bl_get_brightness,
	.update_status = bl_update_status,
};
static void release(void)
{
	if (bus) iounmap(bus);
	if (!IS_ERR_OR_NULL(leaf))
		clk_put(leaf);
	cannon_clk_drop(supply_clk);
	release_mem_region(0x11d01000, 0x1000);
}
static int __init start(void)
{
	int clkret;
	void __iomem *gpio;
	u32 pins;
	int ret;
	if (!of_machine_is_compatible("xiaomi,cannon") || !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x11d01000, 0x1000, "cannon-i2c7"))
		return -EBUSY;
	clkret = cannon_clk_hold(&supply_clk, "mediatek,mt8192-topckgen", CLK_TOP_I2C_SEL, 124800000);
	if (clkret) {
		release();
		return clkret;
	}
	leaf = cannon_clk_get(CANNON_LOCAL, 1);
	if (IS_ERR(leaf)) {
		release();
		return PTR_ERR(leaf);
	}
	bus = ioremap(0x11d01000, 4096);
	gpio = ioremap(0x10005000, 4096);
	if (!gpio || !bus) {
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
	{
		struct device *gpu = bus_find_device_by_name(&platform_bus_type, NULL,
							      "13000000.gpu");
		struct backlight_properties props = {
			.type = BACKLIGHT_RAW,
			.max_brightness = 2047,
			.brightness = last,
		};

		bdev = backlight_device_register("cannon-bl", gpu, NULL,
						 &bl_ops, &props);
		if (gpu)
			put_device(gpu);
		if (IS_ERR(bdev)) {
			ret = PTR_ERR(bdev);
			bdev = NULL;
			goto fail;
		}
	}
	ret = led_classdev_register(NULL, &lcd);
	if (ret) {
		backlight_device_unregister(bdev);
		goto fail;
	}
	return 0;
fail:
	release();
	return ret;
}
static void __exit stop(void)
{
	led_classdev_unregister(&lcd);
	backlight_device_unregister(bdev);
	change(original);
	release();
}
module_init(start);
module_exit(stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon LM36273 backlight and LED class");
