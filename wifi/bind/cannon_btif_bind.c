// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/clk-provider.h>
#include <dt-bindings/clock/mt8192-clk.h>
#include <linux/clkdev.h>
#include <linux/clk.h>
#include <linux/io.h>
#include "btif.inc"

static int overlay;
static void __iomem *infra;
static struct clk *btif_leaf;
struct gate {
	struct clk_hw hw;
	unsigned int offset;
	struct clk_lookup *lookup;
};
static struct gate gates[2] = { [1] = { .offset = 0xd8 } };
static int running(struct clk_hw *hw)
{
	struct gate *g = container_of(hw, struct gate, hw);
	return !(readl(infra + g->offset) & BIT(31));
}
/* The raw I2C clients do not yet hold the shared AP DMA clock. */
static int check_gate(struct clk_hw *hw)
{
	return running(hw) ? 0 : -EHOSTDOWN;
}
static const struct clk_ops ops = {
	.prepare = check_gate, .is_prepared = running,
};
static void release_clocks(int count)
{
	while (count--) {
		clkdev_drop(gates[count].lookup);
		if (count)
			clk_hw_unregister(&gates[count].hw);
	}
	if (btif_leaf)
		clk_put(btif_leaf);
	iounmap(infra);
}
/* Native BTIF uses infra bank 0 bit 31, status 0x90. */
static int register_btif_leaf(void)
{
	struct device_node *provider = of_find_node_by_path("/syscon@10001000");
	struct of_phandle_args args = {
		.np = provider, .args_count = 1, .args = { CLK_INFRA_BTIF },
	};
	int ret;

	if (!provider)
		return -ENODEV;
	if (!of_device_is_compatible(provider, "mediatek,mt8192-infracfg")) {
		of_node_put(provider);
		return -ENODEV;
	}
	btif_leaf = of_clk_get_from_provider(&args);
	of_node_put(provider);
	if (IS_ERR(btif_leaf)) {
		ret = PTR_ERR(btif_leaf);
		btif_leaf = NULL;
		return ret;
	}
	gates[0].lookup = clkdev_create(btif_leaf, "btifc", "1100c000.btif");
	return gates[0].lookup ? 0 : -ENOMEM;
}
static int __init setup(void)
{
	const char *names[] = {"cannon-btif", "cannon-apdma"};
	const char *con[] = {"btifc","apdmac"};
	struct device_node *np;
	struct platform_device *pdev;
	int i, ret, irq[3];

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	np = of_find_compatible_node(NULL, NULL, "mediatek,btif");
	if (np) {
		of_node_put(np);
		return -EBUSY;
	}
	infra = ioremap(0x10001000, SZ_4K);
	if (!infra)
		return -ENOMEM;
	for (i = 0; i < 2; i++) {
		struct clk_init_data init = {
			.name = names[i], .ops = &ops, .flags = CLK_IGNORE_UNUSED,
		};
		struct gate *g = &gates[i];

		if (!i) {
			ret = register_btif_leaf();
			if (ret)
				goto fail;
			continue;
		}
		ret = check_gate(&g->hw);
		if (ret)
			goto fail;
		g->hw.init = &init;
		ret = clk_hw_register(NULL, &g->hw);
		if (ret)
			goto fail;
		g->lookup = clkdev_hw_create(&g->hw, con[i], "1100c000.btif");
		if (!g->lookup) {
			clk_hw_unregister(&g->hw);
			ret = -ENOMEM;
			goto fail;
		}
	}
	ret = of_overlay_fdt_apply(btif_dtbo, sizeof(btif_dtbo), &overlay, NULL);
	if (ret)
		goto fail;
	np = of_find_node_by_path("/btif@1100c000");
	pdev = np ? of_find_device_by_node(np) : NULL;
	of_node_put(np);
	ret = -ENODEV;
	if (!pdev)
		goto fail;
	for (i = 0; i < 3; i++) {
		irq[i] = platform_get_irq(pdev, i);
		if (irq[i] <= 0 || !platform_get_resource(pdev, IORESOURCE_MEM, i))
			goto out;
	}
	for (i = 0; i < 2; i++) {
		struct clk *c = clk_get(&pdev->dev, con[i]);
		if (IS_ERR(c)) {
			ret = PTR_ERR(c);
			goto out;
		}
		clk_put(c);
	}
	pr_info("cannon-btif-bind: %s IRQ %d %d %d clock lookups available\n",
		dev_name(&pdev->dev), irq[0], irq[1], irq[2]);
	ret = 0;
out:
	put_device(&pdev->dev);
	if (!ret)
		return 0;
	i = 2;
fail:
	pr_err("cannon-btif-bind: setup failed %d\n", ret);
	if (overlay && of_overlay_remove(&overlay))
		return 0;
	release_clocks(i);
	return ret;
}
static void __exit teardown(void)
{
	of_overlay_remove(&overlay);
	release_clocks(2);
}
module_init(setup);
module_exit(teardown);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon BTIF live resource binding, firmware clock state");
