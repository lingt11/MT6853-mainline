// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/interrupt.h>
#include <linux/pm_wakeirq.h>
#include <linux/mfd/mt6359/registers.h>
#include <linux/mfd/mt6397/rtc.h>

extern int cannon_pmic_rtc_irq(void);
extern struct regmap *cannon_pmic_regmap(void);
#include <linux/of.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/rtc.h>
#include <linux/time64.h>

extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 reg, u16 val);

static int snapshot(int *t)
{
	int i, n, r;
	for (n = 0; n < 4; n++) {
		for (i = 0; i < 7; i++) {
			r = cannon_pmic_read16(0x592 + 2 * i);
			if (r < 0)
				return r;
			t[i] = r;
		}
		if (t[0] == cannon_pmic_read16(0x592))
			return 0;
	}
	return -EIO;
}

static DEFINE_MUTEX(rtc_lock);
static const int masks[7] = { 63, 63, 31, 31, 7, 15, 127 };

static int decode(struct rtc_time *t)
{
	struct tm tm;
	time64_t when;
	if (t->tm_year < 68 || t->tm_year > 195 || t->tm_mon < 0 ||
	    t->tm_mon > 11 || t->tm_mday < 1 || t->tm_mday > 31 ||
	    (unsigned)t->tm_hour > 23 || (unsigned)t->tm_min > 59 ||
	    (unsigned)t->tm_sec > 59)
		return -EINVAL;
	when = mktime64(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
			t->tm_hour, t->tm_min, t->tm_sec);
	time64_to_tm(when, 0, &tm);
	if (tm.tm_mday != t->tm_mday || tm.tm_mon != t->tm_mon)
		return -EINVAL;
	t->tm_wday = tm.tm_wday;
	t->tm_yday = tm.tm_yday;
	t->tm_isdst = 0;
	return 0;
}
static int read_clock(struct rtc_time *t)
{
	int r[7], ret = snapshot(r);
	if (ret)
		return ret;
	t->tm_sec = r[0] & 63;
	t->tm_min = r[1] & 63;
	t->tm_hour = r[2] & 31;
	t->tm_mday = r[3] & 31;
	t->tm_mon = (r[5] & 15) - 1;
	t->tm_year = (r[6] & 127) + 68;
	return decode(t);
}
static int ready(void)
{
	int i, r;
	for (i = 0; i < 500; i++) {
		r = cannon_pmic_read16(0x588);
		if (r < 0)
			return r;
		if (!(r & BIT(6)))
			return 0;
		usleep_range(500, 1000);
	}
	return -ETIMEDOUT;
}
static int set_clock(struct rtc_time *t)
{
	int r[7], i, err;
	int data[] = { t->tm_sec,  t->tm_min,	  t->tm_hour,	  t->tm_mday,
		       t->tm_wday, t->tm_mon + 1, t->tm_year - 68 };
	err = ready();
	if (err)
		return err;
	err = snapshot(r);
	if (err)
		return err;
	for (i = 0; i < 7; i++) {
		err = cannon_pmic_write16(0x592 + 2 * i,
					  (r[i] & ~masks[i]) | data[i]);
		if (err)
			return err;
	}
	err = cannon_pmic_write16(0x5c2, 1);
	return err ? err : ready();
}

static int cannon_rtc_read_time(struct device *dev, struct rtc_time *t)
{
	int ret;

	mutex_lock(&rtc_lock);
	ret = read_clock(t);
	mutex_unlock(&rtc_lock);
	return ret;
}

static int cannon_rtc_set_time(struct device *dev, struct rtc_time *t)
{
	struct rtc_time copy = *t;
	int ret;

	if (decode(&copy))
		return -EINVAL;
	mutex_lock(&rtc_lock);
	ret = set_clock(&copy);
	mutex_unlock(&rtc_lock);
	return ret;
}

static int latch(void)
{
	int ret = cannon_pmic_write16(0x5c2, 1);

	return ret ?: ready();
}

static int arm_alarm(bool enable)
{
	int val = cannon_pmic_read16(MT6359_RTC_IRQ_EN);
	int ret;

	if (val < 0)
		return val;
	val &= ~RTC_IRQ_EN_ONESHOT_AL;
	if (enable)
		val |= RTC_IRQ_EN_ONESHOT_AL;
	ret = cannon_pmic_write16(MT6359_RTC_IRQ_EN, val);
	return ret ?: latch();
}

