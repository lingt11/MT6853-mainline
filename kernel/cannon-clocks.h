/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_CLOCKS_H
#define CANNON_CLOCKS_H

#include <linux/clk.h>
#include <linux/device.h>
#include <linux/of.h>
#include <dt-bindings/clock/mt8192-clk.h>

/* Cannon uses MT8192 provider IDs, but MT6853 I2C wrapper gates.
 * Keep the shared mux referenced independently of each local gate.
 */
static inline struct clk *cannon_clk_get(const char *compat, unsigned int index)
{
	struct of_phandle_args spec = { .args_count = 1, .args = { index } };
	struct clk *clk;
	spec.np = of_find_compatible_node(NULL, NULL, compat);
	if (!spec.np)
		return ERR_PTR(-ENODEV);
	clk = of_clk_get_from_provider(&spec);
	of_node_put(spec.np);
	return clk;
}

#define CANNON_LOCAL "xiaomi,cannon-local-clocks"
#define CANNON_CAM "mediatek,mt6853-cam-bridges"

static inline void cannon_clk_put(void *data)
{
	clk_put(data);
}

static inline int cannon_bus_gate(struct device *dev, struct clk **owner, unsigned int id)
{
	struct clk *clk = cannon_clk_get(CANNON_LOCAL, id);

	if (IS_ERR(clk))
		return PTR_ERR(clk);
	*owner = clk;
	return devm_add_action_or_reset(dev, cannon_clk_put, clk);
}

static inline int cannon_clk_hold(struct clk **owner, const char *compat,
				  unsigned int index, unsigned long expected)
{
	struct clk *clk = cannon_clk_get(compat, index);
	unsigned long rate;
	int ret;

	if (IS_ERR(clk))
		return PTR_ERR(clk);
	ret = clk_prepare_enable(clk);
	if (ret)
		goto put;
	rate = clk_get_rate(clk);
	if (!rate || (expected && rate != expected)) {
		pr_err("cannon: %s clock %u unexpected rate %lu\n", compat, index, rate);
		clk_disable_unprepare(clk);
		ret = -ERANGE;
		goto put;
	}
	*owner = clk;
	return 0;
put:
	clk_put(clk);
	return ret;
}

static inline void cannon_clk_drop(void *data)
{
	struct clk *clk = data;

	if (clk) {
		clk_disable_unprepare(clk);
		clk_put(clk);
	}
}

static inline int cannon_devm_top_clk(struct device *dev, unsigned int id,
				     unsigned long expected)
{
	struct clk *clk;
	int ret = cannon_clk_hold(&clk, "mediatek,mt8192-topckgen", id, expected);

	if (ret)
		return dev_err_probe(dev, ret, "top clock %u unavailable\n", id);
	return devm_add_action_or_reset(dev, cannon_clk_drop, clk);
}
#endif
