// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/power_supply.h>
static struct power_supply *bat, *charger;
static const enum power_supply_property fields[] = {
	POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_PRESENT, POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, POWER_SUPPLY_PROP_CHARGE_FULL,
	POWER_SUPPLY_PROP_CHARGE_NOW, POWER_SUPPLY_PROP_CHARGE_COUNTER,
	POWER_SUPPLY_PROP_CURRENT_AVG, POWER_SUPPLY_PROP_CAPACITY_LEVEL,
	POWER_SUPPLY_PROP_ENERGY_NOW, POWER_SUPPLY_PROP_ENERGY_FULL,
	POWER_SUPPLY_PROP_ENERGY_FULL_DESIGN, POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG,
	POWER_SUPPLY_PROP_TIME_TO_EMPTY_NOW, POWER_SUPPLY_PROP_TIME_TO_FULL_AVG,
	POWER_SUPPLY_PROP_TIME_TO_FULL_NOW,
};
#include "cannon_profiles.h"

extern int cannon_pmic_read_current_car(int *ua, s32 *car);
#define DESIGN_UAH 5000000
/* Use a measured full charge only when supplied at module load. */
static int full_uah = DESIGN_UAH;
module_param(full_uah, int, 0444);
MODULE_PARM_DESC(full_uah, "Calibrated full charge in uAh (default 5000000)");
static int soc = -1, last_status = -1;
static int remaining = -1, avg_ua, raw_car;
static bool anchored, avg_valid;
static s64 residue, prev_ms;
static struct delayed_work poll_work;

/* Use the stock discharge curve only to initialize the integrator.
 * Interpolate discharged capacity and resistance at a common voltage.
 */
static int lookup(int t, int mv10, int col)
{
	const u16 (*p)[3] = profiles[t];
	int j;

	if (mv10 >= p[0][1])
		return p[0][col];
	for (j = 1; j < 100; j++) {
		int span = p[j-1][1] - p[j][1];

		if (span > 0 && mv10 >= p[j][1])
			return p[j][col] + (p[j-1][col] - p[j][col]) *
				(mv10 - p[j][1]) / span;
	}
	return p[99][col];
}

static int seed(int uv, int ua, int temp)
{
	static const int temps[] = { 500, 250, 100, 0, -100 };
	int t = 0, mv10 = uv / 100, j, q = 0, w, span;

	temp = clamp(temp, -100, 500);
	while (temp < temps[t+1])
		t++;
	w = temps[t] - temp;
	span = temps[t] - temps[t+1];
	for (j = 0; j < 3; j++) {
		int r = (lookup(t, mv10, 2) * (span - w) +
			 lookup(t+1, mv10, 2) * w) / span;

		mv10 = uv / 100 - clamp_t(s64, div_s64((s64)ua * r, 1000000),
					 -2000, 2000);
	}
	q = (lookup(t, mv10, 0) * (span - w) + lookup(t+1, mv10, 0) * w) / span;
	return full_uah - div_s64((s64)q * full_uah, 50410);
}

/* Tuple from the previous clean shutdown: remaining, CAR, full, age. */
static int resume_data[4];
static unsigned int resume_count;
module_param_array(resume_data, int, &resume_count, 0);
static bool restored, counter_reset;
module_param(counter_reset, bool, 0444);
module_param(restored, bool, 0444);
static DEFINE_MUTEX(sample_lock);

static s64 car_delta(s32 raw, s32 previous)
{
	s64 delta;

	delta = (s32)((u32)raw - (u32)previous);
	if (raw < 0 && previous >= 0 && delta < 0)
		delta++;
	if (raw >= 0 && previous < 0 && delta > 0)
		delta--;
	return delta;
}

static int restore_charge(int ocv, s32 raw, s64 boot_ms)
{
	int saved = resume_data[0], age = resume_data[3];
	s64 nah, candidate, from_zero, limit;
	bool reset = false;

	if (resume_count != 4 || resume_data[2] != full_uah ||
	    saved < 0 || saved > full_uah || age < 0 || age > 180)
		return ocv;

	nah = car_delta(raw, resume_data[1]) * 85;
	/* Allow for a 15 s sampling interval and RTC rounding. */
	/* On Cannon, CAR can clear at reset. During early boot choose the
	 * smaller plausible movement. Allow up to 10 s before Linux starts,
	 * bounded by the RTC age. Never apply a reset correction later.
	 */
	from_zero = car_delta(raw, 0) * 85;
	if (boot_ms >= 0 && boot_ms <= 60000) {
		limit = min_t(s64, boot_ms + 10000, (age + 1LL) * 1000);
		if (abs(from_zero) < abs(nah) &&
		    abs(from_zero) <= div_s64(limit * 5000000, 3600)) {
			nah = from_zero;
			reset = true;
		}
	}
	if (abs(nah) > div_s64((age + 17LL) * 10000000000LL, 3600))
		return ocv;
	candidate = clamp_t(s64, saved + div_s64(nah, 1000), 0, full_uah);
	if (abs(candidate - ocv) > full_uah / 10)
		return ocv;
	counter_reset = reset;
	restored = true;
	return candidate;
}