static int alarm_enable(struct device *dev, unsigned int on)
{
	guard(mutex)(&rtc_lock);
	return ready() ?: arm_alarm(on);
}

static int read_alarm(struct device *dev, struct rtc_wkalrm *al)
{
	int v[7], en;

	guard(mutex)(&rtc_lock);
	en = cannon_pmic_read16(MT6359_RTC_IRQ_EN);
	if (en < 0)
		return en;
	for (int i = 0; i < 7; i++) {
		v[i] = cannon_pmic_read16(MT6359_RTC_AL_SEC + 2 * i);
		if (v[i] < 0)
			return v[i];
		v[i] &= masks[i];
	}
	al->enabled = !!(en & RTC_IRQ_EN_AL);
	al->pending = 0; /* IRQ_STA is read-to-clear. */
	al->time = (struct rtc_time) {
		.tm_sec = v[0], .tm_min = v[1], .tm_hour = v[2],
		.tm_mday = v[3], .tm_mon = v[5] - 1, .tm_year = v[6] + 68,
	};
	if (decode(&al->time)) {
		if (al->enabled)
			return -EINVAL;
		rtc_time64_to_tm(0, &al->time);
	}
	return 0;
}

static int set_alarm(struct device *dev, struct rtc_wkalrm *al)
{
	struct rtc_time t = al->time;
	int data[] = { t.tm_sec, t.tm_min, t.tm_hour, t.tm_mday, 0,
		       t.tm_mon + 1, t.tm_year - 68 };
	struct regmap *map = cannon_pmic_regmap();
	int ret;

	if (decode(&t))
		return -EINVAL;
	guard(mutex)(&rtc_lock);
	ret = ready() ?: arm_alarm(false);
	if (ret)
		return ret;
	ret = cannon_pmic_read16(MT6359_RTC_IRQ_STA);
	if (ret < 0)
		return ret;
	/* Preserve spare bits, including bootloader data in the upper bytes. */
	for (int i = 0; i < 7; i++) {
		if (i == 4)
			continue;
		ret = regmap_update_bits(map, MT6359_RTC_AL_SEC + 2 * i,
					 masks[i], data[i]);
		if (ret)
			return ret;
	}
	ret = cannon_pmic_write16(MT6359_RTC_AL_MASK, RTC_AL_MASK_DOW);
	return ret ?: arm_alarm(al->enabled);
}

static irqreturn_t alarm_event(int irq, void *arg)
{
	struct rtc_device *rtc = arg;
	int status;

	mutex_lock(&rtc_lock);
	status = cannon_pmic_read16(MT6359_RTC_IRQ_STA);
	if (status >= 0 && (status & RTC_IRQ_STA_AL) && arm_alarm(false))
		dev_warn_ratelimited(&rtc->dev, "cannot disable RTC alarm\n");
	mutex_unlock(&rtc_lock);
	if (status < 0 || !(status & RTC_IRQ_STA_AL))
		return IRQ_NONE;
	pm_wakeup_event(rtc->dev.parent, 500);
	rtc_update_irq(rtc, 1, RTC_IRQF | RTC_AF);
	return IRQ_HANDLED;
}

static void release_alarm(void *arg)
{
	struct device *dev = arg;

	dev_pm_clear_wake_irq(dev);
	device_init_wakeup(dev, false);
	regmap_update_bits(cannon_pmic_regmap(), MT6359_SCK_TOP_INT_CON0, 1, 0);
}

static int setup_alarm(struct rtc_device *rtc)
{
	struct device *dev = rtc->dev.parent;
	int irq = cannon_pmic_rtc_irq();
	int ret;

	if (irq < 0)
		return irq;
	ret = devm_request_threaded_irq(dev, irq, NULL, alarm_event,
					IRQF_ONESHOT, "cannon-rtc", rtc);
	if (ret)
		return ret;
	ret = device_init_wakeup(dev, true);
	if (!ret)
		ret = dev_pm_set_wake_irq(dev, irq);
	if (!ret)
		ret = regmap_update_bits(cannon_pmic_regmap(),
					 MT6359_SCK_TOP_INT_CON0, 1, 1);
	if (ret) {
		dev_pm_clear_wake_irq(dev);
		device_init_wakeup(dev, false);
		devm_free_irq(dev, irq, rtc);
		return ret;
	}
	return devm_add_action_or_reset(dev, release_alarm, dev);
}

