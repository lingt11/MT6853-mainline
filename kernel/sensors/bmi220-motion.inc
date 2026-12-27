// SPDX-License-Identifier: GPL-2.0-only
/* BMI220 image fba20351: feature page 2 starts 05 e0 aa 38 05 e0 90 30.
 * The SCP sets bit 15 of the first threshold word for any-motion.
 * Keep both output selectors intact. No physical interrupt pin is driven.
 */
static const struct bmi270_feature_reg *feature_address(struct bmi270_data *d,
						       enum bmi270_feature_reg_id id)
{
	static const struct bmi270_feature_reg motion[] = {
		[BMI270_ANYMO1_REG] = { 2, 0x30 },
		[BMI270_ANYMO2_REG] = { 2, 0x32 },
		[BMI270_NOMO1_REG] = { 2, 0x34 },
		[BMI270_NOMO2_REG] = { 2, 0x36 },
	};

	if (d->chip_info->chip_id == 0x26 && id < ARRAY_SIZE(motion))
		return &motion[id];
	return &bmi270_feature_regs[id];
}
