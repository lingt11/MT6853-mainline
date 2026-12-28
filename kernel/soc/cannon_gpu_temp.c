// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 CPU LVTS, calibration specific to this handset's LK devinfo. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/thermal.h>
#include <linux/delay.h>
#include <linux/platform_device.h>
#include <linux/string.h>
/* LVTS3-0 only. Cannon devinfo[193] and [206], golden 60. */
#include "../cannon-clocks.h"
static struct clk *supply_clk;
static void __iomem *infra, *lv;
static const u32 counts[1][1] = {{35120}};
static const u32 reference[] = {2848};
static int index_tc[] = { 0 };
static const unsigned int n[] = { 1 };
static struct thermal_zone_device *zone;
static int started;
static const int offsets[] = { 4, 8, 0x38, 0x40, 0x48, 0x54, 0x58, 0x5c, 0x60 };
static u32 saved[1][ARRAY_SIZE(offsets)];
static int command(void __iomem *a, u32 cmd)
{
	u32 v;
	writel(cmd, a + 0x50);
	udelay(5);
	return readl_poll_timeout(a + 0x50, v, !(v & BIT(24)), 2, 500);
}
static int configure(int i)
{
	static const u16 seq[] = { 0x0300, 0x06f8, 0x07a6, 0x0500, 0x0420,
				   0x0a8c, 0x0cfc, 0x098d, 0x08f1 };
	void __iomem *a = lv + 0x100 * i;
	int j;
	u32 v, rc, cal;
	if (readl(a + 0xe4) || readl(a) || readl(a + 0xc))
		return -EBUSY;
	for (j = 0; j < ARRAY_SIZE(offsets); j++)
		saved[i][j] = readl(a + offsets[j]);
	started++;
	writel(1, a + 0xe4);
	if (command(a, 0x8103ffff) || command(a, 0x8502fc55))
		return -ETIMEDOUT;
	v = readl(a + 0x4c) & 255;
	pr_info("cannon-gpu: LVTS3 channel%d ID=%x\n", i, v);
	if (v != 0x83)
		return -ENODEV;
	for (j = 0; j < ARRAY_SIZE(seq); j++)
		if (command(a, 0x81030000 | seq[j]))
			return -ETIMEDOUT;
	for (j = 0; j < n[i]; j++) {
		if (command(a, 0x81030d00 | j) || command(a, 0x81030302))
			return -ETIMEDOUT;
		udelay(40);
		if (readl_poll_timeout(a + 0x50, v, !(v & BIT(25)), 2, 500) ||
		    command(a, 0x81020000))
			return -ETIMEDOUT;
		rc = readl(a + 0xb0) & 0xffffff;
		if ((u64)max(rc, reference[i]) * 1000 >
		    (u64)min(rc, reference[i]) * 1061)
			rc = reference[i];
		if (command(a, 0x81030d10 | j))
			return -ETIMEDOUT;
		cal = ((u64)rc * counts[i][j]) >> 14;
		writel(cal, a + 0x54 + 4 * j);
		if (readl(a + 0x54 + 4 * j) != cal)
			return -EIO;
	}
	writel(0x13121110, a + 0x40);
	writel(0x300, a + 0x48);
	if (command(a, 0x810306b8))
		return -ETIMEDOUT;
	writel(0x10000c, a + 4);
	writel(0x10001, a + 8);
	writel(0, a + 0x38);
	writel(0x200 | GENMASK(n[i] - 1, 0), a);
	return 0;
}
#include <linux/of_platform.h>
#include <linux/pm_qos.h>
static struct dev_pm_qos_request fault_req;
static struct platform_device *gpu_dev;

static int sensor_limit(int i, bool limit)
{
	if (!gpu_dev) {
		struct device_node *np;

		if (!limit)
			return 0;
		np = of_find_node_by_path("/gpu@13000000");
		if (!np)
			return -ENODEV;
		gpu_dev = of_find_device_by_node(np);
		of_node_put(np);
		if (!gpu_dev)
			return -ENODEV;
	}
	if (!dev_pm_qos_request_active(&fault_req))
		return dev_pm_qos_add_request(&gpu_dev->dev, &fault_req,
					      DEV_PM_QOS_MAX_FREQUENCY, limit ? 390000 :
					      PM_QOS_MAX_FREQUENCY_DEFAULT_VALUE);
	return dev_pm_qos_update_request(&fault_req, limit ? 390000 :
					 PM_QOS_MAX_FREQUENCY_DEFAULT_VALUE);
}
#include "lvts-guard.h"
static const struct thermal_trip trips[] = {
	{ .temperature = 75000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 85000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 95000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 110000, .type = THERMAL_TRIP_CRITICAL },
};
/*
 * Panfrost registers a standard devfreq cooling device (state 0 is the
 * fastest OPP).  For the 390-950MHz table these are the indices that cap
 * the GPU at 700MHz / 515MHz / 390MHz for the three passive trips.
 */
