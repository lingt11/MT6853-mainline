// SPDX-License-Identifier: GPL-2.0-only
/* MT6360 ISNK1 only. The other sinks and flash channels are independent. */
extern struct class *cannon_led_class(void);
static struct device *white_dev;
static bool white_owned;
static u8 saved_enable, saved_level;

static int white_update(int level)
{
	int enable, sink, ret;

	mutex_lock(&state_lock);
	ret = bus_open();
	if (ret)
		goto out;
	ret = -EIO;
	if (get_reg(0) != 0x53)
		goto out;
	enable = get_reg(0x80);
	sink = get_reg(0x81);
	if (enable < 0 || sink < 0)
		goto out;
	if (level == -1) {
		ret = enable & BIT(7) ? sink & 31 : 0;
		goto out;
	}
	if (level == -2) {
		if (!white_owned) {
			ret = 0;
			goto out;
		}
		if (fled_write(0x80, enable & ~BIT(7)) ||
		    fled_write(0x81, saved_level) ||
		    fled_write(0x80, saved_enable))
			goto out;
		white_owned = false;
		ret = 0;
		goto out;
	}
	if (!white_owned) {
		saved_enable = enable;
		saved_level = sink;
		white_owned = true;
	}
	/* Disconnect charger indication before selecting software brightness.
	 * Preserve the mode bits, 2 mA per step. */
	enable = (enable | BIT(3)) & ~BIT(7);
	if (fled_write(0x80, enable) ||
	    fled_write(0x81, (sink & ~GENMASK(4, 0)) | level) ||
	    (level && fled_write(0x80, enable | BIT(7)))) {
		if (fled_write(0x80, enable))
			pr_warn("cannon-white: off unconfirmed\n");
		goto out;
	}
	ret = 0;
out:
	bus_close();
	mutex_unlock(&state_lock);
	return ret;
}

static ssize_t brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	int ret = white_update(-1);

	return ret < 0 ? ret : sysfs_emit(buf, "%d\n", ret);
}
static ssize_t brightness_store(struct device *d, struct device_attribute *a,
				const char *buf, size_t count)
{
	unsigned int value;
	int ret = kstrtouint(buf, 10, &value);

	if (ret)
		return ret;
	if (value > 3)
		return -ERANGE;
	ret = white_update(value);
	if (ret)
		return ret;
	return count;
}
static ssize_t max_brightness_show(struct device *d, struct device_attribute *a, char *buf)
{
	return sysfs_emit(buf, "3\n");
}
static DEVICE_ATTR_RW(brightness);
static DEVICE_ATTR_RO(max_brightness);
static struct attribute *white_attrs[] = {
	&dev_attr_brightness.attr, &dev_attr_max_brightness.attr, NULL,
};
ATTRIBUTE_GROUPS(white);

static void start_white(void)
{
	struct class *(*get_class)(void) = symbol_get(cannon_led_class);
	struct device *d;

	if (!get_class)
		return;
	d = device_create_with_groups(get_class(), parent, 0, NULL, white_groups, "white");
	if (IS_ERR(d)) {
		symbol_put(cannon_led_class);
		return;
	}
	white_dev = d;
}

static void stop_white(void)
{
	if (!white_dev)
		return;
	device_unregister(white_dev);
	if (white_update(-2))
		pr_warn("cannon-white: restore failed\n");
	symbol_put(cannon_led_class);
}
