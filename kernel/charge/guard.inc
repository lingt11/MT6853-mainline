#include <linux/power_supply.h>
#include <linux/workqueue.h>
#include <linux/ktime.h>
#include <linux/thermal.h>
#include <linux/overflow.h>
#include <linux/suspend.h>
#include <linux/platform_device.h>
#include <linux/usb/gadget.h>

#define GUARD_HOT_STOP 430
#define GUARD_HOT_RESTART 410
#define CHARGE_AICR_REG 0x98 /* selector 38: 2.0 A input limit */
static bool guard;
module_param(guard, bool, 0400);
static int enabled = -1, rest_pct = -1, error, samples, online = -1, status;
module_param(enabled, int, 0444);
module_param(rest_pct, int, 0444);
module_param(error, int, 0444);
module_param(samples, int, 0444);
static bool owned, holding, fault;
static int paused_by_guard;
module_param(paused_by_guard, int, 0444);
static int input_ua = -1, charge_ua = -1;
static u64 low_since, last_tick, active_seconds, last_low_sample;
static struct power_supply *bat, *usb, *charger;
static struct device *parent;
static DEFINE_MUTEX(state_lock);
static void monitor(struct work_struct *work);
static DECLARE_DELAYED_WORK(tick, monitor);
#include "telemetry.inc"
static enum power_supply_property props[] = {
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD,
};
static int get_property(struct power_supply *psy, enum power_supply_property p,
			union power_supply_propval *v)
{
	switch (p) {
	case POWER_SUPPLY_PROP_HEALTH:
		v->intval = READ_ONCE(health);
		break;
	case POWER_SUPPLY_PROP_STATUS:
		v->intval = READ_ONCE(status);
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		v->intval = READ_ONCE(online);
		if (v->intval < 0)
			return -ENODATA;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		v->intval = READ_ONCE(input_ua);
		return v->intval < 0 ? -ENODATA : 0;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		v->intval = READ_ONCE(charge_ua);
		return v->intval < 0 ? -ENODATA : 0;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD:
		v->intval = READ_ONCE(start_pct);
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD:
		v->intval = READ_ONCE(stop_pct);
		break;
	default:
		return -EINVAL;
	}
	return 0;
}
static const struct power_supply_desc desc = {
	.name = "charger",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = props,
	.num_properties = ARRAY_SIZE(props),
	.get_property = get_property,
	.set_property = set_threshold,
	.property_is_writeable = threshold_writable,
};
static int sensor(struct power_supply *psy, enum power_supply_property p,
		  int *result)
{
	union power_supply_propval v;
	int ret = power_supply_get_property(psy, p, &v);
	if (!ret)
		*result = v.intval;
	return ret;
}
static bool thermal_guard = true;
module_param(thermal_guard, bool, 0400);
MODULE_PARM_DESC(thermal_guard, "Expose the battery hot-charge cooling device (default on; set 0 to disable)");
static unsigned long thermal_inhibit;
static struct thermal_zone_device *battery_zone;
static struct thermal_cooling_device *charge_cdev;
static const struct thermal_trip charge_trip[] = {
	{
		.temperature = GUARD_HOT_STOP * 100,
		.hysteresis = (GUARD_HOT_STOP - GUARD_HOT_RESTART) * 100,
		.type = THERMAL_TRIP_PASSIVE,
	},
};

static int charge_get_temp(struct thermal_zone_device *zone, int *temp)
{
	int tenth, ret;

	ret = sensor(bat, POWER_SUPPLY_PROP_TEMP, &tenth);
	if (ret)
		return ret;
	if (check_mul_overflow(tenth, 100, temp))
		return -ERANGE;
	return 0;
}

static int charge_cooling_max(struct thermal_cooling_device *cdev,
			      unsigned long *state)
{
	*state = 1;
	return 0;
}

static int charge_cooling_get(struct thermal_cooling_device *cdev,
			      unsigned long *state)
{
	*state = READ_ONCE(thermal_inhibit);
	return 0;
}

static int charge_cooling_set(struct thermal_cooling_device *cdev,
			      unsigned long state)
{
	if (state > 1)
		return -EINVAL;
	WRITE_ONCE(thermal_inhibit, state);
	return 0;
}

static const struct thermal_cooling_device_ops charge_cooling_ops = {
	.get_max_state = charge_cooling_max,
	.get_cur_state = charge_cooling_get,
	.set_cur_state = charge_cooling_set,
};

static bool charge_bind(struct thermal_zone_device *tz,
			const struct thermal_trip *trip,
			struct thermal_cooling_device *cdev,
			struct cooling_spec *spec)
{
	if (cdev->ops != &charge_cooling_ops || cdev->devdata != &thermal_inhibit ||
	    trip->temperature != charge_trip[0].temperature)
		return false;
	spec->lower = spec->upper = 1;
	return true;
}

