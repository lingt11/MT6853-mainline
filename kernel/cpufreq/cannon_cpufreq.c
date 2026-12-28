// SPDX-License-Identifier: GPL-2.0-only
/*
 * Cannon (MT6853) CPU DVFS: cpu_variant = MT6853 with MT6360 (CPU_LEVEL_4,
 * "B24G" tables from the vendor 4.14 cpufreq driver).
 *
 * Two clusters:
 *   LL (cpus 0..5,  Cortex-A55): ARMPLL1, VPROC2 / VSRAM_PROC2
 *   L  (cpus 6..7,  Cortex-A76): ARMPLL2, VGPU11 / VSRAM_PROC1
 *
 * Clock: APMIXED ARM PLL CON1 (bits 21:0 PCW, 26:24 post-divider, 31 CHG)
 *        MCUCFG CKDIV1 (bits 21:17 clkdiv, 10:9 source mux)
 * Votes:  MT6359P VPROC/VSRAM via the PMIF SWINF2 access exported by
 *        cannon_battery.ko (shared lock, same controller).
 */
#include <linux/cpufreq.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/irqflags.h>

#define APMIXED_BASE	0x1000c000
#define APMIXED_LL_CON1	0x20c
#define APMIXED_L_CON1	0x21c
#define MCUCFG_DIV_BASE	0x0c53a000
#define CKDIV1_LL	0x2a0
#define CKDIV1_L	0x2a4
extern struct mutex cannon_fhctl_lock;

#define FHCTL_BASE	0x1000ce00
#define FH_BASE_STEP	0x14
#define FH_CFG(id)	(0x3c + FH_BASE_STEP * (id))
#define FH_UPDNLMT(id)	(0x40 + FH_BASE_STEP * (id))
#define FH_DDS(id)	(0x44 + FH_BASE_STEP * (id))
#define FH_DVFS(id)	(0x48 + FH_BASE_STEP * (id))
#define FH_MON(id)	(0x4c + FH_BASE_STEP * (id))
#define FH_HP_EN	0x00
#define FH_CLK_CON	0x08
#define FH_RST_CON	0x0c
#define FH_SLOPE0	0x10
#define FH_SFSTRX_EN	BIT(2)
#define FH_FHCTLX_EN	BIT(0)
#define FH_PLL_DVFS_TRI	BIT(31)
#define FH_PLL_TGL_ORG	BIT(31)
#define FH_DDS_MASK	0x3fffff

/* MT6359P registers (see drivers/misc/mediatek/pmic/include/mt6359p) */
#define VGPU11_ELR0	0x15b4
#define VGPU11_DBG0	0x15a6
#define VPROC1_ELR0	0x172e
#define VPROC1_DBG0	0x1726
#define VPROC2_ELR0	0x17b2
#define VPROC2_DBG0	0x17a6
#define VSRAM_PROC1_ELR	0x1b44
#define VSRAM_PROC1_DA	0x1e90
#define VSRAM_PROC2_ELR	0x1b46
#define VSRAM_PROC2_DA	0x1eb0

#define VPROC_BASE	40000
#define VPROC_STEP	625
#define VSRAM_BASE	50000
#define VSRAM_STEP	625
#define MIN_VPROC_VOLT	60000
#define MAX_VPROC_VOLT	100000
#define MIN_VSRAM_VOLT	75000
#define MAX_VSRAM_VOLT	100000
#define NORMAL_DIFF_VSRAM_VPROC	10000
#define MAX_DIFF_VSRAM_VPROC	25000
#define UP_SRATE	1250
#define DOWN_SRATE	500
#define PMIC_CMD_DELAY_TIME	5
#define MIN_PMIC_SETTLE_TIME	5
#define PLL_SETTLE_TIME		20
#define POS_SETTLE_TIME		1

struct cannon_opp {
	u32 freq_khz;
	u32 volt;		/* 10 uV units */
	u8 pos_div;
	u8 clk_div;
};

