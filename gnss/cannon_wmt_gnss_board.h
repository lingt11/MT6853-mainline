/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_WMT_GNSS_BOARD_H
#define CANNON_WMT_GNSS_BOARD_H

#include <linux/device.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>

#define CANNON_CONSYS_PATH "/consys@18002000"

static int cannon_gnss_verify_lna(struct device_node *consys,
				 struct device_node *pio)
{
	static const char *const state_names[] = {
		"gps_lna_state_init", "gps_lna_state_oh", "gps_lna_state_ol",
	};
	static const char *const prop_names[] = {
		"pinctrl-1", "pinctrl-2", "pinctrl-3",
	};
	struct pinctrl *p;
	struct platform_device *pdev;
	u32 expected;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(state_names); i++) {
		struct device_node *group, *parent, *pins;
		u32 mux;
		bool valid;

		if (of_property_match_string(consys, "pinctrl-names", state_names[i]) != i + 1)
			return -EINVAL;
		if (of_property_count_u32_elems(consys, prop_names[i]) != 1)
			return -EINVAL;

		group = of_parse_phandle(consys, prop_names[i], 0);
		if (!group)
			return -EINVAL;
		parent = of_get_parent(group);
		pins = of_get_child_by_name(group, "pins_cmd_dat");
		/* Xiaomi's MT6853 GPIO87: GPIO = 0, GPS_L1_ELNA_EN = 2. */
		expected = (87U << 8) | (i == 1 ? 2 : 0);
		valid = parent == pio && pins &&
			of_property_count_u32_elems(pins, "pinmux") == 1 &&
			!of_property_read_u32(pins, "pinmux", &mux) && mux == expected &&
			of_property_read_bool(pins, "output-low") == (i != 1) &&
			!of_property_read_bool(pins, "output-high");
		of_node_put(pins);
		of_node_put(parent);
		of_node_put(group);
		if (!valid)
			return -EINVAL;
	}

	/* WMT must already own CONSYS; never select its pins independently. */
	pdev = of_find_device_by_node(consys);
	if (!pdev)
		return -ENODEV;
	device_lock(&pdev->dev);
	if (!device_is_bound(&pdev->dev)) {
		ret = -ENODEV;
		goto unlock;
	}

	p = pinctrl_get(&pdev->dev);
	if (IS_ERR(p)) {
		ret = PTR_ERR(p);
		goto unlock;
	}
	ret = 0;
	for (i = 0; i < ARRAY_SIZE(state_names); i++) {
		struct pinctrl_state *state = pinctrl_lookup_state(p, state_names[i]);

		if (IS_ERR(state)) {
			ret = PTR_ERR(state);
			break;
		}
	}
	pinctrl_put(p);
unlock:
	device_unlock(&pdev->dev);
	put_device(&pdev->dev);
	return ret;
}

static int cannon_gnss_board_ready(void)
{
	struct device_node *consys, *pio;
	int ret = -ENODEV;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	pio = of_find_node_by_path("/pinctrl@10005000");
	consys = of_find_node_by_path(CANNON_CONSYS_PATH);
	if (pio && consys && of_device_is_available(pio) &&
	    of_device_is_available(consys) &&
	    of_device_is_compatible(pio, "mediatek,mt6853-pinctrl") &&
	    of_device_is_compatible(consys, "mediatek,mt6853-consys"))
		ret = cannon_gnss_verify_lna(consys, pio);
	of_node_put(consys);
	of_node_put(pio);
	return ret;
}

#endif
