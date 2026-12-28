// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 Cannon DDR bandwidth votes. The firmware retains voltage ownership. */
#include <linux/arm-smccc.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/reboot.h>
#include <linux/workqueue.h>

/* CPU and MFG share FHCTL enable, reset and slope registers.
 * Leaf lock: no regulator, CCF or power-domain calls while held.
 */
DEFINE_MUTEX(cannon_fhctl_lock);
EXPORT_SYMBOL_GPL(cannon_fhctl_lock);

#define SIP_VCOREFS 0xc2000226
#define SPM_FLAGS 0x600
#define COMMON BIT(10)
#define DIS_DVS BIT(3)
#define DIS_DFS BIT(4)
#define SW_REQ3 0x00c
#define LEVEL 0xd44
#define TARGET 0xd48
#define FORCE 0xd6c
#define MAX_REQ 0x6030
#define IDLE_REQ 0x5020
#define REQ_MASK 0x7070

static const struct {
	u16 offset;
	u32 value;
} config[] = {
#include "mt6853.inc"
};

struct consumer {
	const char *name;
	struct device *dev;
	struct notifier_block nb;
	struct mutex transition;
	bool busy, seen;
};

static struct consumer clients[] = {
	{ "13000000.gpu" }, { "14002000.smi" }, { "1a001000.larb" },
	{ "1502e000.larb" }, { "1582e000.larb" }, { "1602e000.larb" },
	{ "17010000.larb" }, { "11210000.syscon:audio-controller" },
};

extern int cannon_pmic_read16(u16 reg);
static void __iomem *rc, *spm, *phy, *nao;
static DEFINE_MUTEX(lock);
static bool enable = true;
static bool running, idle, fault, video;
static int (*pmic_read)(u16);
static unsigned int vcore_uv;
module_param(vcore_uv, uint, 0444);
static unsigned long drops, boosts;
module_param(enable, bool, 0400);
module_param(running, bool, 0444);
module_param(idle, bool, 0444);
module_param(fault, bool, 0444);
module_param(drops, ulong, 0444);
module_param(boosts, ulong, 0444);

static long fw(u32 cmd, u32 arg)
{
	struct arm_smccc_res res;

	arm_smccc_smc(SIP_VCOREFS, cmd, arg, 0, 0, 0, 0, 0, &res);
	return res.a0;
}

/* The bootloader uses the MT6873 DRAMC v1 frequency meter layout. */
static unsigned int rate(void)
{
	u32 state = readl(nao + 0x50c);
	u32 slot = (state >> 16) & 3;
	u32 pll = (state & BIT(8)) ? 32 : 0;
	void __iomem *b;
	u32 div, mult, f;

	if (slot > 2)
		return 0;
	b = phy + slot * 0x700;
	div = readl(b + 0x708 + pll);
	mult = readl(b + 0x704 + pll) >> 24;
	f = ((52 >> ((div >> 18) & 3)) * mult) >> (div & 7);
	f >>= (readl(b + 0x874) >> 2) & 1;
	f >>= (readl(b + 0x744) >> 8) & 1;
	f >>= (readl(b + 0x8b4) >> 1) & 1;
	f <<= (readl(b + 0x70c + pll) >> 6) & 1;
	if (readl(b + 0x870) & GENMASK(21, 20))
		f >>= 2;
	if (state != readl(nao + 0x50c))
		return 0;
	return f == 4264 ? 4266 : f == 3068 ? 3200 : f;
}

static int get_rate(char *buf, const struct kernel_param *kp)
{
	unsigned int value;

	if (!READ_ONCE(running))
		return -ENODATA;
	mutex_lock(&lock);
	value = rate();
	mutex_unlock(&lock);
	return value ? sysfs_emit(buf, "%u\n", value) : -EAGAIN;
}
static const struct kernel_param_ops rate_ops = { .get = get_rate };
module_param_cb(rate_mts, &rate_ops, NULL, 0444);

