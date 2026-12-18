// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/power_supply.h>
static struct power_supply *bat, *charger;
static const enum power_supply_property fields[] = {
	POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_PRESENT, POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, POWER_SUPPLY_PROP_CHARGE_FULL,
	POWER_SUPPLY_PROP_CHARGE_NOW, POWER_SUPPLY_PROP_CHARGE_COUNTER,
	POWER_SUPPLY_PROP_CURRENT_AVG
};
#include "cannon_profiles.h"

extern int cannon_pmic_read16(u16 reg);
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

/* CURRENT_NOW latches CAR under the parent driver's lock. No PMIC writes
 * here. Retry at the next poll if another latch crossed a word boundary.
 */
static int integrate(void)
{
	union power_supply_propval i, v, temp;
	int hi, lo, ret;
	s32 raw;
	s64 now, elapsed, delta, nah, uah;

	ret = power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_CURRENT_NOW, &i);
	if (ret)
		return ret;
	hi = cannon_pmic_read16(0xd18);
	lo = cannon_pmic_read16(0xd16);
	if (hi < 0 || lo < 0 || hi != cannon_pmic_read16(0xd18))
		return -EIO;
	raw = (s32)((u32)hi << 16 | lo);
	now = ktime_to_ms(ktime_get_boottime());
	if (!anchored) {
		if (power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_VOLTAGE_NOW, &v) ||
		    power_supply_get_property_direct(bat, POWER_SUPPLY_PROP_TEMP, &temp))
			return -ENODATA;
		remaining = seed(v.intval, i.intval, temp.intval);
		anchored = true;
	} else {
		elapsed = now - prev_ms;
		/* One's complement, 85 nAh/count, 5 mOhm, CAR_TUNE=100. */
		delta = (s32)((u32)raw - (u32)raw_car);
		if (raw < 0 && raw_car >= 0 && delta < 0)
			delta++;
		if (raw >= 0 && raw_car < 0 && delta > 0)
			delta--;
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
	if (!integrate() && state == POWER_SUPPLY_STATUS_FULL) {
		WRITE_ONCE(remaining, full_uah);
		residue = 0;
	}
	next = DIV_ROUND_CLOSEST(remaining * 100, full_uah);
	if (next != READ_ONCE(soc) || state != last_status) {
		WRITE_ONCE(soc, next);
		last_status = state;
		power_supply_changed(bat);
	}
	schedule_delayed_work(&poll_work, 15 * HZ);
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
		ret = integrate();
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
	else
		schedule_delayed_work(&poll_work, 15 * HZ);
	return ret;
}
static void __exit gauge_stop(void)
{
	cancel_delayed_work_sync(&poll_work);
	power_supply_unregister_extension(bat, &ext);
	release_supplies();
}
module_init(gauge_start);
module_exit(gauge_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359 coulomb counter with temperature-compensated OCV seed");
