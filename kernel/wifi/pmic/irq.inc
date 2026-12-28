/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6359P EINT118 is a level IRQ. The parent owns PSC acknowledgements;
 * the audio consumer owns ACCDET acknowledgement. All PMIF I/O sleeps.
 */
#include <linux/interrupt.h>
#include <linux/irqdomain.h>
#include <mach/upmu_hw.h>
#include <linux/mfd/mt6359/core.h>

#define POWER_BITS (BIT(0) | BIT(2))
#define CHR_EDGE BIT(MT6359_IRQ_CHRDET_EDGE - MT6359_IRQ_PSC_BASE)
#define PSC_OWNED (POWER_BITS | CHR_EDGE)
enum { KEY_LINE, USB_LINE, AUDIO_LINE, RTC_LINE, NUM_LINES };
static struct irq_domain *pmic_domain;
static struct fwnode_handle *irq_node;
static unsigned int lines[NUM_LINES], parent_irq;
static u16 added_bits;
static bool blocked, usb_bound, audio_bound;
static DEFINE_MUTEX(irq_setup_lock);
static BLOCKING_NOTIFIER_HEAD(audio_irq);
module_param(blocked, bool, 0444);

static int line_wake(struct irq_data *d, unsigned int on)
{
	return irq_set_irq_wake(parent_irq, on);
}

static struct irq_chip pmic_chip = { .name = "mt6359p-cannon", .irq_set_wake = line_wake };
static int map_line(struct irq_domain *d, unsigned int irq, irq_hw_number_t hwirq)
{
	irq_set_chip_and_handler(irq, &pmic_chip, handle_simple_irq);
	irq_set_nested_thread(irq, 1);
	irq_set_noprobe(irq);
	return 0;
}
static const struct irq_domain_ops line_ops = { .map = map_line };

static irqreturn_t usb_event(int irq, void *data)
{
	power_supply_changed(usb);
	return IRQ_HANDLED;
}

static irqreturn_t audio_event(int irq, void *data)
{
	blocking_notifier_call_chain(&audio_irq, BIT(MT6359_AUD_TOP), NULL);
	return IRQ_HANDLED;
}

static bool drain_events(void)
{
	unsigned int top, status;

	for (int i = 0; i < 4; i++) {
		if (regmap_read(pmic_map, MT6359_TOP_INT_STATUS0, &top))
			break;
		if (!top)
			return true;
		if (top & BIT(MT6359_PSC_TOP)) {
			if (regmap_read(pmic_map, MT6359_PSC_TOP_INT_STATUS0, &status))
				break;
			status &= PSC_OWNED;
			if (status && regmap_write(pmic_map, MT6359_PSC_TOP_INT_STATUS0, status))
				break;
			if (status & POWER_BITS)
				handle_nested_irq(lines[KEY_LINE]);
			if (status & CHR_EDGE)
				handle_nested_irq(lines[USB_LINE]);
		}
		if (top & BIT(MT6359_SCK_TOP)) {
			if (regmap_read(pmic_map, MT6359_SCK_TOP_INT_STATUS0, &status))
				break;
			if (status & BIT(0)) {
				handle_nested_irq(lines[RTC_LINE]);
				if (regmap_write(pmic_map, MT6359_SCK_TOP_INT_STATUS0, BIT(0)))
					break;
			}
		}
		if (top & BIT(MT6359_AUD_TOP))
			handle_nested_irq(lines[AUDIO_LINE]);
	}
	if (!regmap_read(pmic_map, MT6359_TOP_INT_STATUS0, &top) && !top)
		return true;
	return false;
}

/* Leave a stuck level masked. Drain only sources owned by this domain,
 * also delivering healthy siblings while the parent is disabled.
 */
static unsigned int stalls, recoveries, backoff;
module_param(stalls, uint, 0444);
module_param(recoveries, uint, 0444);
static void retry_irq(struct work_struct *work);
static DECLARE_DELAYED_WORK(recheck, retry_irq);

static void retry_irq(struct work_struct *work)
{
	if (!drain_events()) {
		backoff = min(backoff + 1, 5U);
		queue_delayed_work(system_freezable_wq, &recheck,
				   msecs_to_jiffies(100U << backoff));
		return;
	}
	backoff = 0;
	recoveries++;
	WRITE_ONCE(blocked, false);
	handle_nested_irq(lines[KEY_LINE]);
	power_supply_changed(usb);
	enable_irq(parent_irq);
}

static irqreturn_t dispatch(int irq, void *data)
{
	if (drain_events())
		return IRQ_HANDLED;
	stalls++;
	disable_irq_nosync(irq);
	WRITE_ONCE(blocked, true);
	blocking_notifier_call_chain(&audio_irq, 0, NULL);
	handle_nested_irq(lines[KEY_LINE]);
	queue_delayed_work(system_freezable_wq, &recheck, msecs_to_jiffies(100));
	pr_warn_ratelimited("cannon-pmic: EINT118 masked for recovery\n");
	return IRQ_HANDLED;
}