static int preflight(void)
{
	static const u32 cmd[] = { 0x152c0023, 0x152c0017, 0x152c000f, 0x152c0007 };
	int (*read16)(u16);
	int i, v;

	if (fw(5, 0) != 2 || fw(6, 0) != 0 ||
	    readl(spm + SPM_FLAGS) != (COMMON | DIS_DVS | DIS_DFS) ||
	    readl(rc) != 8 || readl(rc + LEVEL) || readl(rc + TARGET) ||
	    readl(rc + FORCE) || readl(rc + 0x610) || readl(rc + 0x100) ||
	    (readl(rc + SW_REQ3) & REQ_MASK) || rate() != 4266)
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(cmd); i++)
		if (readl(spm + 0x710 + 4 * i) != cmd[i])
			return -EINVAL;
	read16 = symbol_get(cannon_pmic_read16);
	if (!read16)
		return -EPROBE_DEFER;
	v = read16(0x1526);
	symbol_put(cannon_pmic_read16);
	return v >= 0 && (v & 127) == 35 ? 0 : -ERANGE;
}

static void request(u32 req)
{
	writel((readl(rc + SW_REQ3) & ~REQ_MASK) | req, rc + SW_REQ3);
	readl(rc + SW_REQ3);
}

/* MT6359P DA readback, never write a buck directly. */
static bool voltage_ok(unsigned int code)
{
	int v = pmic_read(0x1526);

	if (v < 0)
		return false;
	WRITE_ONCE(vcore_uv, 506250 + (v & 127) * 6250);
	return (v & 127) == code;
}

static bool settled(bool low)
{
	u32 cur = readl(rc + LEVEL);

	if (readl(rc + TARGET) || readl(spm + SPM_FLAGS) != COMMON)
		return false;
	if (cur == BIT(0))
		return rate() == 4266 && voltage_ok(35);
	if (!low || rate() != 3200)
		return false;
	/* Higher voltage votes from other firmware clients take priority. */
	return (cur == BIT(1) && voltage_ok(35)) ||
	       (cur == BIT(2) && voltage_ok(23));
}

static int vote(bool low)
{
	bool ok;

	request(low ? IDLE_REQ : MAX_REQ);
	udelay(2);
	if (read_poll_timeout(settled, ok, ok, 10, 5000, false, low)) {
		request(MAX_REQ);
		WRITE_ONCE(fault, true);
		pr_err("cannon-ddr: peak request retained, level=%x target=%x rate=%u\n",
		       readl(rc + LEVEL), readl(rc + TARGET), rate());
		if (read_poll_timeout(settled, ok, ok, 10, 5000, false, false))
			return -EIO;
		low = false;
	}
	WRITE_ONCE(idle, low);
	if (low)
		WRITE_ONCE(drops, drops + 1);
	else
		WRITE_ONCE(boosts, boosts + 1);
	return 0;
}

#include "icc.inc"

static void sample_emi(struct work_struct *work)
{
	guard(mutex)(&lock);
	if (!running || fault)
		return;
	/* MT6853 exposes six threshold bits, not a byte counter. */
	emi_gear = fls(readl(rc + EMI_STATUS) & 0x3f);
	if (emi_gear >= 5 && idle)
		vote(false);
	else if (emi_gear < 5 && !reserved && !video && !idle)
		queue_delayed_work(system_dfl_wq, &idle_work, HZ);
	queue_delayed_work(system_freezable_wq, to_delayed_work(work),
			   msecs_to_jiffies(250));
}
static DECLARE_DELAYED_WORK(emi_work, sample_emi);

static void idle_workfn(struct work_struct *work)
{
	int i;

	mutex_lock(&lock);
	if (!running || fault || idle || video || reserved ||
	    fls(readl(rc + EMI_STATUS) & 0x3f) >= 5)
		goto out;
	for (i = 0; i < ARRAY_SIZE(clients); i++)
		if (clients[i].busy)
			goto out;
	vote(true);
out:
	mutex_unlock(&lock);
}
static DECLARE_DELAYED_WORK(idle_work, idle_workfn);

