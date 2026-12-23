/* SPDX-License-Identifier: GPL-2.0-only */
/* Stock MT6853 multimedia OPPs. The Cannon test image uses MT8192 clock
 * IDs and a fixed VCORE supply. Change only the idle VDEC mux, never a PLL.
 */
#include <linux/clk.h>
#include <dt-bindings/clock/mt8192-clk.h>
#include <linux/mfd/mt6359p/registers.h>

extern int cannon_pmic_read16(u16 reg);
static unsigned int vcore_uv, dec_rate;
static bool stock_clock, uhd_clock;
module_param(uhd_clock, bool, 0400);
module_param(stock_clock, bool, 0400);
module_param(vcore_uv, uint, 0444);
module_param(dec_rate, uint, 0444);

static struct clk *dec_mux, *dec_original, *dec_target;
#define DEC_OPP1_MIN_UV 687500U /* includes vendor high-voltage bin */
#define DEC_OPP1_HZ 416000000UL
#define DEC_OPP0_HZ 546000000UL
static unsigned int required_uv = DEC_OPP1_MIN_UV;
static unsigned long requested_hz = DEC_OPP1_HZ;

/* Same MT6853 DVFSRC_RSRV4 voltage mode as helio-dvfsrc-opp-mt6853.c.
 * Ignore all optional reductions for binning and aging. No voltage changes.
 */
static int select_uhd_clock(void)
{
	void __iomem *reg;
	u32 mode;

	if (!uhd_clock)
		return 0;
	if (width * height <= 1920U * 1080 || !stock_clock)
		return -EINVAL;
	reg = ioremap(0x10012610, sizeof(u32));
	if (!reg)
		return -ENOMEM;
	mode = readl(reg) & 3;
	iounmap(reg);
	if (mode == 2)
		return -EINVAL;
	required_uv = mode == 1 ? 762500 : 725000;
	requested_hz = DEC_OPP0_HZ;
	return 0;
}

static unsigned int read_core_uv(void)
{
	int (*read16)(u16) = symbol_get(cannon_pmic_read16);
	int value;

	if (!read16)
		return 0;
	value = read16(MT6359P_HWCID);
	if (value == MT6359P_CHIP_VER)
		value = read16(0x1526); /* DA_VCORE_VOSEL */
	else
		value = -ENODEV;
	symbol_put(cannon_pmic_read16);
	return value < 0 ? 0 : 506250 + (value & 0x7f) * 6250;
}

static void dec_clock_restore(void)
{
	if (dec_original && clk_is_match(clk_get_parent(dec_mux), dec_target)) {
		if (clk_set_parent(dec_mux, dec_original) ||
		    !clk_is_match(clk_get_parent(dec_mux), dec_original))
			pr_err("cannon-vcu: failed to restore decoder clock\n");
	}
	if (!IS_ERR_OR_NULL(dec_target))
		clk_put(dec_target);
	if (!IS_ERR_OR_NULL(dec_mux))
		clk_put(dec_mux);
	dec_mux = dec_target = dec_original = NULL;
}

static int dec_clock_prepare(struct device *larb)
{
	struct of_phandle_args spec;
	int ret;

	if (!stock_clock)
		return 0;
	ret = select_uhd_clock();
	if (ret)
		return ret;
	if (vcore_uv < required_uv || !pm_runtime_suspended(larb))
		return -EAGAIN;
	ret = of_parse_phandle_with_args(larb->of_node, "clocks",
					 "#clock-cells", 0, &spec);
	if (ret)
		return ret;
	if (spec.args_count != 1 || spec.args[0] != CLK_TOP_VDEC_SEL ||
	    !of_device_is_compatible(spec.np, "mediatek,mt8192-topckgen")) {
		of_node_put(spec.np);
		return -ENODEV;
	}
	dec_mux = of_clk_get_from_provider(&spec);
	spec.args[0] = uhd_clock ? CLK_TOP_MAINPLL_D4 : CLK_TOP_UNIVPLL_D6;
	dec_target = of_clk_get_from_provider(&spec);
	of_node_put(spec.np);
	if (IS_ERR(dec_mux) || IS_ERR(dec_target))
		return -ENODEV;
	if (clk_get_rate(dec_mux) != 218400000 ||
	    clk_get_rate(dec_target) != requested_hz)
		return -EINVAL;
	dec_original = clk_get_parent(dec_mux);
	if (IS_ERR_OR_NULL(dec_original)) {
		dec_original = NULL;
		return -ENODEV;
	}
	ret = clk_set_parent(dec_mux, dec_target);
	if (ret)
		return ret;
	dec_rate = clk_get_rate(dec_mux);
	return dec_rate == requested_hz ? 0 : -EIO;
}

static bool dec_clock_ready(void)
{
	if (!stock_clock)
		return true;
	vcore_uv = read_core_uv();
	return vcore_uv >= required_uv && clk_get_rate(dec_mux) == requested_hz;
}
