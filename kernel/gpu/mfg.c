// SPDX-License-Identifier: GPL-2.0-only
/*
 * Cannon (MT6853) GPU bring-up: MFG power domain, MFGPLL clock with OPP
 * rates/voltages, and Panfrost platform-device enablement.
 *
 * Hardware facts (vendor mt6853 gpufreq/scpsys):
 *  - GPU clock: MFGPLL (APMIXED 0x1000c000 + 0x268/0x26c), all GPU OPPs use
 *    POSDIV_POWER_4 (CON1 bits 27:24 = 2). Clock mux TOP_MUX_MFG bit 18 of
 *    TOPCKGEN CLK_CFG_4 (0x10000000+0x50), SET 0x54, CLR 0x58.
 *  - GPU voltage: VPROC1 buck (ELR0 0x172e, DBG0 0x1726) and VSRAM_MD LDO
 *    (ELR 0x1b4a, VOSEL1 0x1f36 shift 8), both 6250 uV steps starting at
 *    400 mV / 500 mV.
 *  - GPU power domains: SPM 0x10006000 PWR_CON 0x308 + 4*id for ids
 *    0,1,2,3,5 (MFG0/1/2/3/5), PWR_STATUS 0x16c / 0x170 bit(id+2).
 *  - MFGCFG 0x13fbf000: BG3D gate (status bit0, set 0x4, clr 0x8) and
 *    external CG registers 0x20/0x24/0xb0/0xb4; bus idle poll at
 *    0xb4/0x170/0x178.
 *  - FHCTL 0x1000ce00, MFGPLL is PLL id 6. Frequency changes use the FHCTL
 *    DVFS hopping sequence; posdiv is switched to 4 once at init while the
 *    GPU clock mux is parked on the reference clock.
 */
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/reboot.h>
#include <linux/workqueue.h>
#include <dt-bindings/clock/mt8192-clk.h>
#include <linux/clk-provider.h>
#include <linux/regulator/consumer.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mutex.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/platform_device.h>

#define APMIXED_BASE		0x1000c000
#define MFGPLL_CON0		0x268
#define MFGPLL_CON1		0x26c
#define TOPCKGEN_BASE		0x10000000
#define TOP_CLK_CFG_4		0x50
#define TOP_CLK_CFG_4_SET	0x54
#define TOP_CLK_CFG_4_CLR	0x58
#define TOP_MFG_PLL_SEL		BIT(18)
#define SPM_BASE		0x10006000
#define SPM_PWR_STATUS		0x16c
#define SPM_PWR_STATUS_2ND	0x170
#define SPM_PWR_CON(id)		(0x308 + 4 * (id))
#define MFGCFG_BASE		0x13fbf000
extern struct mutex cannon_fhctl_lock;

#define FHCTL_BASE		0x1000ce00
#define FH_BASE_STEP		0x14
#define FH_CFG(id)		(0x3c + FH_BASE_STEP * (id))
#define FH_UPDNLMT(id)		(0x40 + FH_BASE_STEP * (id))
#define FH_DDS(id)		(0x44 + FH_BASE_STEP * (id))
#define FH_DVFS(id)		(0x48 + FH_BASE_STEP * (id))
#define FH_MON(id)		(0x4c + FH_BASE_STEP * (id))
#define FH_HP_EN		0x00
#define FH_CLK_CON		0x08
#define FH_RST_CON		0x0c
#define FH_SLOPE0		0x10
#define FH_SFSTRX_EN		BIT(2)
#define FH_FHCTLX_EN		BIT(0)
#define FH_PLL_DVFS_TRI		BIT(31)
#define FH_PLL_TGL_ORG		BIT(31)
#define FH_DDS_MASK		0x3fffff
#define MFG_FH_ID		6

#define VPROC_BASE		40000
#define VPROC_STEP		625
#define VSRAM_BASE		50000
#define VSRAM_STEP		625
#define MAX_VPROC_VOLT		100000
#define MAX_VSRAM_VOLT		100000
#define VPROC1_ELR0		0x172e
#define VPROC1_DBG0		0x1726
#define VSRAM_MD_ELR		0x1b4a
#define VSRAM_MD_VOSEL1		0x1f36