static void stop_irq(void)
{
	if (parent_irq) {
		disable_irq(parent_irq);
		cancel_delayed_work_sync(&recheck);
		free_irq(parent_irq, parent);
		parent_irq = 0;
	}
	if (added_bits)
		regmap_update_bits(pmic_map, MT6359_PSC_TOP_INT_CON0, added_bits, 0);
	added_bits = 0;
	if (audio_bound)
		free_irq(lines[AUDIO_LINE], parent);
	if (usb_bound)
		free_irq(lines[USB_LINE], parent);
	audio_bound = usb_bound = false;
	for (int i = 0; i < NUM_LINES; i++) {
		if (lines[i])
			irq_dispose_mapping(lines[i]);
		lines[i] = 0;
	}
	if (pmic_domain)
		irq_domain_remove(pmic_domain);
	if (irq_node)
		irq_domain_free_fwnode(irq_node);
	pmic_domain = NULL;
	irq_node = NULL;
}

static int setup_irq(void)
{
	struct device_node *np;
	struct irq_domain *domain;
	unsigned int irq, ctrl;

	guard(mutex)(&irq_setup_lock);
	if (parent_irq)
		return READ_ONCE(blocked) ? -EIO : 0;
	if (!usb || !parent)
		return -ENODEV;
	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6853-pinctrl");
	if (!np)
		return -ENODEV;
	domain = irq_find_host(np);
	of_node_put(np);
	irq = domain ? irq_find_mapping(domain, 118) : 0;
	if (!irq || regmap_read(pmic_map, MT6359_TOP_INT_STATUS0, &ctrl) || ctrl ||
	    regmap_read(pmic_map, MT6359_PSC_TOP_INT_CON0, &ctrl))
		return -ENXIO;
	irq_node = irq_domain_alloc_named_fwnode("cannon-mt6359p");
	if (!irq_node)
		return -ENOMEM;
	pmic_domain = irq_domain_create_linear(irq_node, NUM_LINES, &line_ops, NULL);
	if (!pmic_domain)
		goto fail;
	for (int i = 0; i < NUM_LINES; i++) {
		lines[i] = irq_create_mapping(pmic_domain, i);
		if (!lines[i])
			goto fail;
		irq_set_parent(lines[i], irq);
	}
	if (request_threaded_irq(lines[USB_LINE], NULL, usb_event, IRQF_ONESHOT,
				 "cannon-chrdet", parent))
		goto fail;
	usb_bound = true;
	if (request_threaded_irq(lines[AUDIO_LINE], NULL, audio_event, IRQF_ONESHOT,
				 "cannon-accdet", parent))
		goto fail;
	audio_bound = true;
	if (request_threaded_irq(irq, NULL, dispatch,
				 IRQF_TRIGGER_HIGH | IRQF_ONESHOT | IRQF_NO_AUTOEN,
				 "cannon-pmic", parent))
		goto fail;
	parent_irq = irq;
	added_bits = PSC_OWNED & ~ctrl;
	if ((added_bits && regmap_update_bits(pmic_map, MT6359_PSC_TOP_INT_CON0,
					      added_bits, added_bits)) ||
	    regmap_read(pmic_map, MT6359_PSC_TOP_INT_CON0, &ctrl) ||
	    (ctrl & PSC_OWNED) != PSC_OWNED)
		goto fail;
	enable_irq(irq);
	return 0;
fail:
	stop_irq();
	return -ENXIO;
}

int cannon_pmic_key_irq(void);
int cannon_pmic_key_irq(void)
{
	if (!READ_ONCE(parent_irq) && setup_irq())
		return -ENXIO;
	return READ_ONCE(blocked) ? -EIO : (int)lines[KEY_LINE];
}
EXPORT_SYMBOL_GPL(cannon_pmic_key_irq);

/* Preserve the existing audio module ABI, independent of keypad probing. */
int cannon_accdet_notify(struct notifier_block *nb, bool add);
int cannon_accdet_notify(struct notifier_block *nb, bool add)
{
	if (!add)
		return blocking_notifier_chain_unregister(&audio_irq, nb);
	if (setup_irq())
		return -ENXIO;
	return blocking_notifier_chain_register(&audio_irq, nb);
}
EXPORT_SYMBOL_GPL(cannon_accdet_notify);

int cannon_pmic_rtc_irq(void);
int cannon_pmic_rtc_irq(void)
{
	return setup_irq() ? -ENXIO : (int)lines[RTC_LINE];
}
EXPORT_SYMBOL_GPL(cannon_pmic_rtc_irq);