static int snapshot_get(char *buf, const struct kernel_param *kp)
{
	int ret = -ENODATA;

	mutex_lock(&sample_lock);
	if (anchored && ktime_to_ms(ktime_get_boottime()) - prev_ms <= 16000)
		ret = sysfs_emit(buf, "%d,%d,%d\n", remaining, raw_car, full_uah);
	mutex_unlock(&sample_lock);
	return ret;
}

static const struct kernel_param_ops snapshot_ops = { .get = snapshot_get };
module_param_cb(snapshot, &snapshot_ops, NULL, 0400);

/* Snapshot current and both CAR words under the parent driver lock. */
static int integrate(void)
{
	union power_supply_propval v, temp;
	int ua, ret;
	s32 raw;
	s64 now, elapsed, delta, nah, uah;

	ret = cannon_pmic_read_current_car(&ua, &raw);
	if (ret)
		return ret;
	now = ktime_to_ms(ktime_get_boottime());
	if (!anchored) {
		if (power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &v) ||
		    power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_TEMP, &temp))
			return -ENODATA;
		remaining = restore_charge(seed(v.intval, ua, temp.intval), raw, now);
		anchored = true;
	} else {
		elapsed = now - prev_ms;
		/* One's complement, 85 nAh/count, 5 mOhm, CAR_TUNE=100. */
		delta = car_delta(raw, raw_car);
		nah = delta * 85;
		/* Reject resets/discontinuities beyond 10 A. */
		if (elapsed > 0 && abs(nah) <= div_s64(elapsed * 10000000, 3600) + 1000) {
			WRITE_ONCE(avg_ua, div64_s64(nah * 3600, elapsed));
			WRITE_ONCE(avg_valid, true);
			nah += residue;
			uah = div_s64(nah, 1000);
			residue = nah - uah * 1000;
			WRITE_ONCE(remaining, clamp_t(s64, remaining + uah, 0, full_uah));
		} else {
			WRITE_ONCE(avg_valid, false);
			residue = 0;
			pr_warn_ratelimited("cannon_gauge: discarded CAR discontinuity\n");
		}
	}
	raw_car = raw;
	prev_ms = now;
	return 0;
}

static void refresh(struct work_struct *work)
{
	union power_supply_propval v;
	int state = POWER_SUPPLY_STATUS_UNKNOWN, next;

	if (!power_supply_get_property(charger, POWER_SUPPLY_PROP_STATUS, &v))
		state = v.intval;
	mutex_lock(&sample_lock);
	if (!integrate() && state == POWER_SUPPLY_STATUS_FULL) {
		WRITE_ONCE(remaining, full_uah);
		residue = 0;
	}
	mutex_unlock(&sample_lock);
	next = DIV_ROUND_CLOSEST(remaining * 100, full_uah);
	if (next != READ_ONCE(soc) || state != last_status) {
		WRITE_ONCE(soc, next);
		last_status = state;
		power_supply_changed(bat);
	}
	schedule_delayed_work(&poll_work, 15 * HZ);
}

/* Integrate the battery0 25 C reference curve. Use the same fractional
 * discharge as the coulomb counter, including a partial first segment.
 * Coordinates are 0.1 mAh and 0.1 mV. The result is in uWh.
 */
static int energy_uwh(int left, int capacity)
{
	const u16 (*curve)[3] = profiles[1];
	int end = curve[99][0];
	int q = div_s64((s64)(capacity - left) * end, capacity);
	s64 area = 0;
	int i;

	for (i = 1; i < 100; i++) {
		int a = curve[i-1][0], b = curve[i][0];
		int v = curve[i-1][1], w = curve[i][1];

		if (b <= a || q >= b)
			continue;
		if (q > a) {
			v += (w - v) * (q - a) / (b - a);
			a = q;
		}
		area += (s64)(v + w) * (b - a);
	}
	return div64_s64(area * capacity, (s64)end * 20000);
}

static int estimate_seconds(enum power_supply_property prop,
			    union power_supply_propval *val)
{
	union power_supply_propval v;
	bool avg = prop == POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG ||
		   prop == POWER_SUPPLY_PROP_TIME_TO_FULL_AVG;
	bool filling = prop == POWER_SUPPLY_PROP_TIME_TO_FULL_NOW ||
		       prop == POWER_SUPPLY_PROP_TIME_TO_FULL_AVG;
	int ua, left;

	if (power_supply_get_property(charger, POWER_SUPPLY_PROP_STATUS, &v) ||
	    v.intval != (filling ? POWER_SUPPLY_STATUS_CHARGING :
				   POWER_SUPPLY_STATUS_DISCHARGING))
		return -ENODATA;
	if (!avg && power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_CURRENT_NOW, &v))
		return -ENODATA;
	guard(mutex)(&sample_lock);
	if (!anchored || ktime_to_ms(ktime_get_boottime()) - prev_ms > 30000 ||
	    (avg && !avg_valid))
		return -ENODATA;
	ua = avg ? avg_ua : v.intval;
	/* Ignore near-zero net current and opposite-direction samples. */
	if (filling ? ua < 50000 : ua > -50000)
		return -ENODATA;
	left = filling ? full_uah - remaining : remaining;
	val->intval = div64_s64((s64)left * 3600, filling ? ua : -(s64)ua);
	return 0;
}

