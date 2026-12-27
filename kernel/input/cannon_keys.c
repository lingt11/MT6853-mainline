// SPDX-License-Identifier: GPL-2.0-only
/*
 * Cannon (MT6853) keys: volume up/down via the MTK keypad controller
 * (0x10010000, KP_MEM1 bit0/1 active low) and power via the MT6359P
 * PMIC TOPSTATUS register (bit1, active low) read through the SWINF2
 * helpers exported by cannon_battery.
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/input.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/workqueue.h>
#include <linux/suspend.h>

#define KP_BASE		0x10010000
#define KP_MEM1		0x04
#define KP_DEBOUNCE	0x18
#define KP_EN		0x24

struct key_mon {
	bool stable;
	bool cand;
	int count;
	int code;
	const char *name;
};

static void __iomem *kp;
extern int cannon_pmic_read16(u16 reg);
static int (*pmic_read16)(u16 reg);
static struct input_dev *keys_input;
static bool debug;
module_param(debug, bool, 0644);

static struct key_mon keys[3];
static bool sleeping;
static unsigned long polls;
module_param(polls, ulong, 0444);
static unsigned int wake_after = 15;
module_param(wake_after, uint, 0600);
MODULE_PARM_DESC(wake_after, "Automatic wake delay in seconds, 0 for power key only");
static void wake_timeout(struct work_struct *w)
{
	if (READ_ONCE(sleeping)) {
		pr_info("suspend timeout wake\n");
		pm_system_wakeup();
	}
}
static DECLARE_DELAYED_WORK(wake_timer, wake_timeout);

static void keypad_restore(void)
{
	if (!(readl(kp + KP_EN) & 1))
		writel(1, kp + KP_EN);
	writew(0x400, kp + KP_DEBOUNCE);
}

static int key_pm(struct notifier_block *nb, unsigned long event, void *unused)
{
	unsigned int seconds = READ_ONCE(wake_after);
	int v;

	switch (event) {
	case PM_SUSPEND_PREPARE:
		/* Polling and delayed work are not wake sources for suspend-to-RAM. */
		if (pm_suspend_target_state != PM_SUSPEND_TO_IDLE)
			return notifier_from_errno(-EOPNOTSUPP);
		v = pmic_read16(0x2a);
		if (v < 0 || !(v & BIT(1)))
			return NOTIFY_BAD;
		WRITE_ONCE(sleeping, true);
		if (seconds)
			schedule_delayed_work(&wake_timer, min(seconds, 86400U) * HZ);
		break;
	case PM_POST_SUSPEND:
		if (READ_ONCE(sleeping))
			keypad_restore();
		WRITE_ONCE(sleeping, false);
		cancel_delayed_work_sync(&wake_timer);
		break;
	}
	return NOTIFY_OK;
}
static struct notifier_block key_pm_nb = { .notifier_call = key_pm };

static void key_mon_init(struct key_mon *k, int code, const char *name, bool state)
{
	k->code = code;
	k->name = name;
	k->stable = state;
	k->cand = state;
	k->count = 0;
	/* Seed EVIOCGKEY state before this input device is registered. */
	input_report_key(keys_input, code, state);
}

static void key_mon_update(struct key_mon *k, bool raw)
{
	if (raw == k->stable) {
		k->count = 0;
		return;
	}
	if (k->count == 0 || raw != k->cand) {
		k->cand = raw;
		k->count = 1;
		return;
	}
	if (++k->count < 3)
		return;
	k->stable = raw;
	k->count = 0;
	if (raw && k->code == KEY_POWER && READ_ONCE(sleeping)) {
		pr_info("power key wake\n");
		pm_system_wakeup();
	}
	input_report_key(keys_input, k->code, raw);
	input_sync(keys_input);
	if (debug)
		pr_info("%s %s\n", k->name, raw ? "pressed" : "released");
}

