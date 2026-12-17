// SPDX-License-Identifier: GPL-2.0-only
/* CONSYS bring-up for MT6853 cannon: platform device + digital domain power.
 *
 * Two problems are handled here, both kept out of the boot device tree so the
 * work can be iterated on a running phone:
 *
 *  1. /consys@18002000 is disabled in the mainline DT, so the ported connsys
 *     driver never gets a platform device.  An overlay flips the node to okay
 *     and the platform bus notifier then creates the device.
 *  2. The driver's own power sequence needs the CONN digital domain up.  The
 *     register sequence below is the one validated on this phone by the
 *     reset-held digital test (SPM request/ack + CONN_INFRA bus protection).
 *
 * Every path - successful unload, failed probe, or a state left dirty by an
 * earlier attempt - goes back through digital_off(), so the block returns to
 * its idle state (power=0x12, MCU in reset) and no reboot is needed between
 * iterations.  The MCU is deliberately kept in reset here: firmware staging
 * and the WMT patch handshake run first, and only the vendor power path may
 * release it.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/clk.h>
#include <linux/clkdev.h>
#include <linux/clk-provider.h>
#include <dt-bindings/clock/mt8192-clk.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include "conn.inc"

#define CONSYS_PATH "/consys@18002000"
#define CONSYS_DEV  "18002000.consys"
#define A_BITS (BIT(13) | BIT(18))
#define B_BIT  BIT(14)
#define C_BIT  BIT(10)
#define IDLE_POWER 0x12

static bool power = true;
module_param(power, bool, 0400);

static void __iomem *infra, *spm, *rgu, *id;
static struct clk_hw hw[2];
static struct clk_lookup *cl[2];
static struct clk *ccif_clk;
static struct clk_lookup *ccif_lookup;
static struct platform_device *pdev;
static int overlay, nclk;
static bool powered, touched;

static bool conn_power_on(void)
{
	return !!(readl(spm + 0x16c) & readl(spm + 0x170) & BIT(1));
}

bool cannon_conn_power_state(void);
bool cannon_conn_power_state(void)
{
	return conn_power_on();
}
EXPORT_SYMBOL_GPL(cannon_conn_power_state);

static int conn_prepare(struct clk_hw *h) { return conn_power_on() ? 0 : -EHOSTDOWN; }
static void no_unprepare(struct clk_hw *h) { }
static int conn_is_on(struct clk_hw *h) { return conn_power_on(); }

static const struct clk_ops ops[] = {
	{ .prepare = conn_prepare, .unprepare = no_unprepare, .is_prepared = conn_is_on },
};

static void power_change(u32 set, u32 clear)
{
	writel((readl(spm + 0x304) & ~clear) | set, spm + 0x304);
	readl(spm + 0x304);
}

static int wait_bits(void __iomem *reg, u32 mask, u32 target)
{
	u32 v;

	return readl_poll_timeout(reg, v, (v & mask) == target, 5, 20000);
}

static void dump(const char *tag)
{
	pr_info("cannon-conn: %s power=%#x req=%#x/%#x ack=%#x/%#x protect=%#x/%#x/%#x rgu=%#x ccif=%#x\n",
		tag, readl(spm + 0x304), readl(spm + 0x16c), readl(spm + 0x170),
		readl(infra + 0x228), readl(infra + 0x258),
		readl(infra + 0x2a4), readl(infra + 0x2ac), readl(infra + 0x2a0),
		readl(rgu + 0x18), readl(infra + 0xc8));
}

/* Full teardown: isolate the bus, drop the SPM request, restore the reset value.
 * Mirrors the verified reset-held digital test so the block always ends idle.
 */