static const struct thermal_zone_device_ops charge_thermal_ops = {
	.get_temp = charge_get_temp,
	.should_bind = charge_bind,
};

static void stop_thermal_guard(void)
{
	if (!IS_ERR_OR_NULL(battery_zone))
		thermal_zone_device_unregister(battery_zone);
	if (!IS_ERR_OR_NULL(charge_cdev))
		thermal_cooling_device_unregister(charge_cdev);
	battery_zone = NULL;
	charge_cdev = NULL;
	WRITE_ONCE(thermal_inhibit, 0);
}

static int start_thermal_guard(void)
{
	int ret;

	charge_cdev = thermal_cooling_device_register("cannon-chg-inhibit",
						      &thermal_inhibit,
						      &charge_cooling_ops);
	if (IS_ERR(charge_cdev))
		return PTR_ERR(charge_cdev);
	battery_zone = thermal_zone_device_register_with_trips(
		"cannon-batt-charge", charge_trip, ARRAY_SIZE(charge_trip),
		NULL, &charge_thermal_ops, NULL, 10000, 10000);
	if (IS_ERR(battery_zone))
		return PTR_ERR(battery_zone);
	ret = thermal_zone_device_enable(battery_zone);
	return ret;
}

static bool same_path(const struct chip_state *st)
{
	int pwr = get_reg(0xe0);

	/* CHG_AICR_EVT follows load when the current limit changes. All
	 * other status bits (including MIVR, TREG and power ready) must match.
	 */
	if (pwr < 0 || ((pwr ^ st->pwr) & ~BIT(5)))
		return false;
	if (pwr != st->pwr)
		pr_info_ratelimited("cannon-chg: AICR status %02x -> %02x\n",
				    st->pwr, pwr);
	return get_reg(0) == 0x53 && get_reg(0x11) == st->path &&
	       get_reg(0x12) == st->ctrl;
}

#include "limits.inc"

static int change_enable(struct chip_state *st, bool on)
{
	int target = (st->ctrl & ~1) | on;
	int expected_ichg = st->ichg;
	int ret;
	if ((st->ctrl & 0xa0) || (st->path & 0x0d) || !same_path(st))
		return -EPERM;
	if (!on && (st->ichg >> 2) > 4) {
		/* Vendor VSYS overshoot workaround; restore the higher limit on re-enable. */
		int reduced = (st->ichg & 3) | 0x10;
		if (get_reg(0x17) != st->ichg || !same_path(st) ||
		    transfer(0x17, reduced) ||
		    get_reg(0x17) != reduced)
			return -EIO;
		msleep(((st->ichg >> 2) - 4) * 4);
		expected_ichg = reduced;
	}
	/* state_lock cannot prevent autonomous charger changes. */
	if (get_reg(0x17) != expected_ichg || !same_path(st))
		return -EPERM;
	ret = transfer(0x12, target);
	if (ret || get_reg(0x12) != target || get_reg(0x11) != st->path)
		return -EIO;
	pr_info("cannon-chg: CHG_EN=%d verified power path unchanged\n", on);
	return 0;
}
static bool low_samples_qualified(u64 now)
{
	if (!low_since || now - last_low_sample > 20)
		low_since = now;
	last_low_sample = now;
	return now - low_since >= 60;
}

