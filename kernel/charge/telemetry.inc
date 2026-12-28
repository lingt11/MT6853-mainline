/* SPDX-License-Identifier: GPL-2.0-only */
static int start_pct = 80, stop_pct = 90;
static bool accepting, usb_extended;
static int health = POWER_SUPPLY_HEALTH_UNKNOWN;
static int detected_type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
static int source_ua = -1, vbus_uv = -1;
static unsigned long next_adc;

static int usb_kind(int bc)
{
	switch (bc) {
	case 2:
	case 3:
		return POWER_SUPPLY_USB_TYPE_SDP;
	case 4:
		return POWER_SUPPLY_USB_TYPE_DCP;
	case 5:
		return POWER_SUPPLY_USB_TYPE_CDP;
	default:
		return POWER_SUPPLY_USB_TYPE_UNKNOWN;
	}
}

/* MT6360 VBUSDIV5, 6250 uV/LSB. Sample only an idle ADC. Background
 * ZCV/OTP scans can preempt us; require matching tags around both bytes.
 * Never use this telemetry to raise an input or charging limit.
 */
static int measure_vbus(void)
{
	int hi = get_reg(0x56), lo = get_reg(0x57), ret = -ENODATA;

	lockdep_assert_held(&state_lock);
	if (hi != 0x80 || lo != 0)
		return -ENODATA;
	if (transfer(0x57, BIT(1)))
		goto restore;
	msleep(75);
	for (int i = 0; i < 12; i++) {
		int tag = get_reg(0x5a);

		if (tag < 0)
			break;
		if ((tag & 15) == 1) {
			int h = get_reg(0x5b), l = get_reg(0x5c);

			if (h >= 0 && l >= 0 && get_reg(0x5b) == h &&
			    get_reg(0x5a) == tag) {
				int uv = ((h << 8) | l) * 6250;

				if (uv >= 2500000 && uv <= 22000000)
					ret = uv;
				break;
			}
		}
		usleep_range(1500, 2200);
	}
restore:
	if (transfer(0x57, lo) || get_reg(0x57) != lo) {
		pr_warn_ratelimited("cannon-chg: ADC release failed\n");
		return -ENODATA;
	}
	return ret;
}

static int threshold_writable(struct power_supply *psy, enum power_supply_property p)
{
	return p == POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD ||
	       p == POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD;
}

static int set_threshold(struct power_supply *psy, enum power_supply_property p,
			 const union power_supply_propval *val)
{
	int v = val->intval;

	if (!threshold_writable(psy, p))
		return -EINVAL;
	guard(mutex)(&state_lock);
	if (!accepting)
		return -EAGAIN;
	if (v < 0 || v > 100)
		return -ERANGE;
	if (p == POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD) {
		if (v >= stop_pct)
			return -EINVAL;
		if (start_pct == v)
			return 0;
		WRITE_ONCE(start_pct, v);
	} else {
		if (v <= start_pct)
			return -EINVAL;
		if (stop_pct == v)
			return 0;
		WRITE_ONCE(stop_pct, v);
	}
	low_since = 0;
	mod_delayed_work(system_freezable_wq, &tick, 0);
	power_supply_changed(psy);
	return 0;
}

static const enum power_supply_property port_props[] = {
	POWER_SUPPLY_PROP_USB_TYPE, POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
};

static int port_get(struct power_supply *psy, const struct power_supply_ext *ext,
		    void *data, enum power_supply_property p,
		    union power_supply_propval *v)
{
	switch (p) {
	case POWER_SUPPLY_PROP_USB_TYPE:
		v->intval = READ_ONCE(detected_type);
		break;
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		v->intval = READ_ONCE(source_ua);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		v->intval = READ_ONCE(vbus_uv);
		break;
	default:
		return -EINVAL;
	}
	return v->intval < 0 ? -ENODATA : 0;
}
static const struct power_supply_ext port_ext = {
	.name = "mt6360-port", .properties = port_props,
	.num_properties = ARRAY_SIZE(port_props), .get_property = port_get,
};