static void digital_off(void)
{
	int err = 0;

	if (!touched) {
		powered = false;
		return;
	}
	writel(A_BITS, infra + 0x2a0);
	err |= wait_bits(infra + 0x228, A_BITS, A_BITS);
	writel(B_BIT, infra + 0x2a0);
	err |= wait_bits(infra + 0x228, B_BIT, B_BIT);
	writel(C_BIT, infra + 0x2a8);
	err |= wait_bits(infra + 0x258, C_BIT, C_BIT);
	if (err)
		pr_warn("cannon-conn: isolation incomplete\n");
	power_change(BIT(1), 0);
	power_change(BIT(4), 0);
	power_change(0, BIT(0));
	power_change(0, BIT(2));
	power_change(0, BIT(3));
	if (wait_bits(spm + 0x16c, BIT(1), 0) ||
	    wait_bits(spm + 0x170, BIT(1), 0))
		pr_warn("cannon-conn: off ack timeout, power=%#x\n", readl(spm + 0x304));
	writel((readl(rgu + 0x18) & 0xffefff) | 0x88000000, rgu + 0x18);
	touched = false;
	powered = false;
	dump("off");
}

/* Bring a block left half-on by an earlier attempt back to its idle state. */
static int normalize(void)
{
	u32 p = readl(spm + 0x304);

	if (p == IDLE_POWER && !conn_power_on())
		return 0;
	pr_info("cannon-conn: normalizing from power=%#x\n", p);
	touched = true;
	digital_off();
	return 0;
}

static int digital_on(void)
{
	u32 v = 0;
	int i;

	dump("entry");
	if (conn_power_on()) {
		powered = true;
		return 0;
	}
	if (!(readl(spm) & 1))
		return -EACCES;
	touched = true;
	writel((readl(rgu + 0x18) & 0xffffff) | 0x88001000, rgu + 0x18);
	if (!(readl(rgu + 0x18) & BIT(12))) {
		pr_err("cannon-conn: reset not confirmed\n");
		return -EIO;
	}
	power_change(BIT(2), 0);
	power_change(BIT(3), 0);
	if (wait_bits(spm + 0x16c, BIT(1), BIT(1)) ||
	    wait_bits(spm + 0x170, BIT(1), BIT(1))) {
		pr_err("cannon-conn: power request timed out\n");
		return -ETIMEDOUT;
	}
	power_change(0, BIT(4));
	power_change(0, BIT(1));
	power_change(BIT(0), 0);
	dump("after spm");
	writel(B_BIT, infra + 0x2a4);
	writel(C_BIT, infra + 0x2ac);
	writel(A_BITS, infra + 0x2a4);
	dump("after infra writes");
	if (wait_bits(infra + 0x228, A_BITS | B_BIT, 0) ||
	    wait_bits(infra + 0x258, C_BIT, 0)) {
		pr_err("cannon-conn: bus not ready\n");
		return -ETIMEDOUT;
	}
	udelay(20);
	for (i = 0; i < 10; i++) {
		v = readl(id + 0x10);
		if (v == 0x10090000)
			break;
		msleep(20);
	}
	if (v != 0x10090000) {
		pr_err("cannon-conn: CONN id %#x\n", v);
		return -ENODEV;
	}
	powered = true;
	pr_info("cannon-conn: digital on, id=%#x power=%#x ack=%#x/%#x\n",
		v, readl(spm + 0x304), readl(spm + 0x16c), readl(spm + 0x170));
	return 0;
}

static void cleanup(void)
{
	if (pdev) {
		/* of_platform_device_destroy() releases the reference it owns. */
		of_platform_device_destroy(&pdev->dev, NULL);
		pdev = NULL;
	}
	if (overlay) {
		of_overlay_remove(&overlay);
		overlay = 0;
	}
	if (ccif_lookup)
		clkdev_drop(ccif_lookup);
	if (ccif_clk)
		clk_put(ccif_clk);
	while (nclk) {
		--nclk;
		clkdev_drop(cl[nclk]);
		clk_hw_unregister(&hw[nclk]);
	}
	if (infra)
		iounmap(infra);
	if (spm)
		iounmap(spm);
	if (rgu)
		iounmap(rgu);
	if (id)
		iounmap(id);
	infra = spm = rgu = id = NULL;
}