static void key_poll_work(struct work_struct *w)
{
	bool suspended = READ_ONCE(sleeping);
	u16 mem1 = suspended ? 0x3 : readw(kp + KP_MEM1);
	bool volup = !(mem1 & BIT(0));
	bool voldn = !(mem1 & BIT(1));
	unsigned int delay = suspended ? 30 : 24;
	int v;

	polls++;
	v = pmic_read16(0x2a);
	if (!suspended) {
		key_mon_update(&keys[0], volup);
		key_mon_update(&keys[1], voldn);
	}
	if (v >= 0)
		key_mon_update(&keys[2], !(v & BIT(1)));
	else
		keys[2].count = 0; /* Failed reads break the debounce sequence. */
	/* Keep the original debounce cadence from the first edge to release. */
	if (!suspended) {
		for (int i = 0; i < ARRAY_SIZE(keys); i++)
			if (keys[i].count || keys[i].stable)
				delay = 10;
	}
	schedule_delayed_work(to_delayed_work(w), msecs_to_jiffies(delay));
}

static DECLARE_DELAYED_WORK(key_poll_dw, key_poll_work);

static int __init cannon_keys_init(void)
{
	u16 mem1;
	int v;
	bool volup, voldn, pwr = false;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;

	kp = ioremap(KP_BASE, 0x1000);
	if (!kp)
		return -ENOMEM;

	pmic_read16 = symbol_get(cannon_pmic_read16);
	if (!pmic_read16) {
		pr_err("cannon_battery PMIC export missing\n");
		iounmap(kp);
		return -EPROBE_DEFER;
	}
	keypad_restore();

	keys_input = input_allocate_device();
	if (!keys_input) {
		symbol_put(cannon_pmic_read16);
		iounmap(kp);
		return -ENOMEM;
	}
	keys_input->name = "cannon-keys";
	keys_input->phys = "input/keys";
	keys_input->id.bustype = BUS_HOST;
	__set_bit(EV_KEY, keys_input->evbit);
	__set_bit(KEY_VOLUMEUP, keys_input->keybit);
	__set_bit(KEY_VOLUMEDOWN, keys_input->keybit);
	__set_bit(KEY_POWER, keys_input->keybit);

	mem1 = readw(kp + KP_MEM1);
	volup = !(mem1 & BIT(0));
	voldn = !(mem1 & BIT(1));
	v = pmic_read16(0x2a);
	if (v >= 0)
		pwr = !((v >> 1) & 1);
	key_mon_init(&keys[0], KEY_VOLUMEUP, "volume-up", volup);
	key_mon_init(&keys[1], KEY_VOLUMEDOWN, "volume-down", voldn);
	key_mon_init(&keys[2], KEY_POWER, "power", pwr);
	input_sync(keys_input);

	if (input_register_device(keys_input)) {
		input_free_device(keys_input);
		symbol_put(cannon_pmic_read16);
		iounmap(kp);
		return -ENOMEM;
	}
	if (register_pm_notifier(&key_pm_nb)) {
		input_unregister_device(keys_input);
		symbol_put(cannon_pmic_read16);
		iounmap(kp);
		return -EINVAL;
	}
	schedule_delayed_work(&key_poll_dw, msecs_to_jiffies(10));
	pr_info("ready (mem1=%04x top=%02x)\n", mem1, v);
	return 0;
}

static void __exit cannon_keys_exit(void)
{
	unregister_pm_notifier(&key_pm_nb);
	cancel_delayed_work_sync(&wake_timer);
	cancel_delayed_work_sync(&key_poll_dw);
	if (keys_input)
		input_unregister_device(keys_input);
	if (pmic_read16)
		symbol_put(cannon_pmic_read16);
	iounmap(kp);
}
module_init(cannon_keys_init);
module_exit(cannon_keys_exit);
MODULE_DESCRIPTION("Cannon MT6853 volume and power keys");
MODULE_LICENSE("GPL");
