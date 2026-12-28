/* SPDX-License-Identifier: GPL-2.0-only */
/* Cannon routes the GPU to VPROC1 and VSRAM_MD on the MT6359P.
 * The CPU clusters instead use VPROC2 and VGPU11.
 */
#define VPROC1_EN	0x1708
#define VPROC1_MON	0x1728
#define VSRAM_MD_EN	0x1f2e
#define VSRAM_MD_MON	0x1f32
#define MFGPLL_PWR	0x274

static struct clk *mfgpll;
static bool pll_released, rails_off, idle_fault, stopping;
static unsigned long idle_cycles;
static DEFINE_MUTEX(resources_lock);
module_param(pll_released, bool, 0444);
module_param(rails_off, bool, 0444);
module_param(idle_fault, bool, 0444);
module_param(idle_cycles, ulong, 0444);

static int rail_set(u16 reg, u16 mon, bool on)
{
	int val = pmic_read16(reg);

	if (val < 0)
		return val;
	if (!!(val & 1) != on &&
	    pmic_write16(reg, (val & ~1) | on))
		return -EIO;
	if (on)
		usleep_range(250, 320);
	return read_poll_timeout(pmic_read16, val, val >= 0 && (val & 1) == on,
				 25, 3000, false, mon);
}

/* Status and target must agree before removing power. Never turn off
 * VSRAM until the GPU buck has acknowledged shutdown.
 */
static bool low_opp(void)
{
	int v = pmic_read16(VPROC1_DBG0);
	int s = pmic_read16(VSRAM_MD_VOSEL1);

	return v >= 0 && s >= 0 && (v & 127) == 36 &&
		((s >> 8) & 127) == 40 &&
		pmic_read16(VPROC1_ELR0) == 36 &&
		pmic_read16(VSRAM_MD_ELR) == 40;
}

static bool rails_touched;

/* Called with resources_lock held. Do not nest the CCF prepare lock
 * inside gpu_clk_lock, since set_rate takes these in the other order.
 */
static int restore_resources(void)
{
	int ret;

	if (rails_touched) {
		ret = rail_set(VSRAM_MD_EN, VSRAM_MD_MON, true);
		if (!ret)
			ret = rail_set(VPROC1_EN, VPROC1_MON, true);
		if (ret || !low_opp())
			return ret ?: -EIO;
		rails_touched = false;
		WRITE_ONCE(rails_off, false);
	}
	if (pll_released) {
		ret = clk_prepare_enable(mfgpll);
		if (ret)
			return ret;
		WRITE_ONCE(pll_released, false);
	}
	if (parked) {
		u32 mux;

		if (!(readl(apmixed + MFGPLL_CON0) & 1) ||
		    (readl(apmixed + MFGPLL_PWR) & 3) != 1 ||
		    mfg_read_hz() != 390000000)
			return -EIO;
		writel(TOP_MFG_PLL_SEL, topckg + TOP_CLK_CFG_4_SET);
		if (readl_poll_timeout(topckg + TOP_CLK_CFG_4, mux,
				       mux & TOP_MFG_PLL_SEL, 5, 1000))
			return -ETIMEDOUT;
		mutex_lock(&gpu_clk_lock);
		parked = false;
		mutex_unlock(&gpu_clk_lock);
	}
	return 0;
}

static void park_resources(struct work_struct *work)
{
	u32 v;
	int ret;

	mutex_lock(&resources_lock);
	if (stopping || idle_fault || parked || !READ_ONCE(pd_off))
		goto out;

	mutex_lock(&gpu_clk_lock);
	if (((readl(spm + SPM_PWR_STATUS) | readl(spm + SPM_PWR_STATUS_2ND)) & 0xbc) ||
	    (readl(fhctl + FH_HP_EN) & BIT(MFG_FH_ID)) ||
	    mfg_read_hz() != 390000000 || !(readl(apmixed + MFGPLL_CON0) & 1)) {
		mutex_unlock(&gpu_clk_lock);
		goto out;
	}
	parked = true;
	mutex_unlock(&gpu_clk_lock);
	writel(TOP_MFG_PLL_SEL, topckg + TOP_CLK_CFG_4_CLR);
	if (readl_poll_timeout(topckg + TOP_CLK_CFG_4, v, !(v & TOP_MFG_PLL_SEL),
			       5, 1000))
		goto fail;
	clk_disable_unprepare(mfgpll);
	WRITE_ONCE(pll_released, true);
	/* A shared PLL or a different PMIC setup only permits clock release. */
	if ((readl(apmixed + MFGPLL_CON0) & 1) ||
	    (readl(apmixed + MFGPLL_PWR) & 3) != 2 ||
	    pmic_read16(8) != 0x5930 || pmic_read16(VPROC1_EN) != 1 ||
	    pmic_read16(VSRAM_MD_EN) != 1 || !low_opp())
		goto out;
	rails_touched = true;
	ret = rail_set(VPROC1_EN, VPROC1_MON, false);
	if (!ret)
		ret = rail_set(VSRAM_MD_EN, VSRAM_MD_MON, false);
	if (ret)
		goto fail;
	WRITE_ONCE(rails_off, true);
	WRITE_ONCE(idle_cycles, idle_cycles + 1);
	goto out;
fail:
	WRITE_ONCE(idle_fault, true);
	ret = restore_resources();
	pr_err("cannon-mfg: disabling deep idle, restore=%d\n", ret);
out:
	mutex_unlock(&resources_lock);
}
static DECLARE_DELAYED_WORK(park_work, park_resources);

static int wake_resources(void)
{
	int ret;

	cancel_delayed_work_sync(&park_work);
	mutex_lock(&resources_lock);
	ret = restore_resources();
	if (ret) {
		/* Each completed step clears its own flag. Retry only unfinished
		 * steps, without taking a second reference on a restored PLL. */
		usleep_range(500, 1000);
		ret = restore_resources();
	}
	if (ret) {
		WRITE_ONCE(idle_fault, true);
		pr_err("cannon-mfg: GPU supplies or PLL not ready: %d\n", ret);
	}
	mutex_unlock(&resources_lock);
	return ret;
}

static int mfg_shutdown(struct notifier_block *nb, unsigned long event, void *data)
{
	mutex_lock(&resources_lock);
	stopping = true;
	mutex_unlock(&resources_lock);
	wake_resources();
	return NOTIFY_DONE;
}
static struct notifier_block mfg_nb = { .notifier_call = mfg_shutdown };

static void init_resources(void)
{
	struct of_phandle_args args = {
		.args_count = 1,
		.args = { CLK_APMIXED_MFGPLL },
	};
	struct clk *pll;

	args.np = of_find_compatible_node(NULL, NULL, "mediatek,mt8192-apmixedsys");
	if (!args.np)
		return;
	pll = of_clk_get_from_provider(&args);
	of_node_put(args.np);
	if (IS_ERR(pll))
		return;
	if (register_reboot_notifier(&mfg_nb)) {
		clk_put(pll);
		return;
	}
	if (clk_prepare_enable(pll)) {
		unregister_reboot_notifier(&mfg_nb);
		clk_put(pll);
		return;
	}
	WRITE_ONCE(mfgpll, pll);
}