static const struct rtc_class_ops clock_only_ops = {
	.read_time = cannon_rtc_read_time,
	.set_time = cannon_rtc_set_time,
};

static const struct rtc_class_ops cannon_rtc_ops = {
	.read_alarm = read_alarm,
	.set_alarm = set_alarm,
	.alarm_irq_enable = alarm_enable,
	.read_time = cannon_rtc_read_time,
	.set_time = cannon_rtc_set_time,
};

/*
 * Android/LK reboot-to-fastboot: set the MT6359P RTC_PDN1 bit 13
 * (fastboot) before reset, matching vendor rtc_mark_fast().  LK checks
 * this bit in boot_mode_select() to enter fastboot.
 */
static int fastboot_notify(struct notifier_block *nb, unsigned long action,
			   void *data)
{
	const char *cmd = data;
	int i, r, v;

	if (!cmd || strcmp(cmd, "bootloader"))
		return NOTIFY_DONE;

	guard(mutex)(&rtc_lock);
	v = cannon_pmic_read16(0x5b4);
	if (v >= 0) {
		cannon_pmic_write16(0x5b4, v | BIT(13));
		/* Latch the RTC register write and wait for RTC CBUSY. */
		cannon_pmic_write16(0x5c2, 1);
		for (i = 0; i < 500; i++) {
			r = cannon_pmic_read16(0x588);
			if (r < 0 || !(r & BIT(6)))
				break;
			usleep_range(500, 1000);
		}
	}

	return NOTIFY_DONE;
}

static struct notifier_block fastboot_nb = {
	.notifier_call = fastboot_notify,
	.priority = 128,
};



static int __init start(struct platform_device *pdev)
{
	struct rtc_device *rtc;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    cannon_pmic_read16(8) != 0x5930)
		return -ENODEV;

	rtc = devm_rtc_allocate_device(&pdev->dev);
	if (IS_ERR(rtc)) {
		ret = PTR_ERR(rtc);
		return ret;
	}
	ret = setup_alarm(rtc);
	if (ret)
		dev_warn(&pdev->dev, "alarm IRQ unavailable: %d\n", ret);
	rtc->ops = ret ? &clock_only_ops : &cannon_rtc_ops;
	rtc->range_min = mktime64(1968, 1, 1, 0, 0, 0);
	rtc->range_max = mktime64(2095, 12, 31, 23, 59, 59);

	ret = devm_rtc_register_device(rtc);
	if (ret) {
		return ret;
	}

	/* Seed an unset wall clock only. A reload must not undo NTP. */
	if (!IS_ENABLED(CONFIG_RTC_HCTOSYS) &&
	    ktime_get_real_seconds() < mktime64(2025, 1, 1, 0, 0, 0)) {
		struct rtc_time tm;

		if (!rtc_read_time(rtc, &tm) && tm.tm_year >= 125) {
			struct timespec64 ts = { .tv_sec = rtc_tm_to_time64(&tm) };

			if (ktime_get_real_seconds() < mktime64(2025, 1, 1, 0, 0, 0) &&
			    do_settimeofday64(&ts))
				dev_warn(&pdev->dev, "cannot seed UTC from RTC\n");
		}
	}
	register_reboot_notifier(&fastboot_nb);
	return 0;
}

static void stop(void)
{
	unregister_reboot_notifier(&fastboot_nb);
}

static void cannon_remove(struct platform_device *pdev)
{
	stop();
}

static const struct of_device_id cannon_match[] = {
	{ .compatible = "xiaomi,cannon-rtc" }, {}
};
MODULE_DEVICE_TABLE(of, cannon_match);

static struct platform_driver cannon_driver = {
	.driver = {
		.name = "cannon-rtc",
		.of_match_table = cannon_match,
		.suppress_bind_attrs = true,
	},
	.remove = cannon_remove,
};
module_platform_driver_probe(cannon_driver, start);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359P RTC");