static int decide(struct chip_state *s1, u64 now)
{
	int uv = 0, temp = 0, in = 0, pct = -1, ua, ret, budget = USB_BASE_MA;
	bool on = s1->ctrl & 1;
	bool bad = sensor(usb, POWER_SUPPLY_PROP_ONLINE, &in) ||
		   sensor(bat, POWER_SUPPLY_PROP_TEMP, &temp) ||
		   sensor(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &uv) ||
		   sensor(bat, POWER_SUPPLY_PROP_CURRENT_NOW, &ua);
	bool valid = !sensor(bat, POWER_SUPPLY_PROP_CAPACITY, &pct) &&
		     pct >= 0 && pct <= 100;

	/* Preserve the old diagnostic ABI, now reporting the gauge reading. */
	rest_pct = valid ? pct : -1;
	check_supply(s1, !!(s1->pwr & 0x80));
	detected_type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
	source_ua = -1;
	if (!bad && in && (s1->pwr & 0x80) && !READ_ONCE(suspending)) {
		budget = source_budget();
		detected_type = usb_kind(bc12);
		/* Report the policy ceiling before taper, not measured draw. */
		source_ua = budget * 1000;
	}
	health = bad || !valid ? POWER_SUPPLY_HEALTH_UNKNOWN :
		 temp >= GUARD_HOT_STOP || READ_ONCE(thermal_inhibit) ?
		 POWER_SUPPLY_HEALTH_OVERHEAT :
		 temp < 100 ? POWER_SUPPLY_HEALTH_COLD :
		 uv > 4350000 ? POWER_SUPPLY_HEALTH_OVERVOLTAGE :
		 POWER_SUPPLY_HEALTH_GOOD;
	if (bad || !valid || !on || fault || READ_ONCE(thermal_inhibit))
		rated_1a = rated_1500ma = false;
	if (bad || !valid || !on || pct >= stop_pct || temp < 150 || temp >= 400 ||
	    !pm_registered || fault || READ_ONCE(thermal_inhibit))
		budget = USB_BASE_MA;
	budget = taper_budget(uv, budget, now);
	if (budget != last_budget || budget == USB_BASE_MA)
		stable_count = 0;
	else if (stable_count < 4)
		stable_count++;
	last_budget = budget;
	/* A step down must not bounce through 500 mA and back. */
	if (budget < source_ma || stable_count >= 4)
		source_ma = budget;
	if ((s1->aicr >> 2) > (CHARGE_AICR_REG >> 2))
		fault = true;
	if ((source_ma == USB_BASE_MA || fault) && (s1->aicr >> 2) > 8) {
		ret = update_selector(s1, 0x13, &s1->aicr, 8);
		if (ret)
			return ret;
	}
	if (!(s1->pwr & 0x80) && !bad && !in) {
		last_tick = active_seconds = low_since = 0;
		stable_count = 0;
		fault = false;
		return 0;
	}
	if (on && last_tick)
		active_seconds += now - last_tick;
	last_tick = now;
	if (active_seconds >= 12 * 3600)
		fault = true;
	if ((s1->stat >> 6) == 3 || !(s1->timer & 2) || !(s1->ctrl & 0x10) ||
	    (s1->cv >> 1) > 45 ||
	    (s1->aicr >> 2) > (CHARGE_AICR_REG >> 2) ||
	    (s1->ichg >> 2) > 19)
		fault = true;
	if (bad || !valid || !in || !(s1->pwr & 0x80) || temp < 100 ||
	    temp >= GUARD_HOT_STOP || READ_ONCE(thermal_inhibit) ||
	    uv < 3300000 || uv > 4350000 || fault || (s1->pwr & 0x10)) {
		holding = true;
		low_since = 0;
		if (on) {
			ret = change_enable(s1, false);
			if (ret)
				return ret;
			owned = true;
		}
		return -ERANGE;
	}
	if (pct >= stop_pct || (holding && pct > start_pct)) {
		holding = true;
		low_since = 0;
		if (!on)
			return 0;
		ret = change_enable(s1, false);
		if (!ret)
			owned = true;
		return ret;
	}
	if (on) {
		low_since = 0;
		holding = false;
		owned = false;
		if (source_ma > USB_BASE_MA &&
		    (source_budget() < source_ma || uv >= 4200000 ||
		     (s1->ctrl & 0x1e) != 0x1a))
			source_ma = USB_BASE_MA;
		/* Limit upward steps on all sources, including 3 A Type-C. */
		if (source_ma > USB_BASE_MA)
			return apply_budget(s1, min(source_ma, 200 + (s1->aicr >> 2) * 50));
		return apply_budget(s1, source_ma);
	}
	if (!owned)
		return 0;
	if (temp < 120 || temp >= GUARD_HOT_RESTART || uv >= 4200000 || (s1->ichg >> 2) > 4 ||
	    (s1->ctrl & 0x1e) != 0x1a || (s1->stat >> 6) == 1) {
		low_since = 0;
		return 0;
	}
	if (holding && !low_samples_qualified(ktime_get_seconds()))
		return 0;
	if (READ_ONCE(thermal_inhibit))
		return 0;
	ret = change_enable(s1, true);
	if (!ret) {
		holding = false;
		owned = false;
		low_since = 0;
	}
	return ret;
}
static void monitor(struct work_struct *work)
{
	struct chip_state st;
	int ret, previous = status, oldonline = online;
	int prev_in = input_ua, prev_chg = charge_ua;
	int prev_health = health, prev_type = detected_type, prev_max = source_ua;
	mutex_lock(&state_lock);
	if (otg_busy) {
		mutex_unlock(&state_lock);
		return;
	}
	ret = bus_open();
	if (!ret)
		ret = sample(&st);
	if (!ret && st.id != 0x53)
		ret = -ENODEV;
	if (!ret) {
		int result = decide(&st, ktime_get_boottime_seconds());

		if (result && result != -ERANGE && !sample(&st) && st.id == 0x53) {
			if (apply_budget(&st, USB_BASE_MA))
				pr_err_ratelimited("cannon-chg: failed to restore safe current limits\n");
			if ((st.ctrl & 1) && !change_enable(&st, false))
				owned = true;
		}

		ret = sample(&st);
		if (!ret) {
			input_ua = 100000 + (st.aicr >> 2) * 50000;
			charge_ua = 100000 + (st.ichg >> 2) * 100000;
			enabled = st.ctrl & 1;
			online = !!(st.pwr & 128);
			status = !online  ? POWER_SUPPLY_STATUS_DISCHARGING :
				 !enabled ? POWER_SUPPLY_STATUS_NOT_CHARGING :
				 (st.stat >> 6) == 1 ?
					    POWER_SUPPLY_STATUS_CHARGING :
				 (st.stat >> 6) == 2 ?
					    POWER_SUPPLY_STATUS_FULL :
					    POWER_SUPPLY_STATUS_NOT_CHARGING;
			if (!online || READ_ONCE(suspending)) {
				vbus_uv = -1;
				next_adc = 0;
			} else if (!next_adc || time_after_eq(jiffies, next_adc)) {
				vbus_uv = measure_vbus();
				next_adc = jiffies + 30 * HZ;
			}
			samples++;
		}
		if (!ret)
			ret = result;
	}
	bus_close();
	if (ret && ret != -ERANGE) {
		rated_1a = rated_1500ma = false;
		source_ma = USB_BASE_MA;
		recover_since = 0;
		stable_count = 0;
		enabled = online = input_ua = charge_ua = -1;
		detected_type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
		source_ua = vbus_uv = -1;
		status = POWER_SUPPLY_STATUS_UNKNOWN;
		fault = true;
		low_since = 0;
	}
	if (fault)
		health = POWER_SUPPLY_HEALTH_UNSPEC_FAILURE;
	if (ret != error)
		pr_warn("cannon-chg: guard result=%d\n", ret);
	error = ret;
	paused_by_guard = owned;
	mutex_unlock(&state_lock);
	if (prev_type != detected_type || prev_max != source_ua)
		power_supply_changed(usb);
	if (prev_health != health || previous != status || oldonline != online ||
	    prev_in != input_ua || prev_chg != charge_ua)
		power_supply_changed(charger);
	queue_delayed_work(system_freezable_wq, &tick,
			   (source_ma > USB_BASE_MA || ((rated_1a || rated_1500ma) && taper_ma > USB_BASE_MA)) ?
				   msecs_to_jiffies(100) : 2 * HZ);
}
static bool watching;
static int supply_event(struct notifier_block *nb, unsigned long event, void *psy)
{
	if (event != PSY_EVENT_PROP_CHANGED || psy != usb)
		return NOTIFY_DONE;
	mod_delayed_work(system_freezable_wq, &tick, 0);
	return NOTIFY_OK;
}
static struct notifier_block supply_nb = { .notifier_call = supply_event };