struct cannon_gpu_opp {
	u32 khz;
	u32 vgpu;	/* 10 uV */
	u32 vsram;	/* 10 uV */
};

/* Vendor g_opp_table_segment_3 (conservative voltages across segments). */
static const struct cannon_gpu_opp gpu_opps[] = {
	{ 950000, 80000, 80000 }, { 941000, 79375, 79375 },
	{ 932000, 78750, 78750 }, { 923000, 78125, 78125 },
	{ 915000, 77500, 77500 }, { 906000, 76875, 76875 },
	{ 897000, 76250, 76250 }, { 888000, 75625, 75625 },
	{ 880000, 75000, 75000 }, { 865000, 74375, 75000 },
	{ 850000, 73750, 75000 }, { 835000, 73125, 75000 },
	{ 820000, 72500, 75000 }, { 805000, 71875, 75000 },
	{ 790000, 71250, 75000 }, { 775000, 70625, 75000 },
	{ 760000, 70000, 75000 }, { 745000, 69375, 75000 },
	{ 730000, 68750, 75000 }, { 715000, 68125, 75000 },
	{ 700000, 67500, 75000 }, { 685000, 66875, 75000 },
	{ 670000, 66250, 75000 }, { 655000, 65625, 75000 },
	{ 640000, 65000, 75000 }, { 619000, 65000, 75000 },
	{ 598000, 65000, 75000 }, { 577000, 64375, 75000 },
	{ 556000, 64375, 75000 }, { 535000, 64375, 75000 },
	{ 515000, 63750, 75000 }, { 494000, 63750, 75000 },
	{ 473000, 63750, 75000 }, { 452000, 63125, 75000 },
	{ 431000, 63125, 75000 }, { 410000, 63125, 75000 },
	{ 390000, 62500, 75000 },
};

#define NUM_GPU_OPP ARRAY_SIZE(gpu_opps)

static DEFINE_MUTEX(gpu_clk_lock);
static bool parked;
static void __iomem *apmixed, *topckg, *spm, *mfgcfg, *fhctl, *infra, *aux10215;
static struct clk_hw mfg_clk_hw;
static struct generic_pm_domain mfg_pd;
static bool pd_off = true;
static unsigned long power_downs, power_ups, power_errors;
module_param(power_downs, ulong, 0444);
module_param(power_ups, ulong, 0444);
module_param(power_errors, ulong, 0444);
module_param(pd_off, bool, 0644);

extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 addr, u16 data);
static int (*pmic_read16)(u16 reg);
static int (*pmic_write16)(u16 addr, u16 data);

static int opp_index_by_khz(u32 khz)
{
	unsigned int i, best = 0;
	unsigned int best_diff = UINT_MAX;

	for (i = 0; i < NUM_GPU_OPP; i++) {
		unsigned int diff = khz > gpu_opps[i].khz ?
			khz - gpu_opps[i].khz : gpu_opps[i].khz - khz;

		if (diff < best_diff) {
			best_diff = diff;
			best = i;
		}
	}
	return best;
}

static int opp_index_by_hz(unsigned long hz)
{
	return opp_index_by_khz((u32)(hz / 1000));
}

static u32 mfg_dds(u32 khz)
{
	u64 v = ((u64)(khz / 100) * 4) << 14;

	return (u32)(((v / 26) + 5) / 10);
}

static unsigned long mfg_read_hz(void)
{
	u32 con1 = readl(apmixed + MFGPLL_CON1);
	u32 dds = con1 & FH_DDS_MASK;
	u32 pd = (con1 >> 24) & 7;
	u64 freq = ((u64)(dds * 10 + 5) * 26) >> 14;

	freq = freq / (1u << pd) * 100;
	return (unsigned long)gpu_opps[opp_index_by_khz((u32)freq)].khz * 1000;
}