struct cannon_cluster {
	unsigned int first_cpu, last_cpu;
	const char *name;
	const struct cannon_opp *opp;
	unsigned int nr_opp;
	struct cpufreq_frequency_table *table;
	void __iomem *pll;	/* ARM PLL CON1 */
	void __iomem *div;	/* CKDIV1 */
	int fh_id;
	u16 vproc_elr, vproc_da;
	u16 vsram_elr, vsram_da;
};

static DEFINE_MUTEX(cannon_cpufreq_lock);
static void __iomem *cannon_apmixed, *cannon_mcu, *cannon_fhctl;
extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 addr, u16 data);
static int (*pmic_read16)(u16 reg);
static int (*pmic_write16)(u16 addr, u16 data);
static bool use_voltage = true;
module_param(use_voltage, bool, 0644);

/* B24G, descending order (index 0 = highest frequency), matching the vendor table. */
static const struct cannon_opp cannon_ll_opp[] = {
	{ 2000000, 100000, 1, 1 },
	{ 1916000,  97500, 1, 1 },
	{ 1812000,  94375, 1, 1 },
	{ 1750000,  92500, 1, 1 },
	{ 1645000,  89375, 2, 1 },
	{ 1500000,  85000, 2, 1 },
	{ 1393000,  82500, 2, 1 },
	{ 1287000,  80000, 2, 1 },
	{ 1128000,  76250, 2, 1 },
	{ 1048000,  74375, 2, 1 },
	{  968000,  72500, 2, 1 },
	{  862000,  70000, 2, 1 },
	{  756000,  67500, 4, 1 },
	{  703000,  66250, 4, 1 },
	{  650000,  65000, 4, 1 },
	{  500000,  65000, 4, 1 },
};

static const struct cannon_opp cannon_l_opp[] = {
	{ 2400000, 100000, 1, 1 },
	{ 2306000,  98125, 1, 1 },
	{ 2210000,  96250, 1, 1 },
	{ 2118000,  94375, 1, 1 },
	{ 1993000,  91875, 1, 1 },
	{ 1837000,  88750, 1, 1 },
	{ 1650000,  85000, 2, 1 },
	{ 1534000,  82500, 2, 1 },
	{ 1418000,  80000, 2, 1 },
	{ 1274000,  76875, 2, 1 },
	{ 1129000,  73750, 2, 1 },
	{ 1042000,  71875, 2, 1 },
	{  985000,  70625, 2, 1 },
	{  898000,  68750, 2, 1 },
	{  840000,  67500, 4, 1 },
	{  725000,  65000, 4, 1 },
};

static struct cannon_cluster clusters[2];

static struct cannon_cluster *cluster_for_cpu(unsigned int cpu)
{
	int i;

	for (i = 0; i < 2; i++)
		if (cpu >= clusters[i].first_cpu && cpu <= clusters[i].last_cpu)
			return &clusters[i];
	return NULL;
}

static unsigned int posdiv_from_sel(u32 sel)
{
	switch (sel) {
	case 0: return 1;
	case 1: return 2;
	case 2: return 4;
	case 3: return 8;
	default: return 16;
	}
}

static unsigned int clkdiv_from_sel(u32 sel)
{
	switch (sel) {
	case 8: return 1;
	case 10: return 2;
	case 11: return 4;
	default: return 1;
	}
}

static unsigned int cannon_get_posdiv(struct cannon_cluster *c)
{
	u32 v = readl(c->pll);

	return posdiv_from_sel((v >> 24) & 7);
}

static unsigned int cannon_get_clkdiv(struct cannon_cluster *c)
{
	u32 v = readl(c->div);

	return clkdiv_from_sel((v >> 17) & 31);
}

static void cannon_set_posdiv(struct cannon_cluster *c, unsigned int div)
{
	u32 sel = div == 1 ? 0 : div == 2 ? 1 : div == 4 ? 2 : 0;
	u32 v = readl(c->pll);

	v = (v & ~(7u << 24)) | (sel << 24);
	writel(v, c->pll);
	udelay(POS_SETTLE_TIME);
}

static void cannon_set_clkdiv(struct cannon_cluster *c, unsigned int div)
{
	u32 sel = div == 1 ? 8 : div == 2 ? 10 : div == 4 ? 11 : 8;
	u32 v = readl(c->div);

	v = (v & ~(0x1fu << 17)) | (sel << 17);
	writel(v, c->div);
}

