// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include "ir-blob.h"

static int cookie;

static int __init cannon_ir_init(void)
{
	struct device_node *pio, *tx;
	bool valid;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	tx = of_find_node_by_path("/ir-transmitter");
	if (tx) {
		of_node_put(tx);
		return -EEXIST;
	}
	pio = of_find_node_by_path("/pinctrl@10005000");
	valid = pio && pio->phandle == 0x1e &&
		of_device_is_compatible(pio, "mediatek,mt6853-pinctrl");
	of_node_put(pio);
	if (!valid)
		return -ENODEV;
	ret = of_overlay_fdt_apply(ir_blob, sizeof(ir_blob), &cookie, NULL);
	if (ret && cookie > 0)
		of_overlay_remove(&cookie);
	return ret;
}

static void __exit cannon_ir_exit(void)
{
	if (of_overlay_remove(&cookie))
		pr_err("cannon-ir: failed to remove transmitter overlay\n");
}
module_init(cannon_ir_init);
module_exit(cannon_ir_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon GPIO139 infrared transmitter overlay");
MODULE_SOFTDEP("pre: rc-core ir-nec-decoder ir-jvc-decoder ir-rc5-decoder ir-rc6-decoder ir-sanyo-decoder ir-sharp-decoder ir-sony-decoder gpio-ir-tx");
