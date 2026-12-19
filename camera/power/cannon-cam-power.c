// SPDX-License-Identifier: GPL-2.0-only
/* Fixed-selector supplies. Never program voltage selectors or GPIO82. */
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/delay.h>

extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 reg, u16 val);

struct cam_rail {
	struct regmap *fan;
	bool analog;
};

static int check_selector(struct cam_rail *r)
{
	unsigned int v;
	int ret;

	if (r->analog) {
		ret = regmap_read(r->fan, 9, &v);
		if (ret)
			return ret;
		/* Factory default and 1.5 V + (179 - 16) * 8 mV. */
		return (!v || v == 179) ? 0 : -ERANGE;
	}
	ret = cannon_pmic_read16(0x2014);
	if (ret < 0)
		return ret;
	return ((ret >> 8) & 15) == 12 ? 0 : -ERANGE;
}

static int state(struct cam_rail *r)
{
	unsigned int v;
	int ret;

	if (!r->analog) {
		ret = cannon_pmic_read16(0x1c56);
		return ret < 0 ? ret : ret & 1;
	}
	ret = regmap_read(r->fan, 3, &v);
	return ret ? ret : !!(v & BIT(5));
}

static int enabled(struct regulator_dev *rd)
{
	return state(rdev_get_drvdata(rd));
}

static int set_rail(struct cam_rail *r, bool on)
{
	int v, ret, i;

	if (r->analog) {
		ret = regmap_update_bits(r->fan, 3, BIT(5), on ? BIT(5) : 0);
	} else {
		v = cannon_pmic_read16(0x1c52);
		if (v < 0)
			return v;
		if (v & ~1)
			return -EBUSY;
		ret = cannon_pmic_write16(0x1c52, on);
	}
	if (ret)
		return ret;
	for (i = 0; i < 10; i++) {
		usleep_range(100, 200);
		v = state(r);
		if (v < 0)
			return v;
		if (v == on)
			return 0;
	}
	return -ETIMEDOUT;
}

static int cam_enable(struct regulator_dev *rd)
{
	struct cam_rail *r = rdev_get_drvdata(rd);
	int ret = check_selector(r);

	if (ret)
		return ret;
	ret = state(r);
	if (ret)
		return ret < 0 ? ret : -EBUSY;
	ret = set_rail(r, true);
	if (ret && set_rail(r, false))
		dev_err(&rd->dev, "camera rail shutdown unconfirmed\n");
	return ret;
}

static int cam_disable(struct regulator_dev *rd)
{
	return set_rail(rdev_get_drvdata(rd), false);
}

static const struct regulator_ops cam_ops = {
	.enable = cam_enable,
	.disable = cam_disable,
	.is_enabled = enabled,
};

static const struct regulator_desc desc[] = {
	{ .name = "cam-vcamio", .id = 0, .ops = &cam_ops, .owner = THIS_MODULE,
	  .type = REGULATOR_VOLTAGE, .n_voltages = 1, .fixed_uV = 1800000 },
	{ .name = "cam-l6", .id = 1, .ops = &cam_ops, .owner = THIS_MODULE,
	  .type = REGULATOR_VOLTAGE, .n_voltages = 1, .fixed_uV = 2804000 },
};

static const struct regmap_config fan_cfg = {
	.reg_bits = 8, .val_bits = 8, .max_register = 9,
};

static int cam_power_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct regulator_init_data init = { .constraints.valid_ops_mask = REGULATOR_CHANGE_STATUS };
	struct regulator_config cfg = { .dev = dev, .init_data = &init };
	struct regulator_dev *rd;
	struct regmap *map;
	struct cam_rail *rails;
	unsigned int id, i;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") || client->addr != 0x35 ||
	    !of_device_is_compatible(client->adapter->dev.of_node, "xiaomi,cannon-camera-i2c"))
		return -ENODEV;
	map = devm_regmap_init_i2c(client, &fan_cfg);
	if (IS_ERR(map))
		return PTR_ERR(map);
	ret = regmap_read(map, 0, &id);
	if (ret || id != 1)
		return ret ?: -ENODEV;
	rails = devm_kcalloc(dev, ARRAY_SIZE(desc), sizeof(*rails), GFP_KERNEL);
	if (!rails)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(desc); i++) {
		rails[i].analog = i == 1;
		rails[i].fan = map;
		ret = check_selector(&rails[i]);
		if (ret)
			return ret;
		ret = state(&rails[i]);
		if (ret)
			return ret < 0 ? ret : -EBUSY;
	}
	for (i = 0; i < ARRAY_SIZE(desc); i++) {
		cfg.of_node = of_get_child_by_name(dev->of_node, desc[i].name);
		if (!cfg.of_node)
			return -EINVAL;
		cfg.driver_data = &rails[i];
		rd = devm_regulator_register(dev, &desc[i], &cfg);
		of_node_put(cfg.of_node);
		if (IS_ERR(rd))
			return PTR_ERR(rd);
	}
	return 0;
}

static const struct of_device_id cam_power_match[] = {
	{ .compatible = "xiaomi,cannon-cam-power" }, {}
};
MODULE_DEVICE_TABLE(of, cam_power_match);
static struct i2c_driver cam_power_driver = {
	.driver = { .name = "cannon-cam-power", .of_match_table = cam_power_match },
	.probe = cam_power_probe,
};
module_i2c_driver(cam_power_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6359P VCAMIO and FAN53870 L6");