static unsigned int cannon_hw_freq(struct cannon_cluster *c)
{
	u32 con1 = readl(c->pll);
	u32 div = readl(c->div);
	u32 dds = con1 & 0x3fffff;
	u32 freq = ((dds * 26) >> 14) * 1000;
	u32 clksel = (div >> 17) & 31;

	freq /= cannon_get_posdiv(c);
	switch (clksel) {
	case 8:
		break;
	case 10:
		freq = freq * 2 / 4;
		break;
	case 11:
		freq = freq * 1 / 4;
		break;
	default:
		break;
	}
	return freq;
}


static void cannon_fhctl_init_one(int id)
{
	u32 mask = BIT(id);

	writel(readl(cannon_fhctl + FH_CLK_CON) | mask,
	       cannon_fhctl + FH_CLK_CON);
	writel(readl(cannon_fhctl + FH_RST_CON) & ~mask,
	       cannon_fhctl + FH_RST_CON);
	writel(readl(cannon_fhctl + FH_RST_CON) | mask,
	       cannon_fhctl + FH_RST_CON);
	writel(0, cannon_fhctl + FH_CFG(id));
	writel(0, cannon_fhctl + FH_UPDNLMT(id));
	writel(0, cannon_fhctl + FH_DDS(id));
}

/* Vendor FHCTL frequency hopping sequence (non-MCUPM path). */
static int cannon_fh_hop(struct cannon_cluster *c, u32 dds)
{
	int id = c->fh_id, i;
	unsigned long flags;
	u32 mon = 0;

	mutex_lock(&cannon_fhctl_lock);
	local_irq_save(flags);
	writel((readl(c->pll) & FH_DDS_MASK) | FH_PLL_TGL_ORG,
	       cannon_fhctl + FH_DDS(id));
	writel(readl(cannon_fhctl + FH_CFG(id)) | FH_SFSTRX_EN | FH_FHCTLX_EN,
	       cannon_fhctl + FH_CFG(id));
	writel(0x6003c97, cannon_fhctl + FH_SLOPE0);
	writel(readl(cannon_fhctl + FH_HP_EN) | BIT(id),
	       cannon_fhctl + FH_HP_EN);
	mb();
	writel(dds | FH_PLL_DVFS_TRI, cannon_fhctl + FH_DVFS(id));
	for (i = 0; i < 100; i++) {
		mon = readl(cannon_fhctl + FH_MON(id)) & FH_DDS_MASK;
		if (mon == dds)
			break;
		udelay(10);
	}
	/* A timeout can leave MON at zero or at an intermediate DDS.
	 * Hand back the unchanged PLL setting unless the hop completed.
	 */
	if (mon == dds)
		writel((readl(c->pll) & ~FH_DDS_MASK) | dds | BIT(31),
		       c->pll);
	writel(readl(cannon_fhctl + FH_HP_EN) & ~BIT(id),
	       cannon_fhctl + FH_HP_EN);
	mb();
	local_irq_restore(flags);
	mutex_unlock(&cannon_fhctl_lock);
	if (mon != dds) {
		pr_err("cannon-cpufreq: FHCTL%d hop timeout target %x mon %x\n",
		       id, dds, mon);
		return -ETIMEDOUT;
	}
	return 0;
}

static u32 cannon_opp_dds(const struct cannon_opp *o)
{
	u32 vco = o->freq_khz * o->pos_div * o->clk_div;

	return ((vco / 1000) << 14) / 26;
}

/* A rounded policy frequency cannot authorize lowering the supply. */
static bool cannon_at_opp(struct cannon_cluster *c, const struct cannon_opp *o)
{
	return (readl(c->pll) & FH_DDS_MASK) == cannon_opp_dds(o) &&
	       cannon_get_posdiv(c) == o->pos_div &&
	       cannon_get_clkdiv(c) == o->clk_div;
}

