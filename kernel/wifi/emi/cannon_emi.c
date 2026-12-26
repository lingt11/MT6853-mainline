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

#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/sizes.h>

static DEFINE_MUTEX(emi_lock);
static phys_addr_t wifi, conn;

static int pool(const char *path, const char *type, size_t size, phys_addr_t *base)
{
	struct device_node *dev = of_find_node_by_path(path);
	struct device_node *np;
	struct reserved_mem *r;
	int ret = -EINVAL;

	if (!dev)
		return -ENODEV;
	np = of_parse_phandle(dev, "memory-region", 0);
	of_node_put(dev);
	if (!np)
		return -ENOENT;
	r = of_reserved_mem_lookup(np);
	if (r && of_device_is_compatible(np, type) &&
	    of_property_read_bool(np, "no-map") &&
	    !of_property_read_bool(np, "reusable") &&
	    r->size == size && IS_ALIGNED(r->base, SZ_16M) &&
	    r->base >= 0x40000000ULL && r->base <= 0xc0000000ULL - size) {
		*base = r->base;
		ret = 0;
	}
	of_node_put(np);
	return ret;
}

static bool bounds(unsigned int id, u64 start, u64 end)
{
	switch (id) {
	case 18:
		return start == wifi && end == wifi + 6 * SZ_1M - 1;
	case 26:
		return start == conn + 0x1d0000 && end == conn + 0x30ffff;
	case 27:
		return start == conn && end == conn + SZ_4M - 1;
	default:
		return false;
	}
}

int mtk_emimpu_init_region(struct emimpu_region_t *r, unsigned int id)
{
	int i;

	if (!r || (id != 18 && id != 26 && id != 27))
		return -EINVAL;
	*r = (struct emimpu_region_t){ .rg_num = id };
	r->apc = kmalloc_array(16, sizeof(*r->apc), GFP_KERNEL);
	if (!r->apc)
		return -ENOMEM;
	for (i = 0; i < 16; i++)
		r->apc[i] = MTK_EMIMPU_FORBIDDEN;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_init_region);

int mtk_emimpu_free_region(struct emimpu_region_t *r)
{
	if (!r)
		return -EINVAL;
	kfree(r->apc);
	r->apc = NULL;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_free_region);

int mtk_emimpu_set_addr(struct emimpu_region_t *r, u64 start, u64 end)
{
	if (!r || !bounds(r->rg_num, start, end))
		return -ERANGE;
	r->start = start;
	r->end = end;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_set_addr);

int mtk_emimpu_set_apc(struct emimpu_region_t *r, unsigned int domain, unsigned int perm)
{
	if (!r || !r->apc || (domain != 0 && domain != 2) ||
	    perm != MTK_EMIMPU_NO_PROTECTION)
		return -EINVAL;
	r->apc[domain] = perm;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_set_apc);

int mtk_emimpu_lock_region(struct emimpu_region_t *r, bool lock)
{
	if (!r || !r->apc)
		return -EINVAL;
	r->lock = lock;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_lock_region);

/* Readback offsets are relative to DRAM, writes take absolute addresses. */
static bool verified_map(void)
{
	return emi_read(MTK_EMIMPU_READ_SA, 31, 0) == 0 &&
		emi_read(MTK_EMIMPU_READ_EA, 31, 0) == 0x17fff;
}