/* Decoder checks the rail before powering its first larb. Session creation
 * is serialized by cannon_video, including concurrent encoder handoff.
 */
int cannon_ddr_video(bool active);
int cannon_ddr_video(bool active)
{
	int ret = reserve_path(VIDEO_PATH, active);

	if (ret && active)
		return ret;
	guard(mutex)(&lock);
	if (active && running && (idle || fault) && vote(false))
		return -EIO;
	video = active;
	if (!active && running && !fault)
		mod_delayed_work(system_dfl_wq, &idle_work, HZ);
	return 0;
}
EXPORT_SYMBOL_GPL(cannon_ddr_video);

static int power_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct consumer *c = container_of(nb, struct consumer, nb);
	int ret = 0;

	guard(mutex)(&c->transition);
	/* Keep the original busy bit for domains already on at attach and
	 * for boards lacking the ICC description. OFF can only lower a vote.
	 */
	if (event == GENPD_NOTIFY_PRE_ON || event == GENPD_NOTIFY_ON)
		ret = reserve_path(c - clients, true);
	else if (event == GENPD_NOTIFY_OFF)
		reserve_path(c - clients, false);
	if (ret)
		return notifier_from_errno(ret);
	mutex_lock(&lock);
	switch (event) {
	case GENPD_NOTIFY_PRE_ON:
	case GENPD_NOTIFY_ON:
		c->seen = true;
		c->busy = true;
		if (running && (idle || fault))
			ret = vote(false);
		break;
	case GENPD_NOTIFY_OFF:
		c->seen = true;
		c->busy = false;
		if (running && !fault)
			mod_delayed_work(system_dfl_wq, &idle_work, HZ);
		break;
	}
	mutex_unlock(&lock);
	return notifier_from_errno(ret);
}

static int shutdown_vote(struct notifier_block *nb, unsigned long event, void *data)
{
	mutex_lock(&lock);
	if (running)
		vote(false);
	WRITE_ONCE(bw_ready, false);
	if (bw_owned) {
		writel(0, rc + SW_GPU);
		writel(0, rc + SW_MM);
	}
	WRITE_ONCE(running, false);
	mutex_unlock(&lock);
	return NOTIFY_DONE;
}
static struct notifier_block shutdown_nb = { .notifier_call = shutdown_vote };

static int attach(struct consumer *c)
{
	struct generic_pm_domain *pd;
	int ret;

	c->dev = bus_find_device_by_name(&platform_bus_type, NULL, c->name);
	if (!c->dev)
		return -ENODEV;
	device_lock(c->dev);
	c->seen = c->busy = false;
	c->nb.notifier_call = power_event;
	ret = dev_pm_genpd_add_notifier(c->dev, &c->nb);
	if (ret)
		goto out;
	pd = pd_to_genpd(c->dev->pm_domain);
	if (pd->flags & GENPD_FLAG_IRQ_SAFE) {
		dev_pm_genpd_remove_notifier(c->dev);
		ret = -EINVAL;
		goto out;
	}
	/* Serialize the boot snapshot with PRE_ON/OFF, without nesting the
	 * DDR register mutex around ICC. An already active display may have
	 * no subsequent transition for the entire uptime.
	 */
	mutex_lock(&c->transition);
	if (!c->seen) {
		bool active = READ_ONCE(pd->status) != GENPD_STATE_OFF;

		ret = reserve_path(c - clients, active);
		mutex_lock(&lock);
		c->busy = active;
		mutex_unlock(&lock);
	}
	mutex_unlock(&c->transition);
	if (ret)
		dev_pm_genpd_remove_notifier(c->dev);
out:
	device_unlock(c->dev);
	if (ret)
		put_device(c->dev);
	return ret;
}

