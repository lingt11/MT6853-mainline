// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/arm-smccc.h>
#include <linux/of_reserved_mem.h>
#include <memory/mediatek/emi.h>

static u32 emi_read(u32 type, u32 id, u32 group)
{
	struct arm_smccc_res res;

	arm_smccc_smc(0xc200050b, MTK_EMIMPU_READ, type, id, group, 0, 0, 0, &res);
	if (id == 31)
		pr_info("cannon-emi: type=%u group=%u result=%lx,%lx,%lx,%lx\n",
			type, group, res.a0, res.a1, res.a2, res.a3);
	return res.a0;
}

static int __init cannon_start(void)
{
	static const u32 ids[] = {18, 26, 27, 31};
	int i;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(ids); ++i) {
		u32 id = ids[i];
		u32 sa = emi_read(MTK_EMIMPU_READ_SA, id, 0);
		u32 ea = emi_read(MTK_EMIMPU_READ_EA, id, 0);
		u32 lo = emi_read(MTK_EMIMPU_READ_APC, id, 0);
		u32 hi = emi_read(MTK_EMIMPU_READ_APC, id, 1);

		pr_info("cannon-emi: R%u SA=%08x EA=%08x APC=%08x,%08x\n",
			id, sa, ea, lo, hi);
		if (sa == U32_MAX)
			return -EOPNOTSUPP;
	}
	return 0;
}
static void __exit cannon_stop(void) {}
module_init(cannon_start);
module_exit(cannon_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon EMI region diagnostics");
