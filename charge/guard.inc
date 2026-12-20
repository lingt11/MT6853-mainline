#include <linux/power_supply.h>
#include <linux/workqueue.h>
#include <linux/ktime.h>
#include <linux/thermal.h>
#include <linux/overflow.h>

#define GUARD_HOT_STOP 430
#define GUARD_HOT_RESTART 410
#define CHARGE_ICHG_REG 0x38 /* selector 14: 1.5 A */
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
static u64 check_at, low_since, last_tick, active_seconds, last_low_sample;
static struct power_supply *bat, *usb, *charger;
static struct device *parent;
static DEFINE_MUTEX(state_lock);
static void monitor(struct work_struct *work);
static DECLARE_DELAYED_WORK(tick, monitor);
static enum power_supply_property props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD,
	POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD,
};
static int get_property(struct power_supply *psy, enum power_supply_property p,
			union power_supply_propval *v)
{
	switch (p) {
	case POWER_SUPPLY_PROP_STATUS:
		v->intval = READ_ONCE(status);
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		v->intval = READ_ONCE(online);
		if (v->intval < 0)
			return -ENODATA;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_START_THRESHOLD:
		v->intval = 80;
		break;
	case POWER_SUPPLY_PROP_CHARGE_CONTROL_END_THRESHOLD:
		v->intval = 90;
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

/* Original Alpine battery-pct curve, used only while charge is paused. */
static int percent(int mv)
{
	static const int curve[][2] = {
		{ 4350, 100 }, { 4320, 97 }, { 4280, 93 }, { 4240, 89 },
		{ 4200, 85 },  { 4160, 81 }, { 4120, 77 }, { 4080, 72 },
		{ 4040, 68 },  { 4000, 64 }, { 3960, 59 }, { 3920, 54 },
		{ 3880, 48 },  { 3840, 42 }, { 3800, 35 }, { 3760, 28 },
		{ 3720, 21 },  { 3680, 15 }, { 3640, 10 }, { 3600, 7 },
		{ 3560, 4 },   { 3520, 2 },  { 3480, 1 },  { 3440, 0 }
	};
	int i;
	if (mv >= 4350)
		return 100;
	for (i = 1; i < ARRAY_SIZE(curve); i++) {
		int span = curve[i - 1][0] - curve[i][0];
		if (mv >= curve[i][0])
			return curve[i][1] +
			       DIV_ROUND_CLOSEST(
				       (mv - curve[i][0]) *
					       (curve[i - 1][1] - curve[i][1]),
				       span);
	}
	return 0;
}
static bool same_path(const struct chip_state *st)
{
	return get_reg(0) == 0x53 && get_reg(0x11) == st->path &&
	       get_reg(0x12) == st->ctrl && get_reg(0xe0) == st->pwr;
}

static int set_charge_limits(struct chip_state *st)
{
	bool changed = false;

	if ((st->aicr >> 2) < (CHARGE_AICR_REG >> 2)) {
		if (transfer(0x13, CHARGE_AICR_REG) ||
		    get_reg(0x13) != CHARGE_AICR_REG)
			return -EIO;
		st->aicr = CHARGE_AICR_REG;
		changed = true;
	}
	if ((st->ichg >> 2) < (CHARGE_ICHG_REG >> 2)) {
		if (transfer(0x17, CHARGE_ICHG_REG) ||
		    get_reg(0x17) != CHARGE_ICHG_REG)
			return -EIO;
		st->ichg = CHARGE_ICHG_REG;
		changed = true;
	}
	if (changed) {
		if (!same_path(st))
			return -EPERM;
		pr_info("cannon-chg: limits aicr=%02x ichg=%02x\n",
			st->aicr, st->ichg);
	}
	return 0;
}

static int change_enable(struct chip_state *st, bool on)
{
	int target = (st->ctrl & ~1) | on;
	int expected_ichg = st->ichg;
	int ret;
	if ((st->ctrl & 0xa0) || (st->path & 0x0d) || !same_path(st))
		return -EPERM;
	if (on) {
		ret = set_charge_limits(st);
		if (ret)
			return ret;
		expected_ichg = st->ichg;
	}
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
	int uv = 0, temp = 0, in = 0, ua = 0, ret;
	bool on = s1->ctrl & 1;
	bool bad = sensor(usb, POWER_SUPPLY_PROP_ONLINE, &in) ||
		   sensor(bat, POWER_SUPPLY_PROP_TEMP, &temp) ||
		   sensor(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &uv) ||
		   sensor(bat, POWER_SUPPLY_PROP_CURRENT_NOW, &ua);
	if (!(s1->pwr & 0x80) && !bad && !in) {
		last_tick = active_seconds = low_since = 0;
		check_at = 0;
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
	if (bad || !in || !(s1->pwr & 0x80) || temp < 100 ||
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
	if (on) {
		low_since = 0;
		if (!holding && check_at && now < check_at)
			return 0;
		ret = change_enable(s1, false);
		if (ret)
			return ret;
		owned = true;
		check_at = now + 60;
		pr_info("cannon-chg: rest started temp10=%d mv=%d\n", temp,
			uv / 1000);
		return 0;
	}
	if (!owned || now < check_at)
		return 0;
	/* A loaded battery can underestimate SoC; don't resume on that sample. */
	if (ua < -100000 || ua > 100000) {
		low_since = 0;
		return 0;
	}
	rest_pct = percent(uv / 1000);
	if (rest_pct >= 90) {
		if (!holding)
			pr_info("cannon-chg: hold %d%% mv=%d temp10=%d\n",
				rest_pct, uv / 1000, temp);
		holding = true;
	}
	if (holding && rest_pct > 80) {
		low_since = 0;
		return 0;
	}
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
		check_at = now + 300;
		low_since = 0;
	}
	return ret;
}
static void monitor(struct work_struct *work)
{
	struct chip_state st;
	int ret, previous = status, oldonline = online;
	mutex_lock(&state_lock);
	ret = bus_open();
	if (!ret)
		ret = sample(&st);
	if (!ret && st.id != 0x53)
		ret = -ENODEV;
	if (!ret) {
		int result = decide(&st, ktime_get_boottime_seconds());

		ret = sample(&st);
		if (!ret) {
			enabled = st.ctrl & 1;
			online = !!(st.pwr & 128);
			status = !online  ? POWER_SUPPLY_STATUS_DISCHARGING :
				 !enabled ? POWER_SUPPLY_STATUS_NOT_CHARGING :
				 (st.stat >> 6) == 1 ?
					    POWER_SUPPLY_STATUS_CHARGING :
				 (st.stat >> 6) == 2 ?
					    POWER_SUPPLY_STATUS_FULL :
					    POWER_SUPPLY_STATUS_NOT_CHARGING;
			samples++;
		}
		if (!ret)
			ret = result;
	}
	bus_close();
	if (ret && ret != -ERANGE) {
		enabled = online = -1;
		status = POWER_SUPPLY_STATUS_UNKNOWN;
		fault = true;
		low_since = 0;
	}
	if (ret != error)
		pr_warn("cannon-chg: guard result=%d\n", ret);
	error = ret;
	paused_by_guard = owned;
	mutex_unlock(&state_lock);
	if (previous != status || oldonline != online)
		power_supply_changed(charger);
	queue_delayed_work(system_freezable_wq, &tick, 10 * HZ);
}
static void stop_guard(void)
{
	cancel_delayed_work_sync(&tick);
	stop_thermal_guard();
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
	queue_delayed_work(system_freezable_wq, &tick, HZ);
	return 0;
}
