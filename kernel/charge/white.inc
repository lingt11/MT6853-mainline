// SPDX-License-Identifier: GPL-2.0-only
/* MT6360 ISNK1 only. The other sinks and flash channels are independent. */
#include <linux/leds.h>
static bool white_registered;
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

static enum led_brightness white_get(struct led_classdev *led)
{
	int ret = white_update(-1);

	return ret < 0 ? led->brightness : min(ret, 3);
}

static int white_set(struct led_classdev *led, enum led_brightness value)
{
	return value <= 3 ? white_update(value) : -ERANGE;
}

static struct led_classdev white = {
	.name = "white",
	.max_brightness = 3,
	.flags = LED_RETAIN_AT_SHUTDOWN | LED_REJECT_NAME_CONFLICT,
	.brightness_get = white_get,
	.brightness_set_blocking = white_set,
};

static void start_white(void)
{
	int ret = led_classdev_register(parent, &white);

	if (ret)
		pr_warn("cannon-white: registration failed (%d)\n", ret);
	else
		white_registered = true;
}

static void stop_white(void)
{
	if (!white_registered)
		return;
	led_classdev_unregister(&white);
	if (white_update(-2))
		pr_warn("cannon-white: restore failed\n");
}