static int mfg_fh_hop(u32 dds)
{
	int i;
	unsigned long flags;
	u32 mon = 0;

	mutex_lock(&cannon_fhctl_lock);
	local_irq_save(flags);
	writel((readl(apmixed + MFGPLL_CON1) & FH_DDS_MASK) | FH_PLL_TGL_ORG,
	       fhctl + FH_DDS(MFG_FH_ID));
	writel(readl(fhctl + FH_CFG(MFG_FH_ID)) | FH_SFSTRX_EN | FH_FHCTLX_EN,
	       fhctl + FH_CFG(MFG_FH_ID));
	writel(0x6003c97, fhctl + FH_SLOPE0);
	writel(readl(fhctl + FH_HP_EN) | BIT(MFG_FH_ID),
	       fhctl + FH_HP_EN);
	mb();
	writel(dds | FH_PLL_DVFS_TRI, fhctl + FH_DVFS(MFG_FH_ID));
	for (i = 0; i < 100; i++) {
		mon = readl(fhctl + FH_MON(MFG_FH_ID)) & FH_DDS_MASK;
		if (mon == dds)
			break;
		udelay(10);
	}
	/* A timeout can leave MON at zero or at an intermediate DDS.
	 * Hand back the unchanged PLL setting unless the hop completed.
	 */
	if (mon == dds)
		writel((readl(apmixed + MFGPLL_CON1) & ~FH_DDS_MASK) | dds | BIT(31),
		       apmixed + MFGPLL_CON1);
	writel(readl(fhctl + FH_HP_EN) & ~BIT(MFG_FH_ID),
	       fhctl + FH_HP_EN);
	mb();
	local_irq_restore(flags);
	mutex_unlock(&cannon_fhctl_lock);
	if (mon != dds) {
		pr_err("cannon-mfg: FHCTL hop timeout target %x mon %x\n",
		       dds, mon);
		return -ETIMEDOUT;
	}
	/* Require the exact PCW and divide-by-four before lowering voltage. */
	if ((readl(apmixed + MFGPLL_CON1) & (FH_DDS_MASK | GENMASK(26, 24))) !=
	    (dds | (2u << 24)))
		return -EIO;
	return 0;
}

static struct regulator *mfg_core, *mfg_sram;

static int mfg_vproc_write(u32 volt)
{
	return regulator_set_voltage(mfg_core, volt * 10, volt * 10);
}

static int mfg_vsram_write(u32 volt)
{
	return regulator_set_voltage(mfg_sram, volt * 10, volt * 10);
}

static u32 settle_us(bool rising, u32 delta)
{
	if (rising)
		return delta / 1250 + 9;
	return delta / 500 + 9;
}

static int mfg_set_volt(u32 vgpu, u32 vsram)
{
	int rv = pmic_read16(VPROC1_DBG0);
	int rs = pmic_read16(VSRAM_MD_VOSEL1);
	u32 cur_v, cur_s, delay = 0;

	if (rv < 0 || rs < 0)
		return -EIO;
	cur_v = VPROC_BASE + (rv & 0x7f) * VPROC_STEP;
	cur_s = VSRAM_BASE + ((rs >> 8) & 0x7f) * VSRAM_STEP;
	if (cur_v < 40000 || cur_v > 119375 || cur_s < 50000 || cur_s > 110000) {
		pr_err("cannon-mfg: PMIC readback out of range %u/%u\n",
		       cur_v, cur_s);
		return -ERANGE;
	}
	if (vgpu > cur_v) {
		if (mfg_vsram_write(vsram))
			return -EIO;
		if (mfg_vproc_write(vgpu))
			return -EIO;
		delay = max(settle_us(true, vsram > cur_s ? vsram - cur_s : 0),
			    settle_us(true, vgpu - cur_v));
	} else if (vgpu < cur_v) {
		if (mfg_vproc_write(vgpu))
			return -EIO;
		if (mfg_vsram_write(vsram))
			return -EIO;
		delay = max(settle_us(false, cur_s > vsram ? cur_s - vsram : 0),
			    settle_us(false, cur_v - vgpu));
	} else if (vsram != cur_s) {
		if (mfg_vsram_write(vsram))
			return -EIO;
		delay = settle_us(vsram > cur_s, vsram > cur_s ?
				  vsram - cur_s : cur_s - vsram);
	}
	if (delay)
		udelay(delay);

	/* Check the actual rails, not just the PMIC programming registers. */
	if (vgpu > cur_v || vsram > cur_s) {
		if (read_poll_timeout(pmic_read16, rv,
				      rv >= 0 && VPROC_BASE + (rv & 127) * VPROC_STEP >= vgpu,
				      10, 1000, false, VPROC1_DBG0) ||
		    read_poll_timeout(pmic_read16, rs,
				      rs >= 0 && VSRAM_BASE + ((rs >> 8) & 127) * VSRAM_STEP >= vsram,
				      10, 1000, false, VSRAM_MD_VOSEL1))
			return -EIO;
	}
	return 0;
}

