/* MT6360 PMU selectors are in bits 7:2. Keep the other bits intact. */
#define USB_BASE_MA 500
#define DEDICATED_MAX_MA 1200
static int cc_status = -1, port_status = -1, bc12 = -1;
static int source_ma = USB_BASE_MA;
static bool suspending, pm_registered;
static unsigned int stable_count;
static int last_budget;
module_param(cc_status, int, 0444);
module_param(port_status, int, 0444);
module_param(bc12, int, 0444);
module_param(source_ma, int, 0444);

/* The board's USB PHY also reports SDPNSTD while a PC is configured.
 * Never treat this result alone as permission to draw extra current on a data port.
 * This opt-in is for an independently rated source on this attachment only.
 */
/* Device policy is independent of one-shot grants and charge state. */
static bool dedicated_1500ma;
module_param(dedicated_1500ma, bool, 0400);
MODULE_PARM_DESC(dedicated_1500ma, "Only for devices restricted to verified 1.2 A supplies (legacy parameter name)");
static bool rated_1a, rated_1500ma, mivr_latched;
module_param(rated_1500ma, bool, 0400);
MODULE_PARM_DESC(rated_1500ma, "Verified 1.5 A SDPNSTD attachment only, no CC advertisement");
static int mivr_mv = -1, gadget_state = -1;
module_param(rated_1a, bool, 0400);
MODULE_PARM_DESC(rated_1a, "Permit up to 1 A for this verified SDPNSTD attachment only");
module_param(mivr_latched, bool, 0444);
module_param(mivr_mv, int, 0444);
module_param(gadget_state, int, 0444);

static int data_state(void)
{
	struct device *mtu, *child;
	int state = -ENODEV;

	mtu = bus_find_device_by_name(&platform_bus_type, NULL, "11201000.usb");
	if (!mtu)
		return state;
	child = device_find_child_by_name(mtu, "gadget.0");
	if (child) {
		if (child->bus && !strcmp(child->bus->name, "gadget"))
			state = READ_ONCE(dev_to_usb_gadget(child)->state);
		put_device(child);
	}
	put_device(mtu);
	return state;
}

static void check_supply(const struct chip_state *st, bool present)
{
	int reg = get_reg(0x16);

	mivr_mv = reg < 0 ? -1 : 3900 + (reg >> 1) * 100;
	if (!present || (st->pwr & BIT(6)) || mivr_mv < 4400) {
		rated_1a = rated_1500ma = false;
		if (!present)
			mivr_latched = false;
		else
			mivr_latched = true;
	}
	if (dedicated_1500ma || rated_1a || rated_1500ma) {
		gadget_state = data_state();
		if (gadget_state != USB_STATE_CONFIGURED)
			rated_1a = rated_1500ma = false;
	}
}

static int source_budget(void)
{
	int cc = tcpc_read(0x1d), power = tcpc_read(0x1e);
	int det = get_reg(0x22), type = get_reg(0x27);
	int pin;

	cc_status = cc;
	port_status = power;
	bc12 = det >= 0 && (det & BIT(7)) && type >= 0 ? (type >> 4) & 7 : -1;
	if (bc12 != 3 || cc < 0 || power < 0 || (power & 0xd0) ||
	    (cc && cc != 0x11 && cc != 0x14))
		rated_1a = rated_1500ma = false;
	if (cc != 0 || power != 8 || rated_1a || mivr_mv < 4500 ||
	    gadget_state != USB_STATE_CONFIGURED || mivr_latched)
		rated_1500ma = false;
	if (mivr_latched)
		return USB_BASE_MA;
	if (dedicated_1500ma && !rated_1a && (bc12 == 2 || bc12 == 3) &&
	    cc == 0 && power == 8 && gadget_state == USB_STATE_CONFIGURED &&
	    mivr_mv >= 4500 && tcpc_read(0x1d) == 0)
		return DEDICATED_MAX_MA;
	if (rated_1500ma)
		return 1500;
	if (rated_1a && bc12 == 3 && gadget_state == USB_STATE_CONFIGURED)
		return 1000;
	/* Unambiguous sink, VBUS present, not toggling or debugging. */
	if (cc < 0 || power < 0 || (power & 0xd4) != 4 ||
	    (cc & 0xf0) != 0x10 || cc != tcpc_read(0x1d))
		return USB_BASE_MA;
	if ((cc & 3) && (cc & 12))
		return USB_BASE_MA;
	pin = (cc & 3) ?: ((cc >> 2) & 3);
	if (pin == 3)
		return 2000;
	if (pin == 2)
		return 1500;
	/* Only use an active hardware BC1.2 result, never a stale USB_STATUS. */
	if (pin == 1 && (bc12 == 4 || bc12 == 5))
		return 1500;
	return USB_BASE_MA;
}

