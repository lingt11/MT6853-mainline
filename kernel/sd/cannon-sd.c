// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include "sd-blob.h"

extern int cannon_sd_rail(unsigned int id, int on);
static int cookie;

static int rail_on(struct regulator_dev *r)
{
	return cannon_sd_rail(rdev_get_id(r), 1);
}

static int rail_off(struct regulator_dev *r)
{
	return cannon_sd_rail(rdev_get_id(r), 0);
}

static int rail_enabled(struct regulator_dev *r)
{
	return cannon_sd_rail(rdev_get_id(r), -1);
}

static const struct regulator_ops ops = {
	.enable = rail_on,
	.disable = rail_off,
	.is_enabled = rail_enabled,
	.list_voltage = regulator_list_voltage_linear,
};

static const struct regulator_desc rails[] = {
	{ .id = 3, .name = "cannon-vmc", .owner = THIS_MODULE,
	  .type = REGULATOR_VOLTAGE, .ops = &ops,
	  .fixed_uV = 3000000, .min_uV = 3000000, .n_voltages = 1 },
	{ .id = 5, .name = "cannon-vmch", .owner = THIS_MODULE,
	  .type = REGULATOR_VOLTAGE, .ops = &ops,
	  .fixed_uV = 3000000, .min_uV = 3000000, .n_voltages = 1 },
};

static int rail_probe(struct platform_device *pdev)
{
	struct regulator_init_data init = {
		.constraints.valid_ops_mask = REGULATOR_CHANGE_STATUS,
	};
	struct regulator_config cfg = {
		.dev = &pdev->dev, .of_node = pdev->dev.of_node, .init_data = &init,
	};
	const struct regulator_desc *desc = device_get_match_data(&pdev->dev);

	return PTR_ERR_OR_ZERO(devm_regulator_register(&pdev->dev, desc, &cfg));
}

static const struct of_device_id matches[] = {
	{ .compatible = "xiaomi,cannon-sd-vmc", .data = &rails[0] },
	{ .compatible = "xiaomi,cannon-sd-vmch", .data = &rails[1] },
	{}
};
static struct platform_driver rail_driver = {
	.probe = rail_probe,
	.driver = { .name = "cannon-sd-rails", .of_match_table = matches,
		    .suppress_bind_attrs = true },
};

static bool check_node(const char *path, u32 phandle)
{
	struct device_node *np = of_find_node_by_path(path);
	bool ok = np && np->phandle == phandle;

	of_node_put(np);
	return ok;
}

static int __init install(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853") ||
	    !check_node("/pinctrl@10005000", 0x1e) ||
	    !check_node("/interrupt-controller@c000000", 1) ||
	    !check_node("/syscon@10000000", 0x10) ||
	    !check_node("/syscon@10001000", 0x0f))
		return -ENODEV;
	for (int i = 0; i < ARRAY_SIZE(rails); i++) {
		ret = cannon_sd_rail(rails[i].id, -1);
		if (ret)
			return ret < 0 ? ret : -EBUSY;
	}
	ret = platform_driver_register(&rail_driver);
	if (ret)
		return ret;
	ret = of_overlay_fdt_apply(sd_blob, sizeof(sd_blob), &cookie, NULL);
	if (ret) {
		if (cookie > 0)
			of_overlay_remove(&cookie);
		platform_driver_unregister(&rail_driver);
	}
	return ret;
}
/* Keep the overlay pinned for the lifetime of the removable block device. */
module_init(install);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon microSD slot and MT6360 LDO3/LDO5");
MODULE_SOFTDEP("pre: mmc_block post: mtk-sd");
