/* SPDX-License-Identifier: GPL-2.0-only */
/* SWINF2 is also used by multi-register fuel-gauge and regulator
 * transactions. Share their mutex with regmap, including update_bits.
 */
#include <linux/regmap.h>
static struct regmap *pmic_map;
static int write_conn(u16 addr, u16 data);

static void map_lock(void *arg)
{
	mutex_lock(&lock);
}
static void map_unlock(void *arg)
{
	mutex_unlock(&lock);
}
static int map_read(void *arg, unsigned int reg, unsigned int *val)
{
	int ret = rd(reg);

	if (ret < 0)
		return ret;
	*val = ret;
	return 0;
}
static int map_write(void *arg, unsigned int reg, unsigned int val)
{
	return write_conn(reg, val);
}
/* Never let a debug register dump consume status or issue a bus sweep. */
static bool pmic_precious(struct device *dev, unsigned int reg)
{
	return true;
}

struct regmap *cannon_pmic_regmap(void);
struct regmap *cannon_pmic_regmap(void)
{
	return pmic_map;
}
EXPORT_SYMBOL_GPL(cannon_pmic_regmap);

static const struct regmap_config pmic_cfg = {
	.reg_bits = 16, .val_bits = 16, .max_register = 0xffff,
	.cache_type = REGCACHE_NONE, .precious_reg = pmic_precious,
	.lock = map_lock, .unlock = map_unlock,
	.reg_read = map_read, .reg_write = map_write,
};
