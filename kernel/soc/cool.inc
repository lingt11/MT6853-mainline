/* Passive cooling for the two MT6853 policies. All caps in kHz. */
#include <linux/cpufreq.h>
#include <linux/pm_qos.h>
struct cluster_limit {
	unsigned int cpu;
	const char *name;
	int cap[4];
	struct cpufreq_policy *policy;
	struct freq_qos_request req;
	struct thermal_cooling_device *cdev;
	unsigned long state;
};
static struct cluster_limit limits[] = {
	{ 0, "cannon-cpu0", { FREQ_QOS_MAX_DEFAULT_VALUE, 1500000, 1048000, 500000 } },
	{ 6, "cannon-cpu6", { FREQ_QOS_MAX_DEFAULT_VALUE, 1837000, 1274000, 725000 } },
};
static const struct thermal_trip trips[] = {
	{ .temperature = 75000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 85000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 95000, .hysteresis = 5000, .type = THERMAL_TRIP_PASSIVE },
	{ .temperature = 120000, .type = THERMAL_TRIP_CRITICAL },
};
static int max_level(struct thermal_cooling_device *c, unsigned long *v)
{
	*v = ARRAY_SIZE(limits[0].cap) - 1;
	return 0;
}
static int get_level(struct thermal_cooling_device *c, unsigned long *v)
{
	struct cluster_limit *l = c->devdata;

	*v = READ_ONCE(l->state);
	return 0;
}
static int set_level(struct thermal_cooling_device *c, unsigned long v)
{
	struct cluster_limit *l = c->devdata;
	int err;

	if (v >= ARRAY_SIZE(l->cap))
		return -EINVAL;
	err = freq_qos_update_request(&l->req, l->cap[v]);
	if (err < 0)
		return err;
	WRITE_ONCE(l->state, v);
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
	int idx = *(int *)thermal_zone_device_priv(tz);
	int i;

	if (c->devdata != &limits[idx] || c->ops != &cool_ops)
		return false;
	for (i = 0; i < ARRAY_SIZE(limits[0].cap) - 1; i++)
		if (t->temperature == trips[i].temperature) {
			spec->lower = spec->upper = i + 1;
			return true;
		}
	return false;
}
static int register_limit(int idx)
{
	struct cluster_limit *l = &limits[idx];
	struct cpufreq_frequency_table *e;
	int i, err;

	l->policy = cpufreq_cpu_get(l->cpu);
	if (!l->policy || !l->policy->freq_table)
		return -ENODEV;
	for (i = 1; i < ARRAY_SIZE(l->cap); i++) {
		bool found = false;

		cpufreq_for_each_valid_entry(e, l->policy->freq_table)
			if (e->frequency == l->cap[i])
				found = true;
		if (!found)
			return -EINVAL;
	}
	err = freq_qos_add_request(&l->policy->constraints, &l->req, FREQ_QOS_MAX, l->cap[0]);
	if (err < 0)
		return err;
	l->cdev = thermal_cooling_device_register(l->name, l, &cool_ops);
	return PTR_ERR_OR_ZERO(l->cdev);
}
static void release_limits(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(limits); i++) {
		struct cluster_limit *l = &limits[i];

		if (!IS_ERR_OR_NULL(l->cdev))
			thermal_cooling_device_unregister(l->cdev);
		if (freq_qos_request_active(&l->req))
			freq_qos_remove_request(&l->req);
		if (l->policy)
			cpufreq_cpu_put(l->policy);
	}
}