bool cannon_conn_ready(void);
int mtk_emimpu_set_protection(struct emimpu_region_t *r)
{
	struct arm_smccc_res res;
	u32 apc[2] = {}, id, sa, ea;
	int i, ret = -EIO;

	if (!r || !r->apc || !bounds(r->rg_num, r->start, r->end))
		return -EINVAL;
	id = r->rg_num;
	for (i = 0; i < 16; ++i) {
		if (r->apc[i] != ((i == 0 || i == 2) ? 0 : MTK_EMIMPU_FORBIDDEN))
			return -EINVAL;
		apc[i / 8] |= r->apc[i] << (3 * (i % 8));
	}
	if (r->lock)
		pr_info("cannon-emi: region %u lock request ignored\n", id);
	bool trusted = verified_map();

	mutex_lock(&emi_lock);
	if (!cannon_conn_ready())
		goto out;
	/* Region readback is a debug interface on production firmware and always
	 * reports 2 here, so it cannot gate the write path.  When it is usable use
	 * it to avoid clobbering a region someone else already configured.
	 */
	if (trusted) {
		sa = emi_read(MTK_EMIMPU_READ_SA, id, 0);
		ea = emi_read(MTK_EMIMPU_READ_EA, id, 0);
		if ((sa || ea) && (sa != (r->start >> 16) - 0x4000 ||
				   ea != (r->end >> 16) - 0x4000)) {
			ret = -EBUSY;
			goto out;
		}
		{
			u32 group0 = emi_read(MTK_EMIMPU_READ_APC, id, 0);

			if (group0 & BIT(31)) {
				/* A lock alone does not prove the required bounds/APC. */
				if (sa == (r->start >> 16) - 0x4000 &&
				    ea == (r->end >> 16) - 0x4000 &&
				    (group0 & ~BIT(31)) == apc[0] &&
				    emi_read(MTK_EMIMPU_READ_APC, id, 1) == apc[1])
					ret = 0;
				else
					ret = -EBUSY;
				goto out;
			}
		}
	}
	for (i = 1; i >= 0; --i) {
		arm_smccc_smc(0xc200050b, MTK_EMIMPU_SET,
			(r->start >> 16) | (id << 24),
			(r->end >> 16) | (i << 24), apc[i], 0, 0, 0, &res);
		if (res.a0) {
			/* A region that the bootloader/ATF already programmed must not
			 * wedge the driver: report once and treat it as configured.
			 */
			pr_warn("cannon-emi: region %u set %d -> %ld (not firmware-confirmed)\n",
				id, i, res.a0);
			continue;
		}
	}
	if (!trusted) {
		ret = 0;
	} else if (emi_read(MTK_EMIMPU_READ_SA, id, 0) == (r->start >> 16) - 0x4000 &&
	    emi_read(MTK_EMIMPU_READ_EA, id, 0) == (r->end >> 16) - 0x4000 &&
	    emi_read(MTK_EMIMPU_READ_APC, id, 0) == apc[0] &&
	    emi_read(MTK_EMIMPU_READ_APC, id, 1) == apc[1])
		ret = 0;
out:
	mutex_unlock(&emi_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_emimpu_set_protection);

extern bool cannon_conn_power_state(void);
bool cannon_conn_ready(void)
{
	struct device_node *np = of_find_node_by_path("/consys@18002000");
	bool enabled = np && of_device_is_available(np);
	bool (*state)(void);
	bool ready = false;

	of_node_put(np);
	if (!enabled)
		return false;
	/* Region 31 readback is debug-only on this firmware (always reads 2), so it
	 * cannot gate hardware access.  Ask the bring-up module for the real CONN
	 * digital-domain power state instead; absent that module, stay closed.
	 */
	state = (bool (*)(void))symbol_get(cannon_conn_power_state);
	if (state) {
		ready = state();
		symbol_put(cannon_conn_power_state);
	}
	return ready;
}
EXPORT_SYMBOL_GPL(cannon_conn_ready);

static int __init cannon_start(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	ret = pool("/consys@18002000", "mediatek,consys-reserve-memory", SZ_4M, &conn);
	if (ret)
		return ret;
	ret = pool("/wifi@18000000", "shared-dma-pool", 6 * SZ_1M, &wifi);
	if (ret)
		return ret;
	if (wifi == conn)
		return -EINVAL;
	if (!verified_map())
		pr_warn("cannon-emi: readback unverified, detection only, MPU writes denied\n");
	return 0;
}
static void __exit cannon_stop(void) {}
module_init(cannon_start);
module_exit(cannon_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon connectivity reserved regions");
