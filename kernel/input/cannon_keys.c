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
#include <linux/power_supply.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/irqdomain.h>
#include <linux/mfd/mt6359/registers.h>
#include <linux/mfd/mt6359/core.h>
#include <linux/notifier.h>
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
	unsigned long next_sample;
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
		v = pmic_read16(MT6359_TOPSTATUS);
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
		k->next_sample = jiffies + msecs_to_jiffies(10);
		k->count = 1;
		return;
	}
	if (time_before(jiffies, k->next_sample))
		return;
	k->next_sample = jiffies + msecs_to_jiffies(10);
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

static void key_poll_work(struct work_struct *w);
static DECLARE_DELAYED_WORK(key_poll_dw, key_poll_work);

/* Stock Cannon wiring: the keypad has its own SPI, while EINT118
 * carries all MT6359P events. Never drain another PMIC function. */
#define POWER_BITS (BIT(0) | BIT(2))
#define CHR_EDGE BIT(MT6359_IRQ_CHRDET_EDGE - MT6359_IRQ_PSC_BASE)
#define PSC_OWNED (POWER_BITS | CHR_EDGE)
#define VOL_EVENT BIT(0)
#define PWR_EVENT BIT(1)
static unsigned int vol_irq, pwr_irq, confirmed;
static unsigned long events;
static bool key_irqs = true;
static bool pwr_blocked, pwr_ready;
static unsigned int missed;
static BLOCKING_NOTIFIER_HEAD(audio_irq);
module_param(pwr_blocked, bool, 0444);

int cannon_accdet_notify(struct notifier_block *nb, bool add);
int cannon_accdet_notify(struct notifier_block *nb, bool add)
{
	if (!add)
		return blocking_notifier_chain_unregister(&audio_irq, nb);
	if (!READ_ONCE(pwr_ready) || READ_ONCE(pwr_blocked))
		return -ENXIO;
	return blocking_notifier_chain_register(&audio_irq, nb);
}
EXPORT_SYMBOL_GPL(cannon_accdet_notify);
static u16 added_bits;
extern int cannon_pmic_write16(u16 addr, u16 data);
static typeof(&cannon_pmic_write16) pmic_write16;
module_param(key_irqs, bool, 0444);
module_param(confirmed, uint, 0444);
MODULE_PARM_DESC(confirmed, "Observed key sources: bit 0 keypad, bit 1 PMIC");

static irqreturn_t volume_event(int irq, void *data)
{
	set_bit(0, &events);
	mod_delayed_work(system_dfl_wq, &key_poll_dw, 0);
	return IRQ_HANDLED;
}

static irqreturn_t power_event(int irq, void *data)
{
	int top, status;

	/* EINT118 is level triggered. Drain owned sources before unmasking,
	 * including a power edge arriving during ACCDET acknowledgement.
	 */
	for (int i = 0; i < 4; i++) {
		top = pmic_read16(MT6359_TOP_INT_STATUS0);
		if (!top)
			return IRQ_HANDLED;
		if (top < 0)
			break;
		if (top & BIT(MT6359_PSC_TOP)) {
			status = pmic_read16(MT6359_PSC_TOP_INT_STATUS0);
			if (status >= 0 && (status & PSC_OWNED) &&
			    !pmic_write16(MT6359_PSC_TOP_INT_STATUS0, status & PSC_OWNED)) {
				if (status & POWER_BITS) {
					set_bit(1, &events);
					mod_delayed_work(system_dfl_wq, &key_poll_dw, 0);
				}
				if (status & CHR_EDGE) {
					struct power_supply *usb = power_supply_get_by_name("usb");

					if (usb) {
						power_supply_changed(usb);
						power_supply_put(usb);
					}
				}
			}
		}
		if (top & BIT(MT6359_AUD_TOP))
			blocking_notifier_call_chain(&audio_irq, top, NULL);
	}
	if (pmic_read16(MT6359_TOP_INT_STATUS0) == 0)
		return IRQ_HANDLED;
	/* Unrelated level or bus fault: do not retrigger indefinitely. */
	disable_irq_nosync(irq);
	WRITE_ONCE(pwr_blocked, true);
	blocking_notifier_call_chain(&audio_irq, 0, NULL);
	mod_delayed_work(system_dfl_wq, &key_poll_dw, 0);
	return IRQ_HANDLED;
}

