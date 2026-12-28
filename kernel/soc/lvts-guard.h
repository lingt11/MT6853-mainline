// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 LVTS. Use a separate QoS vote so recovery never cancels a
 * governor's throttle. Do not report a synthetic temperature to userspace.
 */
#include <linux/pm_qos.h>
#include <linux/workqueue.h>

struct lvts_guard {
	struct delayed_work work;
	unsigned long since;
	bool missing, limited, initialized;
	unsigned int good;
	int index;
};
static struct lvts_guard guards[ARRAY_SIZE(n)];

static void guard_work(struct work_struct *work)
{
	struct lvts_guard *g = container_of(to_delayed_work(work),
					   struct lvts_guard, work);
	bool limit = READ_ONCE(g->limited);

	if (sensor_limit(g->index, limit) < 0)
		mod_delayed_work(system_dfl_wq, &g->work, HZ);
}

static int hottest(int i, int *temp)
{
	int j, peak = INT_MIN;
	void __iomem *a = lv + 0x100 * i;
	bool missing = false;

	if (readl(infra + 0x90) & BIT(10))
		return -EAGAIN;
	for (j = 0; j < n[i]; j++) {
		u32 v = readl(a + 0x90 + 4 * j);
		int t = 280460 + ((-250460LL * (v & 0xffff)) >> 14);

		if (!(v & BIT(16)) || t < -40000 || t > 150000) {
			missing = true;
			continue;
		}
		peak = max(peak, t);
	}
	/* An unreadable peer must never hide a real over-temperature. */
	if (missing && peak < 75000)
		return -EAGAIN;
	*temp = peak;
	return missing ? 1 : 0;
}

/* The thermal core serializes get_temp per zone. */
static int get_temp(struct thermal_zone_device *tz, int *temp)
{
	int i = *(int *)thermal_zone_device_priv(tz);
	struct lvts_guard *g = &guards[i];
	int ret = hottest(i, temp);

	if (ret) {
		g->good = 0;
		if (!g->missing) {
			g->missing = true;
			g->since = jiffies;
		}
		if (!g->limited && time_after_eq(jiffies, g->since + HZ)) {
			WRITE_ONCE(g->limited, true);
			mod_delayed_work(system_dfl_wq, &g->work, 0);
			pr_warn_ratelimited("cannon-lvts: %s incomplete, limiting frequency\n",
					    thermal_zone_device_type(tz));
		}
	} else {
		g->missing = false;
		if (g->limited && ++g->good >= 3) {
			WRITE_ONCE(g->limited, false);
			mod_delayed_work(system_dfl_wq, &g->work, 0);
		}
	}
	return ret < 0 ? ret : 0;
}

static void guard_start(int i, int *temp)
{
	struct lvts_guard *g = &guards[i];

	g->index = i;
	INIT_DELAYED_WORK(&g->work, guard_work);
	g->initialized = true;
	for (int retry = 0; retry < 10; retry++) {
		if (!hottest(i, temp))
			return;
		msleep(10);
	}
	/* Keep polling even if the sensor is not ready at registration. */
	*temp = THERMAL_TEMP_INVALID;
}