/* Vendor sequence: split dividers before changing PLL, merge them after. */
static int cannon_set_freq(struct cannon_cluster *c, const struct cannon_opp *o)
{
	unsigned int cur_pos = cannon_get_posdiv(c);
	unsigned int cur_clk = cannon_get_clkdiv(c);
	u32 dds;
	int ret;

	pr_debug("cannon-cpufreq: %s setfreq %u -> %u (pos %u->%u clk %u->%u)\n",
		 c->name, cannon_hw_freq(c), o->freq_khz, cur_pos, o->pos_div,
		 cur_clk, o->clk_div);
	if (cur_pos < o->pos_div)
		cannon_set_posdiv(c, o->pos_div);
	if (cur_clk < o->clk_div)
		cannon_set_clkdiv(c, o->clk_div);

	/* A failed divider write would run the new VCO too fast. */
	if (cannon_get_posdiv(c) != max(cur_pos, o->pos_div) ||
	    cannon_get_clkdiv(c) != max(cur_clk, o->clk_div))
		return -EIO;

	dds = cannon_opp_dds(o);
	ret = cannon_fh_hop(c, dds & FH_DDS_MASK);
	if (ret)
		return ret;

	if ((readl(c->pll) & FH_DDS_MASK) != dds)
		return -EIO;

	if (cur_clk > o->clk_div)
		cannon_set_clkdiv(c, o->clk_div);
	if (cur_pos > o->pos_div)
		cannon_set_posdiv(c, o->pos_div);

	return cannon_at_opp(c, o) ? 0 : -EIO;
}

/* ---- PMIC voltage access ---- */

static int cannon_vproc_read(struct cannon_cluster *c)
{
	int v = pmic_read16(c->vproc_da);

	if (v < 0)
		return v;
	return VPROC_BASE + (v & 0x7f) * VPROC_STEP;
}

static int cannon_vsram_read(struct cannon_cluster *c)
{
	int v = pmic_read16(c->vsram_da);

	if (v < 0)
		return v;
	return VSRAM_BASE + ((v >> 8) & 0x7f) * VSRAM_STEP;
}

static int cannon_reg_update(u16 addr, u16 mask, u16 val)
{
	int v = pmic_read16(addr);

	if (v < 0)
		return v;
	v = (v & ~mask) | (val & mask);
	if (pmic_write16(addr, v))
		return -EIO;
	v = pmic_read16(addr);
	if (v < 0)
		return v;
	return (v & mask) == (val & mask) ? 0 : -EIO;
}

static int cannon_vproc_write(struct cannon_cluster *c, unsigned int volt)
{
	u32 sel;

	if (volt < MIN_VPROC_VOLT)
		volt = MIN_VPROC_VOLT;
	if (volt > MAX_VPROC_VOLT)
		volt = MAX_VPROC_VOLT;
	sel = (volt - VPROC_BASE + VPROC_STEP - 1) / VPROC_STEP;
	return cannon_reg_update(c->vproc_elr, 0x7f, sel & 0x7f);
}

static int cannon_vsram_write(struct cannon_cluster *c, unsigned int volt)
{
	u32 sel;

	if (volt < MIN_VSRAM_VOLT)
		volt = MIN_VSRAM_VOLT;
	if (volt > MAX_VSRAM_VOLT)
		volt = MAX_VSRAM_VOLT;
	sel = (volt - VSRAM_BASE + VSRAM_STEP - 1) / VSRAM_STEP;
	return cannon_reg_update(c->vsram_elr, 0x7f, sel & 0x7f);
}

static unsigned int cannon_settle_us(unsigned int old, unsigned int new)
{
	if (new > old)
		return (new - old + UP_SRATE - 1) / UP_SRATE + PMIC_CMD_DELAY_TIME;
	return (old - new + DOWN_SRATE - 1) / DOWN_SRATE + PMIC_CMD_DELAY_TIME;
}

static void cannon_udelay(unsigned int us)
{
	if (us < MIN_PMIC_SETTLE_TIME)
		us = MIN_PMIC_SETTLE_TIME;
	udelay(us);
}

