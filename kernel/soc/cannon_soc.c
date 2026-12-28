// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 CPU LVTS, calibration specific to this handset's LK devinfo. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/thermal.h>
#include <linux/delay.h>
#include "../cannon-clocks.h"
static struct clk *supply_clk;
static void __iomem *infra, *pll, *divs, *lv;
static const u32 counts[2][4] = { { 35350, 35351, 35287, 35275 },
				  { 35205, 35229 } };
static const u32 reference[] = { 2842, 2877 };
static int index_tc[] = { 0, 1 };
static const unsigned int n[] = { 4, 2 };
static const char *const names[] = { "cannon-little", "cannon-big" };
static struct thermal_zone_device *zones[2];
static int started;
static const int offsets[] = { 4, 8, 0x38, 0x40, 0x48, 0x54, 0x58, 0x5c, 0x60 };
static u32 saved[2][ARRAY_SIZE(offsets)];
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
	pr_info("cannon-soc: TC%d ID=%x\n", i, v);
	if (v != 0x81 + i)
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
#include "cool.inc"
static struct freq_qos_request fault_req[ARRAY_SIZE(n)];

static int sensor_limit(int i, bool limit)
{
	struct cluster_limit *l = &limits[i];
	int cap = limit ? l->cap[ARRAY_SIZE(l->cap) - 1] : FREQ_QOS_MAX_DEFAULT_VALUE;

	if (!freq_qos_request_active(&fault_req[i]))
		return freq_qos_add_request(&l->policy->constraints, &fault_req[i],
					    FREQ_QOS_MAX, cap);
	return freq_qos_update_request(&fault_req[i], cap);
}
#include "lvts-guard.h"

static const struct thermal_zone_device_ops ops = { .get_temp = get_temp, .should_bind = match_cluster };
static int khz(char *buf, const struct kernel_param *kp)
{
	int i = *(int *)kp->arg;
	if (!divs || !pll)
		return -ENODEV;
	u32 d = readl(divs + 0x2a0 + i * 4), p = readl(pll + 0x20c + i * 16);
	u32 div = (d >> 17) & 31, post = (p >> 24) & 7;
	if (((d >> 9) & 3) != 1 || post > 4 || div < 8 || div > 11)
		return -ENODATA;
	return sysfs_emit(buf, "%llu\n",
			  (((u64)(p & 0x3fffff) * 26000 * (12 - div)) >>
			   (16 + post)));
}
static int little, big = 1;
static const struct kernel_param_ops freq_ops = { .get = khz };
module_param_cb(little_khz, &freq_ops, &little, 0444);
module_param_cb(big_khz, &freq_ops, &big, 0444);
static void cleanup(void)
{
	int i, j;
	for (i = 0; i < 2; i++)
		if (!IS_ERR_OR_NULL(zones[i]))
			thermal_zone_device_unregister(zones[i]);
	for (i = 0; i < ARRAY_SIZE(guards); i++) {
		if (guards[i].initialized)
			cancel_delayed_work_sync(&guards[i].work);
		if (freq_qos_request_active(&fault_req[i]))
			freq_qos_remove_request(&fault_req[i]);
	}
	release_limits();
	while (started) {
		void __iomem *a = lv + 0x100 * (--started);
		writel(0, a);
		usleep_range(2000, 3000);
		command(a, 0x8103ffff);
		for (j = 0; j < ARRAY_SIZE(offsets); j++)
			writel(saved[started][j], a + offsets[j]);
		writel(0, a + 0xe4);
	}
	if (lv)
		iounmap(lv);
	if (divs)
		iounmap(divs);
	if (pll)
		iounmap(pll);
	if (infra)
		iounmap(infra);
	cannon_clk_drop(supply_clk);
	release_mem_region(0x11278000, 0x200);
}
static int __init start(struct platform_device *pdev)
{
	int clkret;
	int i, t, ret = -ENOMEM;
	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x11278000, 0x200, "cannon-lvts"))
		return -EBUSY;
	clkret = cannon_clk_hold(&supply_clk, "mediatek,mt8192-infracfg", CLK_INFRA_THERM, 0);
	if (clkret) {
		cleanup();
		return clkret;
	}
	infra = ioremap(0x10001000, 4096);
	pll = ioremap(0x1000c000, 4096);
	divs = ioremap(0x0c53a000, 4096);
	lv = ioremap(0x11278000, 0x200);
	if (!infra || !pll || !divs || !lv)
		goto fail;
	ret = -EHOSTDOWN;
	if (readl(infra + 0x90) & BIT(10))
		goto fail;
	for (i = 0; i < 2; i++) {
		ret = configure(i);
		if (ret)
			goto fail;
	}
	msleep(60);
	for (i = 0; i < 2; i++) {
		guard_start(i, &t);
		pr_info("cannon-soc: %s peak=%d mC\n", names[i], t);
		ret = register_limit(i);
		if (ret)
			goto fail;
		zones[i] = thermal_zone_device_register_with_trips(
			names[i], trips, ARRAY_SIZE(trips), &index_tc[i], &ops, NULL, 250, 1000);
		if (IS_ERR(zones[i])) {
			ret = PTR_ERR(zones[i]);
			goto fail;
		}
		ret = thermal_zone_device_enable(zones[i]);
		if (ret)
			goto fail;
	}
	return 0;
fail:
	pr_err("cannon-soc: init error=%d\n", ret);
	cleanup();
	return ret;
}
static void cannon_remove(struct platform_device *pdev)
{
	cleanup();
}

static const struct of_device_id cannon_match[] = {
	{ .compatible = "xiaomi,cannon-cpu-lvts" }, {}
};
MODULE_DEVICE_TABLE(of, cannon_match);

static struct platform_driver cannon_driver = {
	.driver = {
		.name = "cannon-cpu-lvts",
		.of_match_table = cannon_match,
		.suppress_bind_attrs = true,
	},
	.remove = cannon_remove,
};
module_platform_driver_probe(cannon_driver, start);
MODULE_SOFTDEP("pre: cannon_cpufreq");
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon CPU LVTS and PLL telemetry");
