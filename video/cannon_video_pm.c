// SPDX-License-Identifier: GPL-2.0-only
/* One runtime PM cycle. Gate drivers verify enable by status readback. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/of.h>

static int check_domain(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	int ret;

	if (!dev->pm_domain)
		return -ENODEV;
	pm_runtime_enable(dev);
	ret = pm_runtime_resume_and_get(dev);
	if (!ret) {
		dev_info(dev, "domain resumed\n");
		ret = pm_runtime_put_sync_suspend(dev);
	}
	pm_runtime_disable(dev);
	dev_info(dev, "cycle=%d suspended=%d\n", ret,
		 pm_runtime_status_suspended(dev));
	return ret < 0 ? ret : 0;
}

static const struct of_device_id matches[] = {
	{ .compatible = "xiaomi,cannon-vdec" },
	{ .compatible = "xiaomi,cannon-venc" },
	{}
};
static struct platform_driver test_driver = {
	.probe = check_domain,
	.driver = {
		.name = "cannon-video-pm",
		.of_match_table = matches,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(test_driver);
MODULE_DESCRIPTION("Cannon video power domain diagnostic");
MODULE_LICENSE("GPL");
