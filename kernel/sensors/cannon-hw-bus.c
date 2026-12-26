// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include "hardware-blob.h"
static int cookie;
static bool matches(const char *path, u32 id)
{
	struct device_node *np = of_find_node_by_path(path);
	bool ok = np && np->phandle == id;

	of_node_put(np);
	return ok;
}
static bool exists(const char *path)
{
	struct device_node *np = of_find_node_by_path(path);
	bool found = !!np;

	of_node_put(np);
	return found;
}

static int __init install_overlay(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853") ||
	    !matches("/syscon@10000000", 0x10) ||
	    !matches("/pinctrl@10005000", 0x1e))
		return -ENODEV;
	if (exists("/cannon-imu") || exists("/cannon-sensors") ||
	    exists("/spi@11012000") || exists("/i2c@11d20000") ||
	    exists("/i2c@11f00000"))
		return -EBUSY;
	if (!matches("/syscon@10001000", 0x0f))
		return -ENODEV;
	ret = of_overlay_fdt_apply(cam_blob, sizeof(cam_blob), &cookie, NULL);
	if (ret && cookie > 0)
		of_overlay_remove(&cookie);
	return ret;
}
static void __exit uninstall_overlay(void)
{
	int ret = of_overlay_remove(&cookie);

	if (ret)
		pr_err("sensor: overlay removal failed: %d\n", ret);
}
module_init(install_overlay);
module_exit(uninstall_overlay);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon sensor bus tree");
MODULE_SOFTDEP("pre: industrialio kfifo_buf industrialio-triggered-buffer ak8975 stk3310 cannon-i2c1 cannon-bmi220");