static int mfg_clk_set_rate(struct clk_hw *hw, unsigned long rate,
			    unsigned long parent_rate)
{
	int idx = opp_index_by_hz(rate);
	const struct cannon_gpu_opp *o = &gpu_opps[idx];
	unsigned long cur_hz;
	int ret = 0;

	mutex_lock(&gpu_clk_lock);
	if (parked) {
		mutex_unlock(&gpu_clk_lock);
		return -EBUSY;
	}
	if ((readl(apmixed + MFGPLL_CON1) & GENMASK(26, 24)) != (2u << 24)) {
		mutex_unlock(&gpu_clk_lock);
		return -EIO;
	}
	cur_hz = mfg_read_hz();
	if (cur_hz < o->khz * 1000UL) {
		ret = mfg_set_volt(o->vgpu, o->vsram);
		if (!ret)
			ret = mfg_fh_hop(mfg_dds(o->khz));
	} else if (cur_hz > o->khz * 1000UL) {
		ret = mfg_fh_hop(mfg_dds(o->khz));
		if (!ret)
			ret = mfg_set_volt(o->vgpu, o->vsram);
	} else {
		ret = mfg_set_volt(o->vgpu, o->vsram);
	}
	mutex_unlock(&gpu_clk_lock);
	pr_debug("cannon-mfg: set_rate %lu -> %u kHz cur %lu ret %d\n",
		 rate, o->khz, cur_hz, ret);
	return ret;
}

static unsigned long mfg_clk_recalc_rate(struct clk_hw *hw,
					 unsigned long parent_rate)
{
	return mfg_read_hz();
}

static int mfg_clk_determine_rate(struct clk_hw *hw,
				  struct clk_rate_request *req)
{
	int idx = opp_index_by_hz(req->rate);

	req->rate = (unsigned long)gpu_opps[idx].khz * 1000UL;
	return 0;
}

static const struct clk_ops mfg_clk_ops = {
	.recalc_rate = mfg_clk_recalc_rate,
	.determine_rate = mfg_clk_determine_rate,
	.set_rate = mfg_clk_set_rate,
};

/* ---- MFG power domains ---- */

/* MT6853 MFG1 connects the shader islands to the system interconnect. */
static int mfg_protect(void)
{
	static const struct {
		u16 set, ack;
		u32 mask;
	} steps[] = {
		{ 0x2a8, 0x258, BIT(21) },
		{ 0x714, 0x724, BIT(5) | BIT(6) },
		{ 0x2a0, 0x228, BIT(21) | BIT(22) },
		{ 0x714, 0x724, BIT(7) },
	};
	u32 v;
	int i;

	writel(BIT(12), aux10215 + 0x4c);
	if (readl_poll_timeout(aux10215 + 0x4c, v, (v & 0x1800) == BIT(12),
			       5, 10000))
		return -ETIMEDOUT;
	for (i = 0; i < ARRAY_SIZE(steps); i++) {
		u32 mask = steps[i].mask;

		writel(mask, infra + steps[i].set);
		if (readl_poll_timeout(infra + steps[i].ack, v,
				       (v & mask) == mask, 5, 10000))
			return -ETIMEDOUT;
	}
	return 0;
}