static const int cool_states[] = { 20, 30, 36 };
static bool match_cluster(struct thermal_zone_device *tz, const struct thermal_trip *t,
			  struct thermal_cooling_device *c, struct cooling_spec *spec)
{
	unsigned long max_state;
	int i;

	if (strcmp(c->type, "devfreq-13000000.gpu"))
		return false;
	/* These indices are only valid for the full Cannon OPP table. */
	if (!c->ops->get_max_state ||
	    c->ops->get_max_state(c, &max_state) ||
	    max_state != cool_states[ARRAY_SIZE(cool_states) - 1])
		return false;
	for (i = 0; i < ARRAY_SIZE(cool_states); i++)
		if (t->temperature == trips[i].temperature) {
			spec->lower = spec->upper = cool_states[i];
			return true;
		}
	return false;
}
static const struct thermal_zone_device_ops ops = {
	.get_temp = get_temp, .should_bind = match_cluster,
};
static void cleanup(void)
{
	int j;

	if (!IS_ERR_OR_NULL(zone))
		thermal_zone_device_unregister(zone);
	if (guards[0].initialized)
		cancel_delayed_work_sync(&guards[0].work);
	if (dev_pm_qos_request_active(&fault_req))
		dev_pm_qos_remove_request(&fault_req);
	if (gpu_dev)
		put_device(&gpu_dev->dev);
	if (started) {
		writel(0, lv);
		usleep_range(2000, 3000);
		command(lv, 0x8103ffff);
		for (j = 0; j < ARRAY_SIZE(offsets); j++)
			writel(saved[0][j], lv + offsets[j]);
		writel(0, lv + 0xe4);
	}
	if (lv)
		iounmap(lv);
	if (infra)
		iounmap(infra);
	cannon_clk_drop(supply_clk);
	release_mem_region(0x1100b000, 0x100);
}
static int __init start(struct platform_device *pdev)
{
	int clkret;
	int t, err = -ENODEV;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x1100b000, 0x100, "cannon-gpu-lvts"))
		return -EBUSY;
	clkret = cannon_clk_hold(&supply_clk, "mediatek,mt8192-infracfg", CLK_INFRA_THERM, 0);
	if (clkret) {
		cleanup();
		return clkret;
	}
	infra = ioremap(0x10001000, 4096);
	lv = ioremap(0x1100b000, 0x100);
	if (!infra || !lv || (readl(infra + 0x90) & BIT(10)))
		goto fail;
	err = configure(0);
	if (err)
		goto fail;
	msleep(60);
	guard_start(0, &t);
	pr_info("cannon-gpu: LVTS3-0 %d mC\n", t);
	zone = thermal_zone_device_register_with_trips("cannon-gpu", trips,
		ARRAY_SIZE(trips), &index_tc[0], &ops, NULL, 250, 1000);
	if (IS_ERR(zone)) {
		err = PTR_ERR(zone);
		goto fail;
	}
	err = thermal_zone_device_enable(zone);
	if (!err)
		return 0;
fail:
	cleanup();
	return err;
}
static void cannon_remove(struct platform_device *pdev)
{
	cleanup();
}

static const struct of_device_id cannon_match[] = {
	{ .compatible = "xiaomi,cannon-gpu-lvts" }, {}
};
MODULE_DEVICE_TABLE(of, cannon_match);

static struct platform_driver cannon_driver = {
	.driver = {
		.name = "cannon-gpu-lvts",
		.of_match_table = cannon_match,
		.suppress_bind_attrs = true,
	},
	.remove = cannon_remove,
};
module_platform_driver_probe(cannon_driver, start);
MODULE_SOFTDEP("pre: cannon_bind");
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon GPU LVTS3-0 passive cooling for Panfrost devfreq");
