/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_KBASE_PROVIDER_STAGE_H
#define CANNON_KBASE_PROVIDER_STAGE_H

#include <linux/clk-provider.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/of.h>
#include <linux/pm_domain.h>

struct cannon_kbase_provider_stage {
	struct generic_pm_domain pd;
	struct clk_hw *fixed;
	bool attempted;
	bool domain_retained;
	bool providers_registered;
};

/*
 * Built-in private owner only. Caller serializes this one-shot and retains
 * stage and the physical lease for the boot, on any result. Before calling,
 * prove same-owner physical ON and rate, and that pd_node is the unique
 * private provider with no available consumers. A fixed CCF rate merely
 * represents that observed rate; this function never powers or probes GPU.
 * This function never applies a GPU-node overlay.
 */
static inline int cannon_kbase_stage_providers(
	struct cannon_kbase_provider_stage *stage, struct device_node *pd_node,
	unsigned long verified_hz)
{
	int ret;

	if (!stage || !pd_node || !verified_hz)
		return -EINVAL;
	if (stage->attempted)
		return -EALREADY;
	stage->attempted = true;

	stage->pd.name = "cannon-kbase-mfg";
	stage->pd.flags = GENPD_FLAG_ALWAYS_ON | GENPD_FLAG_NO_SYNC_STATE;
	/* The owner, not genpd, established and retains physical ON. */
	ret = pm_genpd_init(&stage->pd, NULL, false);
	if (ret)
		return ret;
	stage->domain_retained = true;

	stage->fixed = clk_hw_register_fixed_rate(NULL, "cannon-kbase-fixed",
						 NULL, 0, verified_hz);
	if (IS_ERR(stage->fixed)) {
		ret = PTR_ERR(stage->fixed);
		stage->fixed = NULL;
		goto remove_pd;
	}

	ret = of_genpd_add_provider_simple(pd_node, &stage->pd);
	if (ret)
		goto unregister_fixed;

	ret = of_clk_add_hw_provider(pd_node, of_clk_hw_simple_get, stage->fixed);
	if (ret)
		goto delete_domain_provider;

	stage->providers_registered = true;
	return 0;

delete_domain_provider:
	of_genpd_del_provider(pd_node);
unregister_fixed:
	clk_hw_unregister_fixed_rate(stage->fixed);
	stage->fixed = NULL;
remove_pd:
	/* A removal error never releases caller-owned storage or hardware. */
	if (!pm_genpd_remove(&stage->pd))
		stage->domain_retained = false;
	return ret;
}

#endif /* CANNON_KBASE_PROVIDER_STAGE_H */