/* MT6853/MT8192 infra bank 3 bit 28 (SET/CLR/STA 0xc0/c4/c8). */
static int register_ccif_clock(void)
{
	struct device_node *provider = of_find_node_by_path("/syscon@10001000");
	struct of_phandle_args args = {
		.np = provider, .args_count = 1, .args = { CLK_INFRA_CCIF4_AP },
	};
	int ret;

	if (!provider)
		return -ENODEV;
	if (!of_device_is_compatible(provider, "mediatek,mt8192-infracfg")) {
		of_node_put(provider);
		return -ENODEV;
	}
	ccif_clk = of_clk_get_from_provider(&args);
	of_node_put(provider);
	if (IS_ERR(ccif_clk)) {
		ret = PTR_ERR(ccif_clk);
		ccif_clk = NULL;
		return ret;
	}
	ccif_lookup = clkdev_create(ccif_clk, "ccif", CONSYS_DEV);
	return ccif_lookup ? 0 : -ENOMEM;
}

static int __init cannon_conn_init(void)
{
	static const char *const names[] = { "cannon-conn" };
	static const char *const ids[] = { "conn" };
	struct device_node *np;
	void *blob;
	int i, ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	np = of_find_node_by_path(CONSYS_PATH);
	if (!np)
		return -ENODEV;
	infra = ioremap(0x10001000, SZ_4K);
	spm = ioremap(0x10006000, SZ_4K);
	rgu = ioremap(0x10007000, SZ_4K);
	id = ioremap(0x180b1000, SZ_4K);
	ret = -ENOMEM;
	if (!infra || !spm || !rgu || !id)
		goto fail;
	for (i = 0; i < ARRAY_SIZE(names); ++i) {
		struct clk_init_data init = {
			.name = names[i], .ops = &ops[i], .flags = CLK_IGNORE_UNUSED,
		};
		hw[i].init = &init;
		ret = clk_hw_register(NULL, &hw[i]);
		if (ret)
			goto fail;
		cl[i] = clkdev_hw_create(&hw[i], ids[i], CONSYS_DEV);
		if (!cl[i]) {
			clk_hw_unregister(&hw[i]);
			ret = -ENOMEM;
			goto fail;
		}
		nclk++;
	}
	ret = register_ccif_clock();
	if (ret)
		goto fail;
	normalize();
	/* Drop a device left behind by an earlier attempt before re-applying. */
	pdev = of_find_device_by_node(np);
	if (pdev) {
		of_platform_device_destroy(&pdev->dev, NULL);
		put_device(&pdev->dev);
		pdev = NULL;
	}
	if (!of_device_is_available(np)) {
		blob = kmemdup(conn_dtbo, sizeof(conn_dtbo), GFP_KERNEL);
		if (!blob) {
			ret = -ENOMEM;
			goto fail;
		}
		ret = of_overlay_fdt_apply(blob, sizeof(conn_dtbo), &overlay, NULL);
		kfree(blob);
		if (ret)
			pr_info("cannon-conn: overlay %d\n", ret);
	}
	pdev = of_find_device_by_node(np);
	of_node_put(np);
	np = NULL;
	if (!pdev) {
		ret = -ENODEV;
		goto fail;
	}
	pr_info("cannon-conn: device %s present, bound=%d\n",
		dev_name(&pdev->dev), !!pdev->dev.driver);
	put_device(&pdev->dev);
	if (power) {
		ret = digital_on();
		if (ret)
			goto fail;
	}
	return 0;
fail:
	of_node_put(np);
	pr_err("cannon-conn: bring-up failed %d\n", ret);
	digital_off();
	cleanup();
	return ret;
}

static void __exit cannon_conn_exit(void)
{
	digital_off();
	cleanup();
}

module_init(cannon_conn_init);
module_exit(cannon_conn_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 cannon CONSYS platform device and digital power bring-up");