static int start(void)
{
	int i, n = 0, ret = -ENOMEM;
	u32 v;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	if (!request_mem_region(0x10012000, SZ_4K, "cannon-ddr"))
		return -EBUSY;
	rc = ioremap(0x10012000, SZ_4K);
	spm = ioremap(0x10006000, SZ_4K);
	phy = ioremap(0x10238000, SZ_8K);
	nao = ioremap(0x10236000, SZ_4K);
	if (!rc || !spm || !phy || !nao)
		goto out;
	ret = preflight();
	if (ret)
		goto out;
	for (; n < ARRAY_SIZE(clients); n++) {
		ret = attach(&clients[n]);
		if (ret) {
			if (ret == -ENODEV)
				ret = -EPROBE_DEFER;
			goto out;
		}
	}
	pmic_read = symbol_get(cannon_pmic_read16);
	if (!pmic_read) {
		ret = -EPROBE_DEFER;
		goto out;
	}
	ret = register_reboot_notifier(&shutdown_nb);
	if (ret) {
		symbol_put(cannon_pmic_read16);
		goto out;
	}
	mutex_lock(&lock);
	/* First pin the highest voltage and rate. */
	request(MAX_REQ);
	if (fw(0, 0) || fw(1, COMMON) ||
	    readl_poll_timeout(spm + SPM_FLAGS, v, v == COMMON, 10, 5000)) {
		pr_err("cannon-ddr: firmware did not accept DVFS mode\n");
		WRITE_ONCE(fault, true);
		goto keep;
	}

	writel(0, rc + 0xc8);
	for (i = 0; i < ARRAY_SIZE(config); i++)
		writel(config[i].value, rc + config[i].offset);
	request(MAX_REQ);
	writel(1, rc + FORCE);
	writel(0x6698444b, rc);
	writel(0x6698054b, rc);
	writel(0, rc + FORCE);
	if (!vote(false) && !fault) {
		bw_owned = !readl(rc + SW_GPU) && !readl(rc + SW_MM);
		WRITE_ONCE(running, true);
		program_bw();
		WRITE_ONCE(bw_ready, true);
		schedule_work(&refresh_work);
		queue_delayed_work(system_freezable_wq, &emi_work, HZ);
		mod_delayed_work(system_dfl_wq, &idle_work, HZ);
	}
keep:
	/* Once the shared memory controller is touched, retain ownership. */
	mutex_unlock(&lock);
	return 0;
out:
	while (n--) {
		device_lock(clients[n].dev);
		dev_pm_genpd_remove_notifier(clients[n].dev);
		device_unlock(clients[n].dev);
		reserve_path(n, false);
		put_device(clients[n].dev);
	}
	if (nao)
		iounmap(nao);
	if (phy)
		iounmap(phy);
	if (spm)
		iounmap(spm);
	if (rc)
		iounmap(rc);
	release_mem_region(0x10012000, SZ_4K);
	return ret;
}
/* Consumers and the PMIC provider are loaded after rootfs handoff. */
static void start_workfn(struct work_struct *work)
{
	static unsigned int attempts;
	int ret = start();

	if (ret == -EPROBE_DEFER && ++attempts < 12) {
		mod_delayed_work(system_dfl_wq, to_delayed_work(work), 5 * HZ);
		return;
	}
	if (ret)
		pr_warn("cannon-ddr: retaining boot settings (%d)\n", ret);
}
static DECLARE_DELAYED_WORK(start_work, start_workfn);

static int __init cannon_ddr_init(void)
{
	if (enable && of_machine_is_compatible("xiaomi,cannon")) {
		int ret;

		for (int i = 0; i < ARRAY_SIZE(clients); i++)
			mutex_init(&clients[i].transition);
		ret = register_fabric();

		if (ret)
			pr_warn("cannon-ddr: using direct domain votes (%d)\n", ret);
		mod_delayed_work(system_dfl_wq, &start_work, 30 * HZ);
	}
	return 0;
}
late_initcall(cannon_ddr_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 DDR bandwidth votes for Cannon");
