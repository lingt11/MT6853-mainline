// SPDX-License-Identifier: GPL-2.0-only
/* Enable the /wifi@18000000 platform device so the wlan HIF driver probes. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/slab.h>
#include "wifi.inc"

static int overlay;

static int __init wifinode_init(void)
{
	struct device_node *np;
	void *blob;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	np = of_find_node_by_path("/wifi@18000000");
	if (!np)
		return -ENODEV;
	if (of_device_is_available(np)) {
		of_node_put(np);
		pr_info("cannon-wifinode: already enabled\n");
		return 0;
	}
	of_node_put(np);
	blob = kmemdup(wifi_dtbo, sizeof(wifi_dtbo), GFP_KERNEL);
	if (!blob)
		return -ENOMEM;
	ret = of_overlay_fdt_apply(blob, sizeof(wifi_dtbo), &overlay, NULL);
	kfree(blob);
	if (ret) {
		pr_err("cannon-wifinode: overlay %d\n", ret);
		return ret;
	}
	np = of_find_node_by_path("/wifi@18000000");
	pr_info("cannon-wifinode: enabled=%d\n", np && of_device_is_available(np));
	of_node_put(np);
	return 0;
}

static void __exit wifinode_exit(void)
{
	if (overlay)
		of_overlay_remove(&overlay);
}

module_init(wifinode_init);
module_exit(wifinode_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("cannon wifi node enable");