static int mfg_domain_on(int id)
{
	void __iomem *r = spm + SPM_PWR_CON(id);
	u32 bit = BIT(id + 2), v;

	writel(readl(r) | BIT(2), r);
	writel(readl(r) | BIT(3), r);
	if (readl_poll_timeout(spm + SPM_PWR_STATUS, v, (v & bit) == bit,
			       10, 10000))
		return -ETIMEDOUT;
	if (readl_poll_timeout(spm + SPM_PWR_STATUS_2ND, v, (v & bit) == bit,
			       10, 10000))
		return -ETIMEDOUT;
	writel(readl(r) & ~BIT(4), r);
	writel(readl(r) & ~BIT(1), r);
	writel(readl(r) | BIT(0), r);
	writel(readl(r) & ~BIT(8), r);
	if (readl_poll_timeout(r, v, !(v & BIT(12)), 10, 10000))
		return -ETIMEDOUT;
	if (id == 1) {
		writel(0x1800, aux10215 + 0x4c);
		if (readl_poll_timeout(aux10215 + 0x4c, v,
				       (v & 0x1800) == 0x1800, 5, 10000))
			return -ETIMEDOUT;
		writel(0x600000, infra + 0x2a4);
		writel(0x80, infra + 0x718);
		writel(0x200000, infra + 0x2ac);
		writel(0x60, infra + 0x718);
		if (readl_poll_timeout(infra + 0x724, v, !(v & 0xe0), 10, 10000) ||
		    readl_poll_timeout(infra + 0x228, v, !(v & 0x600000),
				       10, 10000) ||
		    readl_poll_timeout(infra + 0x258, v, !(v & 0x200000),
				       10, 10000))
			return -ETIMEDOUT;
	}
	return 0;
}

static int mfg_domain_off(int id)
{
	void __iomem *r = spm + SPM_PWR_CON(id);
	u32 bit = BIT(id + 2), v;

	if (id == 1 && mfg_protect())
		return -ETIMEDOUT;
	writel(readl(r) | BIT(8), r);
	if (readl_poll_timeout(r, v, v & BIT(12), 5, 10000))
		return -ETIMEDOUT;
	writel(readl(r) | BIT(1), r);
	writel(readl(r) | BIT(4), r);
	writel(readl(r) & ~BIT(0), r);
	writel(readl(r) & ~BIT(2), r);
	writel(readl(r) & ~BIT(3), r);
	if (readl_poll_timeout(spm + SPM_PWR_STATUS, v, !(v & bit), 10, 10000) ||
	    readl_poll_timeout(spm + SPM_PWR_STATUS_2ND, v, !(v & bit),
			       10, 10000))
		return -ETIMEDOUT;
	return 0;
}

static void mfg_external_cg(void)
{
	u32 v;

	v = readl(mfgcfg + 0x20);
	v |= GENMASK(25, 22);
	writel(v, mfgcfg + 0x20);

	v = readl(mfgcfg + 0xb0);
	v &= ~(BIT(10) | BIT(9) | BIT(19) | BIT(8));
	writel(v, mfgcfg + 0xb0);

	v = readl(mfgcfg + 0xb4);
	v |= BIT(4);
	writel(v, mfgcfg + 0xb4);

	v = readl(mfgcfg + 0x24);
	v |= BIT(0);
	writel(v, mfgcfg + 0x24);
}

static int mfg_pd_power_on_raw(struct generic_pm_domain *pd)
{
	static const int ids[] = { 0, 1, 2, 3, 5 };
	u32 v;
	int i, ret;

	for (i = 0; i < ARRAY_SIZE(ids); i++) {
		ret = mfg_domain_on(ids[i]);
		if (ret) {
			pr_err("cannon-mfg: domain %d on failed %d\n",
			       ids[i], ret);
			return ret;
		}
	}
	writel(TOP_MFG_PLL_SEL, topckg + TOP_CLK_CFG_4_SET);
	if (readl_poll_timeout(topckg + TOP_CLK_CFG_4, v,
			       v & TOP_MFG_PLL_SEL, 10, 1000))
		return -ETIMEDOUT;
	mfg_external_cg();
	/* enable BG3D clock gate (set clr bit, status bit0 goes 0) */
	writel(1, mfgcfg + 8);
	if (readl_poll_timeout(mfgcfg, v, !(v & 1), 10, 1000))
		return -ETIMEDOUT;
	pr_debug("cannon-mfg: power on\n");
	return 0;
}

