// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include "gce_blob.h"
static int id;
static int __init add_video(void)
{
	struct device_node *node = of_find_node_by_phandle(15);
	bool ok = of_device_is_compatible(node, "mediatek,mt8192-infracfg");

	of_node_put(node);
	if (!ok)
		return -ENODEV;
	node = of_find_node_by_path("/mailbox@10228000");
	if (node) {
		of_node_put(node);
		return -EBUSY;
	}
	return of_overlay_fdt_apply(gce_dtbo, gce_dtbo_len, &id, NULL);
}
static void __exit del_video(void)
{
	WARN_ON(of_overlay_remove(&id));
}
module_init(add_video);
module_exit(del_video);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon GCE temporary device tree overlay");
