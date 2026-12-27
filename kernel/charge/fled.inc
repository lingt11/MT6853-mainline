// SPDX-License-Identifier: GPL-2.0-only
/* MT6360 PMU FLED1. Share I2C5 ownership with the charging guard.
 * Pulse request duration is bounded in software. A failed shutdown
 * transaction can leave torch enabled.
 */
static bool resume_hold;
module_param(resume_hold, bool, 0400);
MODULE_PARM_DESC(resume_hold, "Transfer a verified paused guard during live replacement");

enum fled_shutdown_state {
	FLED_SHUTDOWN_NOT_CHECKED,
	FLED_SHUTDOWN_CONFIRMED,
	FLED_SHUTDOWN_UNCONFIRMED,
};

static enum fled_shutdown_state fled_shutdown_status;

static int fled_write(u8 reg, u8 val)
{
	if (transfer(reg, val) || get_reg(reg) != val)
		return -EIO;
	return 0;
}

static int fled_pulse(bool flash, unsigned int ms)
{
	int en, cur, timeout, ret = -EIO, i, temp, uv;
	u8 reg = flash ? 0x74 : 0x75;
	u8 mask = flash ? 0x7f : 0x1f;
	u8 mode = flash ? 6 : 10;
	bool off = false;

	if (otg_busy || error || !samples || fault || READ_ONCE(thermal_inhibit) ||
	    sensor(bat, POWER_SUPPLY_PROP_TEMP, &temp) || temp < 100 || temp >= 400 ||
	    sensor(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &uv) || uv < 3500000)
		return -EAGAIN;
	if (bus_open())
		goto close;
	en = get_reg(0x7e);
	cur = get_reg(reg);
	timeout = get_reg(0x73);
	if ((get_reg(0) & 0xf0) != 0x50 || en < 0 || (en & 15) ||
	    cur < 0 || timeout < 0)
		goto close;
	if (fled_write(reg, cur & ~mask))
		goto restore;
	if (flash && fled_write(0x73, timeout & 0x80))
		goto restore;
	ret = fled_write(0x7e, en | mode);
	if (!ret)
		msleep(ms);
	for (i = 0; i < 4; i++) {
		if (!fled_write(0x7e, en)) {
			off = true;
			break;
		}
		usleep_range(1000, 2000);
	}
	WRITE_ONCE(fled_shutdown_status, off ? FLED_SHUTDOWN_CONFIRMED :
		   FLED_SHUTDOWN_UNCONFIRMED);
	if (!off) {
		pr_err("cannon-fled: shutdown unconfirmed\n");
		ret = -EIO;
		goto close;
	}
restore:
	if (flash && fled_write(0x73, timeout))
		ret = -EIO;
	if (fled_write(reg, cur))
		ret = -EIO;
	pr_info("cannon-fled: mode=%x duration=%ums off=%d result=%d\n",
		mode, ms, off, ret);
close:
	bus_close();
	return ret;
}

static ssize_t torch_ms_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	unsigned int ms;
	int ret;

	if (kstrtouint(buf, 10, &ms) || !ms || ms > 1000)
		return -EINVAL;
	mutex_lock(&state_lock);
	ret = fled_pulse(false, ms);
	mutex_unlock(&state_lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(torch_ms);

static ssize_t flash_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	int ret;

	if (!sysfs_streq(buf, "1"))
		return -EINVAL;
	mutex_lock(&state_lock);
	ret = fled_pulse(true, 40);
	mutex_unlock(&state_lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(flash);

static ssize_t shutdown_status_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	switch (READ_ONCE(fled_shutdown_status)) {
	case FLED_SHUTDOWN_CONFIRMED:
		return sysfs_emit(buf, "confirmed\n");
	case FLED_SHUTDOWN_UNCONFIRMED:
		return sysfs_emit(buf, "unconfirmed\n");
	default:
		return sysfs_emit(buf, "not_checked\n");
	}
}
static DEVICE_ATTR_RO(shutdown_status);

static struct attribute *fled_attrs[] = {
	&dev_attr_torch_ms.attr, &dev_attr_flash.attr,
	&dev_attr_shutdown_status.attr, NULL
};
ATTRIBUTE_GROUPS(fled);

/* A synchronous software strobe uses the same guards and verified off
 * sequence as the board interface. Never keep the channel armed.
 */
int cannon_flash_once(void);
int cannon_flash_once(void)
{
	guard(mutex)(&state_lock);
	if (!bat || IS_ERR(bat) || !charger || IS_ERR(charger))
		return -ENODEV;
	return fled_pulse(true, 40);
}
EXPORT_SYMBOL_GPL(cannon_flash_once);

#include <linux/led-class-flash.h>

/* FLED1 has a hardware timeout in strobe mode only. Never translate
 * generic LED triggers or a brightness write into a sustained torch.
 */
static int strobe_only(struct led_classdev *led, enum led_brightness level)
{
	return level ? -EOPNOTSUPP : 0;
}

static int strobe_status(struct led_classdev_flash *f, bool *active)
{
	int ret;

	guard(mutex)(&state_lock);
	ret = bus_open();
	if (!ret)
		ret = get_reg(0x7e);
	bus_close();
	if (ret < 0)
		return ret;
	*active = (ret & 6) == 6;
	return 0;
}

static int strobe_set(struct led_classdev_flash *f, bool on)
{
	bool active;
	int ret;

	if (on)
		return cannon_flash_once();
	/* The common mutex serializes this read after pulse shutdown. */
	ret = strobe_status(f, &active);
	return ret ?: (active ? -EBUSY : 0);
}

static const struct led_flash_ops strobe_ops = {
	.strobe_set = strobe_set,
	.strobe_get = strobe_status,
};
static struct led_classdev_flash rear_flash = {
	.led_cdev = {
		.name = "rear:flash",
		.flags = LED_DEV_CAP_FLASH | LED_RETAIN_AT_SHUTDOWN | LED_REJECT_NAME_CONFLICT,
		.max_brightness = 1,
		.brightness_set_blocking = strobe_only,
	},
	.ops = &strobe_ops,
};
static bool flash_registered;

static void register_flash(void)
{
	int ret = led_classdev_flash_register(parent, &rear_flash);

	if (ret)
		pr_warn("cannon-fled: flash registration failed (%d)\n", ret);
	else
		flash_registered = true;
}