static void key_poll_work(struct work_struct *w)
{
	bool suspended = READ_ONCE(sleeping);
	unsigned long pending = xchg(&events, 0);
	u16 mem1 = suspended ? 0x3 : readw(kp + KP_MEM1);
	bool volup = !(mem1 & BIT(0));
	bool voldn = !(mem1 & BIT(1));
	unsigned int delay = suspended ? 30 : 24;
	int v;

	polls++;
	v = pmic_read16(MT6359_TOPSTATUS);
	if (!suspended) {
		if (pending & VOL_EVENT) {
			if (volup || voldn) {
				confirmed |= VOL_EVENT;
				missed &= ~VOL_EVENT;
			}
		} else if ((volup && !keys[0].stable && !keys[0].count) ||
			   (voldn && !keys[1].stable && !keys[1].count)) {
			confirmed &= ~VOL_EVENT;
			missed |= VOL_EVENT;
		}
		key_mon_update(&keys[0], volup);
		key_mon_update(&keys[1], voldn);
	}
	if (v < 0 || READ_ONCE(pwr_blocked))
		confirmed &= ~PWR_EVENT;
	else if (pending & PWR_EVENT) {
		confirmed |= PWR_EVENT;
		missed &= ~PWR_EVENT;
	} else if (!(v & BIT(1)) && !keys[2].stable && !keys[2].count) {
		confirmed &= ~PWR_EVENT;
		missed |= PWR_EVENT;
	}
	if (v >= 0)
		key_mon_update(&keys[2], !(v & BIT(1)));
	else
		keys[2].count = 0; /* Failed reads break the debounce sequence. */
	/* Keep the original debounce cadence from the first edge to release. */
	if (!suspended) {
		if (vol_irq && READ_ONCE(pwr_ready) && !READ_ONCE(pwr_blocked) &&
		    !missed && v >= 0)
			delay = confirmed == (VOL_EVENT | PWR_EVENT) ? 250 : 64;
		for (int i = 0; i < ARRAY_SIZE(keys); i++)
			if (keys[i].count || keys[i].stable)
				delay = 10;
	}
	queue_delayed_work(system_dfl_wq, to_delayed_work(w), msecs_to_jiffies(delay));
}

static void start_key_irqs(void)
{
	struct device_node *np;
	struct irq_domain *domain;
	struct irq_fwspec spec = {
		.param_count = 3,
		.param = { 0, 74, IRQ_TYPE_EDGE_RISING },
	};
	unsigned int irq;
	int ctrl;

	if (!key_irqs)
		return;
	np = of_find_compatible_node(NULL, NULL, "arm,gic-v3");
	if (np) {
		spec.fwnode = of_fwnode_handle(np);
		irq = irq_create_fwspec_mapping(&spec);
		of_node_put(np);
		if (irq && !request_irq(irq, volume_event, IRQF_TRIGGER_RISING,
					"cannon-volume", keys_input))
			vol_irq = irq;
	}

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6853-pinctrl");
	if (!np)
		return;
	domain = irq_find_host(np);
	of_node_put(np);
	if (!domain)
		return;
	irq = irq_find_mapping(domain, 118);
	if (!irq || pmic_read16(MT6359_TOP_INT_STATUS0) != 0)
		return;
	ctrl = pmic_read16(MT6359_PSC_TOP_INT_CON0);
	if (ctrl < 0)
		return;
	pmic_write16 = symbol_get(cannon_pmic_write16);
	if (!pmic_write16)
		return;
	if (request_threaded_irq(irq, NULL, power_event,
				 IRQF_TRIGGER_HIGH | IRQF_ONESHOT | IRQF_NO_AUTOEN,
				 "cannon-power-key", keys_input))
		return;
	pwr_irq = irq;
	added_bits = PSC_OWNED & ~ctrl;
	if (added_bits) {
		if (pmic_write16(MT6359_PSC_TOP_INT_CON0, ctrl | PSC_OWNED))
			return;
		ctrl = pmic_read16(MT6359_PSC_TOP_INT_CON0);
		if (ctrl < 0 || (ctrl & POWER_BITS) != POWER_BITS)
			return;
	}
	WRITE_ONCE(pwr_ready, true);
	enable_irq(irq);
}

static void stop_key_irqs(void)
{
	int ctrl;

	if (vol_irq)
		free_irq(vol_irq, keys_input);
	if (pwr_irq) {
		free_irq(pwr_irq, keys_input);
		ctrl = pmic_read16(MT6359_PSC_TOP_INT_CON0);
		if (ctrl >= 0 && added_bits)
			pmic_write16(MT6359_PSC_TOP_INT_CON0, ctrl & ~added_bits);
	}
	if (pmic_write16)
		symbol_put(cannon_pmic_write16);
}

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
	v = pmic_read16(MT6359_TOPSTATUS);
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
	start_key_irqs();
	queue_delayed_work(system_dfl_wq, &key_poll_dw, msecs_to_jiffies(10));
	pr_info("ready (mem1=%04x top=%02x)\n", mem1, v);
	return 0;
}

static void __exit cannon_keys_exit(void)
{
	unregister_pm_notifier(&key_pm_nb);
	stop_key_irqs();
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
