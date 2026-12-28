// SPDX-License-Identifier: GPL-2.0
/* MT6853 secure-world ABI from MediaTek's 4.14 mt67xx-rng driver. */
#include <linux/arm-smccc.h>
#include <linux/hw_random.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>

#define CANNON_RND_SMC 0xc200026a
#define CANNON_RND_MAGIC 0x74726e67

/* hwrng core serializes reads. Fail closed on stuck firmware output. */
static u32 previous[4];
static bool failed;

static int cannon_read(struct hwrng *rng, void *dst, size_t max, bool wait)
{
	size_t done = 0;
	struct arm_smccc_res res;

	if (failed)
		return -EIO;
	while (max - done >= sizeof(previous)) {
		u32 sample[4];

		arm_smccc_smc(CANNON_RND_SMC, CANNON_RND_MAGIC, 0, 0, 0, 0, 0, 0, &res);
		sample[0] = res.a0;
		sample[1] = res.a1;
		sample[2] = res.a2;
		sample[3] = res.a3;
		if ((!sample[1] && !sample[2] && !sample[3]) ||
		    !memcmp(sample, previous, sizeof(sample)) ||
		    !memchr_inv(sample, 0xff, sizeof(sample))) {
			failed = true;
			return -EIO;
		}
		memcpy(previous, sample, sizeof(sample));
		memcpy(dst + done, sample, sizeof(sample));
		done += sizeof(sample);
	}
	return done;
}

static struct hwrng cannon_rng = {
	.name = "cannon-trng",
	.read = cannon_read,
	.quality = 1,
};

static int __init cannon_init(struct platform_device *pdev)
{
	u32 probe[32];
	int rc;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	rc = cannon_read(&cannon_rng, probe, sizeof(probe), true);
	memzero_explicit(probe, sizeof(probe));
	if (rc != sizeof(probe))
		return -EIO;
	rc = hwrng_register(&cannon_rng);
	if (!rc && cannon_rng.quality) {
		hwrng_unregister(&cannon_rng);
		return -EINVAL;
	}
	return rc;
}
static void cannon_exit(void)
{
	hwrng_unregister(&cannon_rng);
	memzero_explicit(previous, sizeof(previous));
}
static void cannon_remove(struct platform_device *pdev)
{
	cannon_exit();
}

static const struct of_device_id cannon_match[] = {
	{ .compatible = "xiaomi,cannon-trng" }, {}
};
MODULE_DEVICE_TABLE(of, cannon_match);

static struct platform_driver cannon_driver = {
	.driver = {
		.name = "cannon-trng",
		.of_match_table = cannon_match,
		.suppress_bind_attrs = true,
	},
	.remove = cannon_remove,
};
module_platform_driver_probe(cannon_driver, cannon_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon MT6853 secure firmware TRNG");