/* Software VPROC/VSRAM tracking, same stepping as the vendor driver. */
static int cannon_set_volt(struct cannon_cluster *c, unsigned int target)
{
	unsigned int cur_vproc, cur_vsram;
	unsigned int old_vproc, old_vsram;
	int ret;

	ret = cannon_vproc_read(c);
	if (ret < 0)
		return ret;
	cur_vproc = ret;
	ret = cannon_vsram_read(c);
	if (ret < 0)
		return ret;
	cur_vsram = ret;
	if (cur_vproc < MIN_VPROC_VOLT || cur_vproc > MAX_VPROC_VOLT ||
	    cur_vsram < MIN_VSRAM_VOLT || cur_vsram > MAX_VSRAM_VOLT) {
		pr_err("cannon-cpufreq: %s PMIC readback out of range (%u, %u)\n",
		       c->name, cur_vproc, cur_vsram);
		return -ERANGE;
	}

	if (target > cur_vproc) {
		unsigned int target_vsram = target + NORMAL_DIFF_VSRAM_VPROC;
		unsigned int next_vsram;

		do {
			old_vproc = cur_vproc;
			old_vsram = cur_vsram;
			next_vsram = min((MAX_DIFF_VSRAM_VPROC - 8750) +
					 cur_vproc, target_vsram);
			cur_vsram = max(next_vsram, MIN_VSRAM_VOLT);
			if (cur_vsram > MAX_VSRAM_VOLT) {
				cur_vsram = MAX_VSRAM_VOLT;
				target_vsram = MAX_VSRAM_VOLT;
			}
			ret = cannon_vsram_write(c, cur_vsram);
			if (ret)
				return ret;
			if (next_vsram > MAX_VSRAM_VOLT)
				cur_vproc = target;
			else
				cur_vproc = next_vsram - NORMAL_DIFF_VSRAM_VPROC;
			ret = cannon_vproc_write(c, cur_vproc);
			if (ret)
				return ret;
			cannon_udelay(max(
				cannon_settle_us(old_vproc, cur_vproc),
				cannon_settle_us(old_vsram, cur_vsram)));
		} while (cur_vsram < target_vsram);
	} else if (target < cur_vproc) {
		unsigned int next_vsram = cur_vproc + NORMAL_DIFF_VSRAM_VPROC;
		unsigned int next_vproc;

		do {
			old_vproc = cur_vproc;
			old_vsram = cur_vsram;
			next_vproc = max(next_vsram -
					 (MAX_DIFF_VSRAM_VPROC - 8750), target);
			cur_vproc = next_vproc;
			ret = cannon_vproc_write(c, cur_vproc);
			if (ret)
				return ret;
			next_vsram = cur_vproc + NORMAL_DIFF_VSRAM_VPROC;
			cur_vsram = max(next_vsram, MIN_VSRAM_VOLT);
			cur_vsram = min(cur_vsram, MAX_VSRAM_VOLT);
			ret = cannon_vsram_write(c, cur_vsram);
			if (ret)
				return ret;
			cannon_udelay(max(
				cannon_settle_us(old_vproc, cur_vproc),
				cannon_settle_us(old_vsram, cur_vsram)));
		} while (cur_vproc > target);
	}
	return 0;
}

/* ---- cpufreq driver ---- */

static int cannon_opp_index(struct cannon_cluster *c, unsigned int freq)
{
	unsigned int i, best = 0, best_diff = UINT_MAX;

	for (i = 0; i < c->nr_opp; i++) {
		unsigned int diff = freq > c->opp[i].freq_khz ?
			freq - c->opp[i].freq_khz :
			c->opp[i].freq_khz - freq;

		if (diff < best_diff) {
			best_diff = diff;
			best = i;
		}
	}
	return best;
}

static unsigned int cannon_cpufreq_get(unsigned int cpu)
{
	struct cannon_cluster *c = cluster_for_cpu(cpu);

	if (!c)
		return 0;
	return c->opp[cannon_opp_index(c, cannon_hw_freq(c))].freq_khz;
}

