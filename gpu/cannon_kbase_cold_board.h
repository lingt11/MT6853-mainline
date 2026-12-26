/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_KBASE_COLD_BOARD_H
#define CANNON_KBASE_COLD_BOARD_H

#include <linux/errno.h>
#include <linux/of.h>
#include <linux/string.h>

static inline int cannon_kbase_board_select(struct device_node *np)
{
	const char *status;

	if (of_device_is_available(np))
		return -EBUSY;
	if (of_property_read_string(np, "status", &status) ||
	    strcmp(status, "disabled"))
		return -ENODEV;
	if (of_property_read_bool(np, "cannon,kbase-cold-test")) {
		return IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST) &&
		       of_property_count_strings(np, "compatible") == 1 &&
		       of_device_is_compatible(np, "cannon,mt6853-mali-kbase")
		       ? 1 : -ENODEV;
	}
	if (of_property_count_strings(np, "compatible") != 2 ||
	    of_property_match_string(np, "compatible", "mediatek,mt6853-mali") != 0 ||
	    of_property_match_string(np, "compatible", "arm,mali-valhall-jm") != 1)
		return -ENODEV;
	return 0;
}

#if IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST)
/* This is a private DT profile. Do not publish into a live or shared graph.
 * Linux platform probe may attach genpd before the driver's own probe.
 */
static inline int cannon_kbase_board_supply(struct device_node *gpu,
					   struct device_node **out)
{
	struct device_node *np, *pd;
	u32 cells;

	if (!out || of_count_phandle_with_args(gpu, "power-domains", "#power-domain-cells") != 1 ||
	    of_count_phandle_with_args(gpu, "clocks", "#clock-cells") != 1 ||
	    of_property_count_strings(gpu, "clock-names") != 1 ||
	    of_property_match_string(gpu, "clock-names", "core") != 0 ||
	    of_property_present(gpu, "assigned-clocks") ||
	    of_property_present(gpu, "operating-points-v2"))
		return -EINVAL;

	pd = of_parse_phandle(gpu, "power-domains", 0);
	if (!pd)
		return -EINVAL;
	np = of_parse_phandle(gpu, "clocks", 0);
	if (np != pd) {
		of_node_put(np);
		goto bad_supply;
	}
	of_node_put(np);

	if (!of_device_is_compatible(pd, "cannon,mfg-pd") ||
	    !of_device_is_available(pd) ||
	    of_property_read_u32(pd, "#power-domain-cells", &cells) || cells ||
	    of_property_read_u32(pd, "#clock-cells", &cells) || cells)
		goto bad_supply;

	for (np = of_find_all_nodes(NULL); np; np = of_find_all_nodes(np)) {
		struct of_phandle_args args;
		int i, n;

		if (np != pd && of_device_is_compatible(np, "cannon,mfg-pd"))
			goto busy;
		if (np == gpu || !of_device_is_available(np))
			continue;
		if (of_device_is_compatible(np, "arm,mali-valhall-jm") ||
		    of_device_is_compatible(np, "mediatek,mt6853-mali") ||
		    of_device_is_compatible(np, "cannon,mt6853-mali-kbase"))
			goto busy;
		n = of_count_phandle_with_args(np, "power-domains", "#power-domain-cells");
		for (i = 0; i < n; i++) {
			bool shares;
			if (of_parse_phandle_with_args(np, "power-domains", "#power-domain-cells", i, &args))
				goto busy;
			shares = args.np == pd;
			of_node_put(args.np);
			if (shares)
				goto busy;
		}
		n = of_count_phandle_with_args(np, "clocks", "#clock-cells");
		for (i = 0; i < n; i++) {
			bool shares;
			if (of_parse_phandle_with_args(np, "clocks", "#clock-cells", i, &args))
				goto busy;
			shares = args.np == pd;
			of_node_put(args.np);
			if (shares)
				goto busy;
		}
	}
	*out = pd;
	return 0;

busy:
	of_node_put(np);
	of_node_put(pd);
	return -EBUSY;
bad_supply:
	of_node_put(pd);
	return -ENODEV;
}
#endif
#endif
