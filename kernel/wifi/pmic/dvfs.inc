// SPDX-License-Identifier: GPL-2.0-only
/* MT6359P selectors are 6.25 mV apart. Read actual DA voltage, write ELR.
 * Only voltage is delegated: firmware and MFG genpd retain enable control.
 */
struct dvfs_supply {
	struct regulator_desc desc;
	struct regulator_init_data init;
	struct regulator_consumer_supply consumer;
	u16 da;
	u8 shift;
	int min_uv, max_uv;
};

static int dvfs_get_sel(struct regulator_dev *rdev)
{
	struct dvfs_supply *s = rdev_get_drvdata(rdev);
	unsigned int raw;
	int ret = regmap_read(pmic_map, s->da, &raw);

	if (ret)
		return ret;
	raw = (raw >> s->shift) & 127;
	/* A gated MFG rail has no DA sample. Regulator reports the
	 * programmed selector while disabled, with state shown separately.
	 */
	if (!raw && s->desc.enable_reg &&
	    regulator_is_enabled_regmap(rdev) == 0)
		return regulator_get_voltage_sel_regmap(rdev);
	return raw;
}

static int dvfs_set_sel(struct regulator_dev *rdev, unsigned int sel)
{
	struct dvfs_supply *s = rdev_get_drvdata(rdev);
	unsigned int raw;
	int uv = regulator_list_voltage_linear(rdev, sel);
	int ret;

	if (uv < s->min_uv || uv > s->max_uv)
		return -ERANGE;
	ret = regmap_update_bits(pmic_map, s->desc.vsel_reg, 127, sel);
	if (ret)
		return ret;
	ret = regmap_read(pmic_map, s->desc.vsel_reg, &raw);
	if (ret)
		return ret;
	return (raw & 127) == sel ? 0 : -EIO;
}

static const struct regulator_ops dvfs_ops = {
	.is_enabled = regulator_is_enabled_regmap,
	.get_voltage_sel = dvfs_get_sel,
	.set_voltage_sel = dvfs_set_sel,
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
};

#define DVFS_RAIL(label, elr, monitor, en, offset, floor_uv, ceiling_uv) \
	{ .desc = { .name = label, .ops = &dvfs_ops, .owner = THIS_MODULE, \
		    .enable_reg = en, .enable_mask = BIT(0), \
		    .type = REGULATOR_VOLTAGE, .vsel_reg = elr, .vsel_mask = 127, \
		    .min_uV = (offset) ? 500000 : 400000, .uV_step = 6250, \
		    .n_voltages = 128 }, .da = monitor, .shift = offset, \
	  .min_uv = floor_uv, .max_uv = ceiling_uv }

static struct dvfs_supply dvfs[] = {
	DVFS_RAIL("cannon-vproc2", 0x17b2, 0x17a6, PMIC_DA_VPROC2_EN_ADDR, 0, 600000, 1000000),
	DVFS_RAIL("cannon-vsram-proc2", 0x1b46, 0x1eb0, PMIC_DA_VSRAM_PROC2_B_EN_ADDR, 8, 750000, 1000000),
	DVFS_RAIL("cannon-vgpu11", 0x15b4, 0x15a6, PMIC_DA_VGPU11_EN_ADDR, 0, 600000, 1000000),
	DVFS_RAIL("cannon-vsram-proc1", 0x1b44, 0x1e90, PMIC_DA_VSRAM_PROC1_B_EN_ADDR, 8, 750000, 1000000),
	DVFS_RAIL("cannon-vproc1", 0x172e, 0x1726, PMIC_DA_VPROC1_EN_ADDR, 0, 625000, 800000),
	DVFS_RAIL("cannon-vsram-md", 0x1b4a, 0x1f36, PMIC_DA_VSRAM_MD_B_EN_ADDR, 8, 750000, 800000),
};
#undef DVFS_RAIL

static int register_dvfs(void)
{
	for (int i = 0; i < ARRAY_SIZE(dvfs); i++) {
		struct dvfs_supply *s = &dvfs[i];
		struct regulator_config cfg = {
			.dev = parent, .driver_data = s, .init_data = &s->init,
			.regmap = pmic_map,
		};
		struct regulator_dev *r;

		s->desc.id = ARRAY_SIZE(rails) + i;
		s->consumer.supply = s->desc.name;
		s->init.consumer_supplies = &s->consumer;
		s->init.num_consumer_supplies = 1;
		s->init.constraints.min_uV = s->min_uv;
		s->init.constraints.max_uV = s->max_uv;
		s->init.constraints.valid_ops_mask = REGULATOR_CHANGE_VOLTAGE;
		r = devm_regulator_register(parent, &s->desc, &cfg);
		if (IS_ERR(r))
			return PTR_ERR(r);
	}
	return 0;
}