static int mfg_pd_power_off_raw(struct generic_pm_domain *pd)
{
	static const int ids[] = { 5, 3, 2, 1, 0 };
	u32 v;
	int i, ret;

	/* wait for the MFG bus to become idle */
	writel(1, mfgcfg + 0xb4);
	writel(3, mfgcfg + 0x170);
	if (readl_poll_timeout(mfgcfg + 0x178, v, (v & 4) == 4, 10, 10000)) {
		pr_err("cannon-mfg: bus not idle, canceling power off\n");
		return -EBUSY;
	}
	/* disable BG3D clock gate (set bit, status bit0 goes 1) */
	writel(1, mfgcfg + 4);
	if (readl_poll_timeout(mfgcfg, v, v & 1, 10, 1000)) {
		pr_err("cannon-mfg: BG3D gate off timeout\n");
		return -ETIMEDOUT;
	}
	for (i = 0; i < ARRAY_SIZE(ids); i++) {
		ret = mfg_domain_off(ids[i]);
		if (ret) {
			pr_err("cannon-mfg: domain %d off failed %d\n",
			       ids[i], ret);
			return ret;
		}
	}
	pr_debug("cannon-mfg: power off\n");
	return 0;
}

#include "idle.h"

static unsigned long domain_recoveries;
module_param(domain_recoveries, ulong, 0444);

static int mfg_pd_power_on(struct generic_pm_domain *pd)
{
	int ret = wake_resources();

	if (!ret) {
		ret = mfg_pd_power_on_raw(pd);
		/* No jobs have been handed to Panfrost yet. Complete the same
		 * idempotent ON sequence once, never reset an active domain. */
		if (ret == -ETIMEDOUT) {
			usleep_range(500, 1000);
			ret = mfg_pd_power_on_raw(pd);
			if (!ret)
				domain_recoveries++;
		}
	}

	if (!ret)
		WRITE_ONCE(power_ups, power_ups + 1);
	else
		WRITE_ONCE(power_errors, power_errors + 1);
	return ret;
}

static int mfg_pd_power_off(struct generic_pm_domain *pd)
{
	int ret, restore;

	if (!READ_ONCE(pd_off))
		return -EBUSY;

	ret = mfg_pd_power_off_raw(pd);
	if (!ret) {
		WRITE_ONCE(power_downs, power_downs + 1);
		if (READ_ONCE(mfgpll))
			mod_delayed_work(system_dfl_wq, &park_work, HZ);
		return 0;
	}

	/* genpd keeps the domain active after a failed power-off. */
	WRITE_ONCE(power_errors, power_errors + 1);
	if (ret == -EBUSY) {
		mfg_external_cg();
		return ret;
	}
	restore = mfg_pd_power_on_raw(pd);
	if (!restore && !READ_ONCE(idle_fault) && power_errors == 1) {
		domain_recoveries++;
		return ret;
	}
	WRITE_ONCE(pd_off, false);
	pr_err("cannon-mfg: disabling idle power-down, error=%d restore=%d\n",
	       ret, restore);
	return restore ?: ret;
}

/* These windows overlap clock, pin and power providers. Take the lifetime
 * of the mapping from the MFG device without claiming the shared banks. */
static void __iomem *mfg_map(struct platform_device *pdev, const char *name,
			     resource_size_t expected, size_t size)
{
	struct resource *res = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);

	if (!res || res->start != expected || resource_size(res) != size)
		return NULL;
	return devm_ioremap(&pdev->dev, res->start, size);
}

