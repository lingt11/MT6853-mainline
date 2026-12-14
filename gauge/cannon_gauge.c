// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/power_supply.h>
static struct power_supply *bat, *charger;
static const enum power_supply_property fields[] = {
	POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_CAPACITY
};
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
static int read_field(struct power_supply *psy, const struct power_supply_ext *ext,
		      void *data, enum power_supply_property p,
		      union power_supply_propval *val)
{
	int ret;

	if (p == POWER_SUPPLY_PROP_STATUS)
		return power_supply_get_property(charger, p, val);
	if (p != POWER_SUPPLY_PROP_CAPACITY)
		return -EINVAL;
	/* Estimate only with low load, never feed this back into control. */
	ret = power_supply_get_property_direct(psy, POWER_SUPPLY_PROP_CURRENT_NOW, val);
	if (ret)
		return ret;
	if (val->intval < -100000 || val->intval > 100000)
		return -ENODATA;
	ret = power_supply_get_property_direct(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, val);
	if (!ret)
		val->intval = percent(val->intval / 1000);
	return ret;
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

	bat = power_supply_get_by_name("battery");
	charger = power_supply_get_by_name("charger");
	if (bat && charger)
		ret = power_supply_register_extension(bat, &ext, &charger->dev, NULL);
	if (ret)
		release_supplies();
	return ret;
}
static void __exit gauge_stop(void)
{
	power_supply_unregister_extension(bat, &ext);
	release_supplies();
}
module_init(gauge_start);
module_exit(gauge_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon read-only charger status and low-load capacity estimate");
