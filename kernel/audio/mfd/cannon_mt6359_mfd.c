// SPDX-License-Identifier: GPL-2.0
// Minimal MT6359 audio codec MFD/regmap glue for Cannon using cannon_pmic read/write16.
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/mfd/mt6397/core.h>
#include <linux/export.h>

extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 addr, u16 data);

typedef int (*pmic_r16_t)(u16);
typedef int (*pmic_w16_t)(u16, u16);
static pmic_r16_t pmic_read16;
static pmic_w16_t pmic_write16;

static int cannon_reg_read(void *ctx, unsigned int reg, unsigned int *val)
{
    int ret = pmic_read16((u16)reg);
    if (ret < 0)
        return ret;
    *val = (unsigned int)ret;
    return 0;
}

static int cannon_reg_write(void *ctx, unsigned int reg, unsigned int val)
{
    return pmic_write16((u16)reg, (u16)val);
}

static const struct regmap_bus cannon_regmap_bus = {
    .reg_read = cannon_reg_read,
    .reg_write = cannon_reg_write,
    .reg_format_endian_default = REGMAP_ENDIAN_LITTLE,
    .val_format_endian_default = REGMAP_ENDIAN_LITTLE,
};

static const struct regmap_config cannon_regmap_config = {
    .reg_bits = 16,
    .val_bits = 16,
    .max_register = 0xffff,
    .cache_type = REGCACHE_NONE,
    .reg_format_endian = REGMAP_ENDIAN_LITTLE,
    .val_format_endian = REGMAP_ENDIAN_LITTLE,
};

struct cannon_audio_mfd {
    struct mt6397_chip chip;
    struct platform_device *codec;
};

static int cannon_audio_probe(struct platform_device *pdev)
{
    struct cannon_audio_mfd *mfd;
    struct regmap *regmap;
    int ret;

    pmic_read16 = symbol_get(cannon_pmic_read16);
    pmic_write16 = symbol_get(cannon_pmic_write16);
    if (!pmic_read16 || !pmic_write16) {
        dev_err(&pdev->dev, "cannon_pmic exports missing\n");
        if (pmic_read16) symbol_put(cannon_pmic_read16);
        if (pmic_write16) symbol_put(cannon_pmic_write16);
        pmic_read16 = NULL; pmic_write16 = NULL;
        return -EPROBE_DEFER;
    }

    mfd = devm_kzalloc(&pdev->dev, sizeof(*mfd), GFP_KERNEL);
    if (!mfd) {
        ret = -ENOMEM;
        goto err_put;
    }
    regmap = devm_regmap_init(&pdev->dev, &cannon_regmap_bus, NULL, &cannon_regmap_config);
    if (IS_ERR(regmap)) {
        ret = PTR_ERR(regmap);
        goto err_put;
    }
    mfd->chip.dev = &pdev->dev;
    mfd->chip.regmap = regmap;
    platform_set_drvdata(pdev, mfd);

    mfd->codec = platform_device_alloc("mt6359-sound", -1);
    if (!mfd->codec) {
        ret = -ENOMEM;
        goto err_put;
    }
    mfd->codec->dev.parent = &pdev->dev;
    ret = platform_device_add(mfd->codec);
    if (ret) {
        platform_device_put(mfd->codec);
        goto err_put;
    }
    dev_info(&pdev->dev, "MT6359 audio MFD ready\n");
    return 0;

err_put:
    symbol_put(cannon_pmic_read16);
    symbol_put(cannon_pmic_write16);
    pmic_read16 = NULL; pmic_write16 = NULL;
    return ret;
}

static void cannon_audio_remove(struct platform_device *pdev)
{
    struct cannon_audio_mfd *mfd = platform_get_drvdata(pdev);
    if (mfd && mfd->codec)
        platform_device_unregister(mfd->codec);
    if (pmic_read16) symbol_put(cannon_pmic_read16);
    if (pmic_write16) symbol_put(cannon_pmic_write16);
    pmic_read16 = NULL; pmic_write16 = NULL;
}

static const struct of_device_id cannon_audio_of_match[] = {
    { .compatible = "cannon,mt6359-audio" },
    { },
};
MODULE_DEVICE_TABLE(of, cannon_audio_of_match);

static struct platform_driver cannon_audio_driver = {
    .probe = cannon_audio_probe,
    .remove = cannon_audio_remove,
    .driver = {
        .name = "cannon-mt6359-audio",
        .of_match_table = cannon_audio_of_match,
    },
};
module_platform_driver(cannon_audio_driver);
MODULE_DESCRIPTION("Cannon MT6359 audio MFD glue");
MODULE_LICENSE("GPL");