/* Limit battery voltage excursions under load. Drop immediately, but
 * qualify recovery on the lower side of the band before stepping up.
 * This ceiling never grants more current than the source advertised.
 */
static int taper_ma = 2000;
static u64 recover_since, last_recovery_sample;
module_param(taper_ma, int, 0444);

static int taper_budget(int uv, int budget, u64 now)
{
	int ceiling = uv >= 4200000 ? 500 : uv >= 4100000 ? 1000 : 2000;
	int recover_uv = taper_ma == 500 ? 4100000 : 4000000;

	if (ceiling < taper_ma) {
		taper_ma = ceiling;
		recover_since = 0;
	} else if (budget <= taper_ma || uv > recover_uv || uv < 3300000) {
		recover_since = 0;
	} else {
		if (!recover_since || now - last_recovery_sample > 5)
			recover_since = now;
		last_recovery_sample = now;
		if (now - recover_since >= 30) {
			taper_ma = taper_ma == 500 ? 1000 : 2000;
			recover_since = 0;
		}
	}
	return min(budget, taper_ma);
}

static int update_selector(struct chip_state *st, int reg, int *value, int sel)
{
	int next = (*value & 3) | (sel << 2);

	if (next == *value)
		return 0;
	if (!same_path(st) || get_reg(reg) != *value ||
	    transfer(reg, next) || get_reg(reg) != next)
		return -EIO;
	*value = next;
	return 0;
}

static int apply_budget(struct chip_state *st, int ma)
{
	int ret, input = (ma - 100) / 50;
	int charge = (min(ma, 1500) - 100) / 100;
	int pwr;

	/* Never override a lower boot/firmware limit on an unknown port. */
	if (ma == USB_BASE_MA) {
		input = min(input, st->aicr >> 2);
		charge = min(charge, st->ichg >> 2);
	}
	if ((st->aicr >> 2) == input && (st->ichg >> 2) == charge)
		return 0;
	if ((st->ctrl & 0xa0) || (st->path & 0x0d))
		return -EPERM;
	if (ma > USB_BASE_MA && (st->ctrl & 0x1e) != 0x1a)
		return -EPERM;
	ret = update_selector(st, 0x13, &st->aicr, input);
	if (!ret)
		ret = update_selector(st, 0x17, &st->ichg, charge);
	if (ret || !same_path(st)) {
		pwr = get_reg(0xe0);
		pr_warn_ratelimited("cannon-chg: budget check failed at %d mA, pwr=%02x->%02x aicr=%02x ichg=%02x\n",
				    ma, st->pwr, pwr, get_reg(0x13), get_reg(0x17));
		if ((st->pwr & BIT(6)) || (pwr >= 0 && (pwr & BIT(6)))) {
			mivr_latched = true;
			rated_1a = rated_1500ma = false;
			source_ma = USB_BASE_MA;
			pr_warn_ratelimited("cannon-chg: MIVR at %d mA, limiting input to %d mA\n",
					    ma, USB_BASE_MA);
			return -ERANGE;
		}
		/* The monitor resamples before reverting both selectors. */
		return -EIO;
	}
	pr_info("cannon-chg: budget=%d mA aicr=%02x ichg=%02x\n",
		ma, st->aicr, st->ichg);
	return 0;
}

/* Polling is frozen in suspend. Leave no elevated limit across that gap. */
static int reset_budget(void)
{
	struct chip_state st;
	int ret;

	mutex_lock(&state_lock);
	if (otg_busy) {
		mutex_unlock(&state_lock);
		return -EBUSY;
	}
	suspending = true;
	recover_since = 0;
	rated_1a = rated_1500ma = false;
	stable_count = 0;
	source_ma = USB_BASE_MA;
	ret = bus_open();
	if (!ret)
		ret = sample(&st);
	if (!ret && st.id == 0x53)
		ret = apply_budget(&st, USB_BASE_MA);
	else if (!ret)
		ret = -ENODEV;
	bus_close();
	mutex_unlock(&state_lock);
	return ret;
}

static int charge_pm(struct notifier_block *nb, unsigned long event, void *unused)
{
	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
		if (reset_budget()) {
			WRITE_ONCE(suspending, false);
			return NOTIFY_BAD;
		}
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
		WRITE_ONCE(suspending, false);
		break;
	}
	return NOTIFY_OK;
}
static struct notifier_block charge_nb = { .notifier_call = charge_pm };