static void stop_guard(void)
{
	mutex_lock(&state_lock);
	accepting = false;
	mutex_unlock(&state_lock);
	if (pm_registered)
		unregister_pm_notifier(&charge_nb);
	if (watching)
		power_supply_unreg_notifier(&supply_nb);
	cancel_delayed_work_sync(&tick);
	if (pm_registered && reset_budget())
		pr_err("cannon-chg: failed to restore USB budget on exit\n");
	stop_thermal_guard();
	if (usb_extended)
		power_supply_unregister_extension(usb, &port_ext);
	if (!IS_ERR_OR_NULL(charger))
		power_supply_unregister(charger);
	if (!IS_ERR_OR_NULL(parent))
		root_device_unregister(parent);
	if (!IS_ERR_OR_NULL(bat))
		power_supply_put(bat);
	if (!IS_ERR_OR_NULL(usb))
		power_supply_put(usb);
}
static int start_guard(void)
{
	int ret;

	bat = power_supply_get_by_name("battery");
	usb = power_supply_get_by_name("usb");
	if (!bat || !usb)
		return -ENODEV;
	parent = root_device_register("cannon_charge");
	if (IS_ERR(parent))
		return PTR_ERR(parent);
	charger = power_supply_register(parent, &desc, NULL);
	if (IS_ERR(charger))
		return PTR_ERR(charger);
	if (thermal_guard) {
		ret = start_thermal_guard();
		if (ret) {
			pr_warn("cannon-chg: thermal interface unavailable (%d); existing guard retained\n",
				ret);
			stop_thermal_guard();
		}
	}
	ret = power_supply_register_extension(usb, &port_ext, &charger->dev, NULL);
	usb_extended = !ret;
	if (ret)
		pr_warn("cannon-chg: USB properties unavailable: %d\n", ret);
	watching = !power_supply_reg_notifier(&supply_nb);
	pm_registered = !register_pm_notifier(&charge_nb);
	mutex_lock(&state_lock);
	accepting = true;
	mutex_unlock(&state_lock);
	queue_delayed_work(system_freezable_wq, &tick, 2 * HZ);
	return 0;
}
