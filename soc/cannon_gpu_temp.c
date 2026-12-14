// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 CPU LVTS, calibration specific to this handset's LK devinfo. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/thermal.h>
#include <linux/delay.h>
#include <linux/platform_device.h>
#include <linux/pm_qos.h>
/* LVTS3-0 only. Cannon devinfo[193] and [206], golden 60. */
static void __iomem *infra, *lv;
static const u32 counts[1][1] = {{35120}};
static const u32 reference[] = {2848};
static int index_tc[] = { 0 };
static const unsigned int n[] = { 1 };
static struct thermal_zone_device *zone;
static struct thermal_cooling_device *cool;
static struct device *gpu;
static struct dev_pm_qos_request req;
static unsigned long state;
static const int caps[] = { PM_QOS_MAX_FREQUENCY_DEFAULT_VALUE, 700000, 515000, 390000 };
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
static int hottest(int i, int *temp)
{
	int j, t, peak = INT_MIN;
	void __iomem *a = lv + 0x100 * i;
	if (readl(infra + 0x90) & BIT(10))
		return -EAGAIN;
	for (j = 0; j < n[i]; j++) {
		u32 v = readl(a + 0x90 + 4 * j);
		if (!(v & BIT(16)))
			return -EAGAIN;
		t = 280460 + ((-250460LL * (v & 0xffff)) >> 14);
		if (t < -40000 || t > 150000)
			return -ERANGE;
		peak = max(peak, t);
	}
	*temp = peak;
	return 0;
}
static int get_temp(struct thermal_zone_device *tz, int *temp)
{
	return hottest(*(int *)thermal_zone_device_priv(tz), temp);
}
static const struct thermal_trip trips[] = {
	{ .temperature = 75000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 85000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 95000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
};
static int max_level(struct thermal_cooling_device *c, unsigned long *v)
{
	*v = ARRAY_SIZE(trips);
	return 0;
}
static int get_level(struct thermal_cooling_device *c, unsigned long *v)
{


	*v = READ_ONCE(state);
	return 0;
}
static int set_level(struct thermal_cooling_device *c, unsigned long v)
{

	int err;

	if (v >= ARRAY_SIZE(caps))
		return -EINVAL;
	err = dev_pm_qos_update_request(&req, caps[v]);
	if (err < 0)
		return err;
	WRITE_ONCE(state, v);
	return 0;
}
static const struct thermal_cooling_device_ops cool_ops = {
	.get_max_state = max_level,
	.get_cur_state = get_level,
	.set_cur_state = set_level,
};
static bool match_cluster(struct thermal_zone_device *tz, const struct thermal_trip *t,
			  struct thermal_cooling_device *c, struct cooling_spec *spec)
{

	int i;

	if (c != cool)
		return false;
	for (i = 0; i < ARRAY_SIZE(trips); i++)
		if (t->temperature == trips[i].temperature) {
			spec->lower = spec->upper = i + 1;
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
	if (!IS_ERR_OR_NULL(cool))
		thermal_cooling_device_unregister(cool);
	if (dev_pm_qos_request_active(&req))
		dev_pm_qos_remove_request(&req);
	if (gpu)
		put_device(gpu);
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
	release_mem_region(0x1100b000, 0x100);
}
static int __init start(void)
{
	int t, err = -ENODEV;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x1100b000, 0x100, "cannon-gpu-lvts"))
		return -EBUSY;
	gpu = bus_find_device_by_name(&platform_bus_type, NULL, "13000000.gpu");
	if (!gpu)
		goto fail;
	infra = ioremap(0x10001000, 4096);
	lv = ioremap(0x1100b000, 0x100);
	if (!infra || !lv || (readl(infra + 0x90) & BIT(10)))
		goto fail;
	err = configure(0);
	if (err)
		goto fail;
	msleep(60);
	err = hottest(0, &t);
	if (err)
		goto fail;
	pr_info("cannon-gpu: LVTS3-0 %d mC\n", t);
	err = dev_pm_qos_add_request(gpu, &req, DEV_PM_QOS_MAX_FREQUENCY, caps[0]);
	if (err < 0)
		goto fail;
	cool = thermal_cooling_device_register("cannon-mali", NULL, &cool_ops);
	if (IS_ERR(cool)) {
		err = PTR_ERR(cool);
		goto fail;
	}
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
module_init(start);
module_exit(cleanup);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon GPU LVTS3-0 passive cooling for Panfrost devfreq");