static int read_field(struct power_supply *psy, const struct power_supply_ext *ext,
		      void *data, enum power_supply_property p,
		      union power_supply_propval *val)
{
	int pct = READ_ONCE(soc);

	switch (p) {
	case POWER_SUPPLY_PROP_STATUS:
		return power_supply_get_property(charger, p, val);
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		break;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		val->intval = POWER_SUPPLY_TECHNOLOGY_LIPO;
		break;
	case POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN:
		val->intval = DESIGN_UAH;
		break;
	case POWER_SUPPLY_PROP_CHARGE_FULL:
		val->intval = full_uah;
		break;
	case POWER_SUPPLY_PROP_CAPACITY_LEVEL:
		if (pct < 0)
			return -ENODATA;
		val->intval = pct == 100 ? POWER_SUPPLY_CAPACITY_LEVEL_FULL :
			      pct >= 80 ? POWER_SUPPLY_CAPACITY_LEVEL_HIGH :
			      pct <= 5 ? POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL :
			      pct <= 15 ? POWER_SUPPLY_CAPACITY_LEVEL_LOW :
					  POWER_SUPPLY_CAPACITY_LEVEL_NORMAL;
		break;
	case POWER_SUPPLY_PROP_ENERGY_FULL_DESIGN:
		val->intval = energy_uwh(DESIGN_UAH, DESIGN_UAH);
		break;
	case POWER_SUPPLY_PROP_ENERGY_FULL:
		val->intval = energy_uwh(full_uah, full_uah);
		break;
	case POWER_SUPPLY_PROP_ENERGY_NOW:
		if (pct < 0)
			return -ENODATA;
		val->intval = energy_uwh(READ_ONCE(remaining), full_uah);
		break;
	case POWER_SUPPLY_PROP_TIME_TO_EMPTY_AVG:
	case POWER_SUPPLY_PROP_TIME_TO_EMPTY_NOW:
	case POWER_SUPPLY_PROP_TIME_TO_FULL_AVG:
	case POWER_SUPPLY_PROP_TIME_TO_FULL_NOW:
		return estimate_seconds(p, val);
	case POWER_SUPPLY_PROP_CURRENT_AVG:
		if (!READ_ONCE(avg_valid))
			return -ENODATA;
		val->intval = READ_ONCE(avg_ua);
		break;
	case POWER_SUPPLY_PROP_CHARGE_COUNTER:
	case POWER_SUPPLY_PROP_CAPACITY:
	case POWER_SUPPLY_PROP_CHARGE_NOW:
		if (pct < 0)
			return -ENODATA;
		val->intval = p == POWER_SUPPLY_PROP_CAPACITY ? pct : READ_ONCE(remaining);
		break;
	default:
		return -EINVAL;
	}
	return 0;
}
static const struct power_supply_ext ext = {
	.name = "cannon_gauge", .properties = fields,
	.num_properties = ARRAY_SIZE(fields), .get_property = read_field,
};
static bool watching;
static int supply_event(struct notifier_block *nb, unsigned long event, void *psy)
{
	if (event != PSY_EVENT_PROP_CHANGED || psy != charger)
		return NOTIFY_DONE;
	mod_delayed_work(system_dfl_wq, &poll_work, 0);
	return NOTIFY_OK;
}
static struct notifier_block supply_nb = { .notifier_call = supply_event };

static void release_supplies(void)
{
	if (bat)
		power_supply_put(bat);
	if (charger)
		power_supply_put(charger);
}
static int __init gauge_start(void)
{
	int ret = -ENODEV;

	if (full_uah < DESIGN_UAH / 5 || full_uah > DESIGN_UAH)
		return -EINVAL;

	bat = power_supply_get_by_name("battery");
	charger = power_supply_get_by_name("charger");
	if (bat && charger) {
		mutex_lock(&sample_lock);
		ret = integrate();
		mutex_unlock(&sample_lock);
		if (ret) {
			release_supplies();
			return ret;
		}
		soc = DIV_ROUND_CLOSEST(remaining * 100, full_uah);
		INIT_DELAYED_WORK(&poll_work, refresh);
		ret = power_supply_register_extension(bat, &ext, &charger->dev, NULL);
	}
	if (ret)
		release_supplies();
	else {
		watching = !power_supply_reg_notifier(&supply_nb);
		schedule_delayed_work(&poll_work, 15 * HZ);
	}
	return ret;
}
static void __exit gauge_stop(void)
{
	if (watching)
		power_supply_unreg_notifier(&supply_nb);
	cancel_delayed_work_sync(&poll_work);
	power_supply_unregister_extension(bat, &ext);
	release_supplies();
}
module_init(gauge_start);
module_exit(gauge_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359 coulomb counter with temperature-compensated OCV seed");