static int bind_gpu(struct platform_device *pdev)
{
	struct device_node *np, *pd_node;
	int err;
	u32 v;
	void __iomem *r;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	np = of_find_node_by_path("/gpu@13000000");
	if (!np)
		return -ENODEV;
	err = of_device_is_available(np) ? 0 : -ENODEV;
	of_node_put(np);
	if (err)
		return err;

	spm = mfg_map(pdev, "spm", SPM_BASE, 0x1000);
	mfgcfg = mfg_map(pdev, "mfgcfg", MFGCFG_BASE, 0x1000);
	if (!spm || !mfgcfg) {
		err = -ENOMEM;
		goto err_unmap;
	}
	v = readl(spm + SPM_PWR_STATUS) & readl(spm + SPM_PWR_STATUS_2ND);
	if ((v & 0xbc) != 0xbc) {
		err = -EHOSTDOWN;
		goto err_unmap;
	}
	v = readl(mfgcfg);
	if (v & 1) {
		err = -EHOSTDOWN;
		goto err_unmap;
	}
	r = ioremap(0x13000000, 0x1000);
	if (!r) {
		err = -ENOMEM;
		goto err_unmap;
	}
	v = readl(r);
	iounmap(r);
	if (v != 0x90930000) {
		err = -ENODEV;
		goto err_unmap;
	}

	pmic_read16 = symbol_get(cannon_pmic_read16);
	pmic_write16 = symbol_get(cannon_pmic_write16);
	if (!pmic_read16 || !pmic_write16) {
		pr_err("cannon-mfg: cannon_battery PMIC exports missing\n");
		err = -EPROBE_DEFER;
		goto err_sym;
	}

	mfg_core = regulator_get_optional(NULL, "cannon-vproc1");
	mfg_sram = regulator_get_optional(NULL, "cannon-vsram-md");
	if (IS_ERR(mfg_core) || IS_ERR(mfg_sram)) {
		err = IS_ERR(mfg_core) ? PTR_ERR(mfg_core) : PTR_ERR(mfg_sram);
		goto err_sym;
	}

	apmixed = mfg_map(pdev, "apmixed", APMIXED_BASE, 0x1000);
	topckg = mfg_map(pdev, "topckgen", TOPCKGEN_BASE, 0x1000);
	fhctl = mfg_map(pdev, "fhctl", FHCTL_BASE, 0x200);
	infra = mfg_map(pdev, "infra", 0x10001000, 0x1000);
	aux10215 = mfg_map(pdev, "protect", 0x10215000, 0x1000);
	if (!apmixed || !topckg || !fhctl || !infra || !aux10215) {
		err = -ENOMEM;
		goto err_sym;
	}

	/* Initialise FHCTL for the MFGPLL (id 6). */
	mutex_lock(&cannon_fhctl_lock);
	writel(readl(fhctl + FH_CLK_CON) | BIT(MFG_FH_ID), fhctl + FH_CLK_CON);
	writel(readl(fhctl + FH_RST_CON) & ~BIT(MFG_FH_ID), fhctl + FH_RST_CON);
	writel(readl(fhctl + FH_RST_CON) | BIT(MFG_FH_ID), fhctl + FH_RST_CON);
	writel(0, fhctl + FH_CFG(MFG_FH_ID));
	writel(0, fhctl + FH_UPDNLMT(MFG_FH_ID));
	writel(0, fhctl + FH_DDS(MFG_FH_ID));
	mutex_unlock(&cannon_fhctl_lock);

	/* Switch MFGPLL to posdiv 4 at 390 MHz while parked on the ref clock. */
	writel(TOP_MFG_PLL_SEL, topckg + TOP_CLK_CFG_4_CLR);
	if (readl_poll_timeout(topckg + TOP_CLK_CFG_4, v,
			       !(v & TOP_MFG_PLL_SEL), 5, 1000)) {
		err = -ETIMEDOUT;
		goto err_sym;
	}
	udelay(5);
	writel(BIT(31) | (2u << 24) | mfg_dds(390000), apmixed + MFGPLL_CON1);
	udelay(20);
	writel(TOP_MFG_PLL_SEL, topckg + TOP_CLK_CFG_4_SET);
	if (readl_poll_timeout(topckg + TOP_CLK_CFG_4, v,
			       v & TOP_MFG_PLL_SEL, 10, 1000)) {
		pr_err("cannon-mfg: mux main timeout\n");
		err = -ETIMEDOUT;
		goto err_sym;
	}
	pr_info("cannon-mfg: MFGPLL now %lu Hz\n", mfg_read_hz());

	/*
	 * Power-cycle the MFG domains before handing the GPU to Panfrost.  If
	 * the bootloader or a previous kernel left the GPU powered, its MMU and
	 * queues can still hold stale state; a full domain off/on applies the
	 * hardware reset sequence and gives Panfrost a clean GPU.
	 */
	{
		int off_ret = mfg_pd_power_off_raw(&mfg_pd);
		int on_ret = mfg_pd_power_on_raw(&mfg_pd);

		if (off_ret)
			WRITE_ONCE(pd_off, false);
		if (on_ret) {
			err = on_ret;
			goto err_sym;
		}

		pr_info("cannon-mfg: GPU power cycle off=%d on=%d\n",
			off_ret, on_ret);
	}

	/* Register MFG power domain provider. */
	pd_node = of_node_get(pdev->dev.of_node);
	if (!pd_node) {
		pr_err("cannon-mfg: mfg-pd DT node missing\n");
		err = -ENODEV;
		goto err_sym;
	}
	memset(&mfg_pd, 0, sizeof(mfg_pd));
	mfg_pd.name = "cannon-mfg";
	mfg_pd.power_on = mfg_pd_power_on;
	mfg_pd.power_off = mfg_pd_power_off;
	mfg_pd.flags = GENPD_FLAG_NO_STAY_ON | GENPD_FLAG_NO_SYNC_STATE;
	err = pm_genpd_init(&mfg_pd, NULL, false);
	if (err) {
		pr_err("cannon-mfg: pm_genpd_init failed %d\n", err);
		of_node_put(pd_node);
		goto err_sym;
	}
	/* Register rate-capable GPU clock. */
	{
		static struct clk_init_data clk_init = {
			.name = "cannon-mfg",
			.ops = &mfg_clk_ops,
			.flags = 0,
		};

		mfg_clk_hw.init = &clk_init;
		err = clk_hw_register(&pdev->dev, &mfg_clk_hw);
		if (err) {
			pr_err("cannon-mfg: clk_hw_register failed %d\n", err);
			goto err_domain;
		}
	}
	/* Publish the domain last. Attachment must imply a usable clock. */
	err = of_clk_add_hw_provider(pd_node, of_clk_hw_simple_get, &mfg_clk_hw);
	if (err)
		goto err_clock;
	err = of_genpd_add_provider_simple(pd_node, &mfg_pd);
	if (err) {
		of_clk_del_provider(pd_node);
		goto err_clock;
	}
	of_node_put(pd_node);
	init_resources();
	return 0;

err_clock:
	clk_hw_unregister(&mfg_clk_hw);
err_domain:
	of_node_put(pd_node);
	/* Never unload callbacks or unmap registers under a live domain. */
	if (pm_genpd_remove(&mfg_pd)) {
		pr_err("cannon-mfg: domain still referenced, retaining driver after error %d\n",
		       err);
		return 0;
	}
err_sym:
	if (!IS_ERR_OR_NULL(mfg_sram))
		regulator_put(mfg_sram);
	if (!IS_ERR_OR_NULL(mfg_core))
		regulator_put(mfg_core);
	if (pmic_write16)
		symbol_put(cannon_pmic_write16);
	if (pmic_read16)
		symbol_put(cannon_pmic_read16);
err_unmap:
	return err;
}
/* Binding the supplier releases the deferred Panfrost probe. */
static const struct of_device_id mfg_match[] = {
	{ .compatible = "cannon,mfg-pd" }, {}
};
static struct platform_driver mfg_driver = {
	.driver = {
		.name = "cannon-mfg",
		.of_match_table = mfg_match,
		.suppress_bind_attrs = true,
	},
	.probe = bind_gpu,
};

int __init cannon_mfg_boot(void);

static int __init register_mfg(void)
{
	struct device *gpu;
	int ret = cannon_mfg_boot();

	if (ret)
		return ret;
	ret = platform_driver_register(&mfg_driver);

	if (ret)
		return ret;
	/* Finish any deferred consumer probe before initramfs checks DRM. */
	gpu = bus_find_device_by_name(&platform_bus_type, NULL, "13000000.gpu");
	if (gpu) {
		ret = device_attach(gpu);
		if (ret <= 0)
			dev_warn(gpu, "Panfrost probe pending: %d\n", ret);
		put_device(gpu);
	}
	return 0;
}
module_init(register_mfg);
MODULE_DESCRIPTION("Cannon MT6853 G57 Panfrost binding, MFG devfreq and power domain");
MODULE_LICENSE("GPL");
