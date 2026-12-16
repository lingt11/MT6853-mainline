// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include <linux/delay.h>
#include <linux/time64.h>
extern int cannon_pmic_read16(u16 reg);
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
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/capability.h>
#include <linux/mutex.h>
#include <linux/rtc.h>
#include <linux/reboot.h>
extern int cannon_pmic_write16(u16 reg, u16 val);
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
static long rtc_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct rtc_time t = {};
	void __user *u = (void __user *)arg;
	int ret;
	switch (cmd) {
	case RTC_RD_TIME:
		mutex_lock(&rtc_lock);
		ret = read_clock(&t);
		mutex_unlock(&rtc_lock);
		if (ret)
			return ret;
		return copy_to_user(u, &t, sizeof(t)) ? -EFAULT : 0;
	case RTC_SET_TIME:
		if (!capable(CAP_SYS_TIME))
			return -EPERM;
		if (copy_from_user(&t, u, sizeof(t)))
			return -EFAULT;
		if (decode(&t))
			return -EINVAL;
		mutex_lock(&rtc_lock);
		ret = set_clock(&t);
		mutex_unlock(&rtc_lock);
		return ret;
	default:
		return -ENOTTY;
	}
}
static const struct file_operations ops = { .owner = THIS_MODULE,
					    .unlocked_ioctl = rtc_ioctl };
static struct miscdevice dev = { .minor = MISC_DYNAMIC_MINOR,
				 .name = "rtc0",
				 .fops = &ops,
				 .mode = 0600 };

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

static int __init start(void)
{
	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    cannon_pmic_read16(8) != 0x5930)
		return -ENODEV;
	if (misc_register(&dev))
		return -ENODEV;
	register_reboot_notifier(&fastboot_nb);
	return 0;
}
static void __exit stop(void)
{
	unregister_reboot_notifier(&fastboot_nb);
	misc_deregister(&dev);
}
module_init(start);
module_exit(stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359P RTC time ioctls for #28 without RTC_CLASS");