static int cannon_cpufreq_init(struct cpufreq_policy *policy)
{
	struct cannon_cluster *c = cluster_for_cpu(policy->cpu);

	if (!c)
		return -ENODEV;
	cpumask_clear(policy->cpus);
	for (unsigned int cpu = c->first_cpu; cpu <= c->last_cpu; cpu++)
		cpumask_set_cpu(cpu, policy->cpus);
	policy->freq_table = c->table;
	/*
	 * One switch steps VPROC/VSRAM through PMIF SWINF2 (several PMIC
	 * read/write round trips plus settle delays); measured ~0.3-0.4 ms.
	 * Declare 2 ms so schedutil's rate limit (1.5x latency, 3 ms) does not
	 * invoke the voltage/clock path over 1000 times per second under a
	 * fluctuating load.
	 */
	policy->cpuinfo.transition_latency = 2000000; /* 2 ms */
	policy->cur = cannon_cpufreq_get(policy->cpu);
	policy->dvfs_possible_from_any_cpu = false;
	return 0;
}

static void cannon_cpufreq_exit(struct cpufreq_policy *policy)
{
}

static int cannon_cpufreq_target(struct cpufreq_policy *policy,
				 unsigned int index)
{
	struct cannon_cluster *c = cluster_for_cpu(policy->cpu);
	const struct cannon_opp *o;
	int cur_volt, ret = 0;

	if (!c || index >= c->nr_opp)
		return -EINVAL;
	o = &c->opp[index];
	mutex_lock(&cannon_cpufreq_lock);
	pr_debug("cannon-cpufreq: %s idx=%u freq=%u volt=%u hw=%u\n",
		 c->name, index, o->freq_khz, o->volt, cannon_hw_freq(c));
	cur_volt = cannon_vproc_read(c);
	if (cur_volt < 0) {
		ret = cur_volt;
		goto out;
	}
	if (o->volt > cur_volt) {
		if (!use_voltage) {
			ret = -EPERM;
			goto out;
		}
		ret = cannon_set_volt(c, o->volt);
		if (ret)
			goto out;
		cur_volt = cannon_vproc_read(c);
		if (cur_volt < (int)o->volt) {
			ret = cur_volt < 0 ? cur_volt : -EIO;
			pr_err_ratelimited("cannon-cpufreq: %s VPROC %d below %u, refusing transition\n",
					   c->name, cur_volt, o->volt);
			goto out;
		}
	}
	if (!cannon_at_opp(c, o)) {
		/* An earlier partial PMIC transaction can leave VPROC at
		 * target while SRAM has not reached its required voltage.
		 */
		int need = clamp_t(int, o->volt + NORMAL_DIFF_VSRAM_VPROC,
				   MIN_VSRAM_VOLT, MAX_VSRAM_VOLT);
		int sram = cannon_vsram_read(c);

		if (sram < need) {
			ret = sram < 0 ? sram : -EIO;
			pr_err_ratelimited("cannon-cpufreq: %s VSRAM %d below %d, refusing transition\n",
					   c->name, sram, need);
			goto out;
		}
		ret = cannon_set_freq(c, o);
		if (ret)
			goto out;
	}
	if (use_voltage && o->volt < cur_volt)
		ret = cannon_set_volt(c, o->volt);
out:
	mutex_unlock(&cannon_cpufreq_lock);
	return ret;
}

static struct cpufreq_driver cannon_cpufreq_drv = {
	.name = "cannon-cpufreq",
	.flags = CPUFREQ_NEED_INITIAL_FREQ_CHECK,
	.verify = cpufreq_generic_frequency_table_verify,
	.target_index = cannon_cpufreq_target,
	.get = cannon_cpufreq_get,
	.init = cannon_cpufreq_init,
	.exit = cannon_cpufreq_exit,
};

static void cannon_cpufreq_put_resources(void)
{
	if (pmic_write16)
		symbol_put(cannon_pmic_write16);
	if (pmic_read16)
		symbol_put(cannon_pmic_read16);
	pmic_write16 = NULL;
	pmic_read16 = NULL;
	if (cannon_fhctl)
		iounmap(cannon_fhctl);
	if (cannon_mcu)
		iounmap(cannon_mcu);
	if (cannon_apmixed)
		iounmap(cannon_apmixed);
	cannon_fhctl = NULL;
	cannon_mcu = NULL;
	cannon_apmixed = NULL;
}

static int __init cannon_cpufreq_register(void)
{
	void __iomem *apmixed, *mcu;
	int i, ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;

	apmixed = ioremap(APMIXED_BASE, 0x1000);
	mcu = ioremap(MCUCFG_DIV_BASE, 0x1000);
	cannon_fhctl = ioremap(FHCTL_BASE, 0x200);
	cannon_apmixed = apmixed;
	cannon_mcu = mcu;
	if (!apmixed || !mcu || !cannon_fhctl) {
		ret = -ENOMEM;
		goto err_map;
	}

	pmic_read16 = symbol_get(cannon_pmic_read16);
	pmic_write16 = symbol_get(cannon_pmic_write16);
	if (!pmic_read16 || !pmic_write16) {
		pr_err("cannon-cpufreq: cannon_battery PMIC access not found\n");
		ret = -EPROBE_DEFER;
		goto err_sym;
	}

	clusters[0].first_cpu = 0;
	clusters[0].last_cpu = 5;
	clusters[0].name = "LL";
	clusters[0].opp = cannon_ll_opp;
	clusters[0].nr_opp = ARRAY_SIZE(cannon_ll_opp);
	clusters[0].pll = apmixed + APMIXED_LL_CON1;
	clusters[0].div = mcu + CKDIV1_LL;
	clusters[0].fh_id = 0;
	clusters[0].vproc_elr = VPROC2_ELR0;
	clusters[0].vproc_da = VPROC2_DBG0;
	clusters[0].vsram_elr = VSRAM_PROC2_ELR;
	clusters[0].vsram_da = VSRAM_PROC2_DA;

	clusters[1].first_cpu = 6;
	clusters[1].last_cpu = 7;
	clusters[1].name = "L";
	clusters[1].opp = cannon_l_opp;
	clusters[1].nr_opp = ARRAY_SIZE(cannon_l_opp);
	clusters[1].pll = apmixed + APMIXED_L_CON1;
	clusters[1].div = mcu + CKDIV1_L;
	clusters[1].fh_id = 1;
	clusters[1].vproc_elr = VGPU11_ELR0;
	clusters[1].vproc_da = VGPU11_DBG0;
	clusters[1].vsram_elr = VSRAM_PROC1_ELR;
	clusters[1].vsram_da = VSRAM_PROC1_DA;

	mutex_lock(&cannon_fhctl_lock);
	cannon_fhctl_init_one(0);
	cannon_fhctl_init_one(1);
	mutex_unlock(&cannon_fhctl_lock);
	for (i = 0; i < 2; i++) {
		struct cannon_cluster *c = &clusters[i];
		unsigned int j;

		c->table = kcalloc(c->nr_opp + 1, sizeof(*c->table), GFP_KERNEL);
		if (!c->table) {
			ret = -ENOMEM;
			goto err_table;
		}
		for (j = 0; j < c->nr_opp; j++) {
			c->table[j].frequency = c->opp[j].freq_khz;
			c->table[j].driver_data = j;
		}
		c->table[c->nr_opp].frequency = CPUFREQ_TABLE_END;
		pr_info("cannon-cpufreq: %s now %u kHz, vproc %d, vsram %d\n",
			c->name, cannon_hw_freq(c),
			cannon_vproc_read(c), cannon_vsram_read(c));
	}

	ret = cpufreq_register_driver(&cannon_cpufreq_drv);
	if (ret) {
		pr_err("cannon-cpufreq: register failed %d\n", ret);
		goto err_table;
	}
	pr_info("cannon-cpufreq: registered\n");
	return 0;

err_table:
	for (i = 0; i < 2; i++) {
		kfree(clusters[i].table);
		clusters[i].table = NULL;
	}
err_sym:
err_map:
	cannon_cpufreq_put_resources();
	return ret;
}

static void __exit cannon_cpufreq_unregister(void)
{
	int i;

	cpufreq_unregister_driver(&cannon_cpufreq_drv);
	for (i = 0; i < 2; i++) {
		kfree(clusters[i].table);
		clusters[i].table = NULL;
	}
	cannon_cpufreq_put_resources();
}

module_init(cannon_cpufreq_register);
module_exit(cannon_cpufreq_unregister);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6853 CPU DVFS");
