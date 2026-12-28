// SPDX-License-Identifier: GPL-2.0
// Minimal MT6359 audio codec MFD/regmap glue for Cannon using the shared PMIF register map.
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/mfd/mt6397/core.h>
#include <linux/export.h>

extern struct regmap *cannon_pmic_regmap(void);

struct cannon_audio_mfd {
    struct mt6397_chip chip;
    struct platform_device *codec;
};

static int cannon_audio_probe(struct platform_device *pdev)
{
    struct cannon_audio_mfd *mfd;
    typeof(&cannon_pmic_regmap) get_map;
    int ret;

    mfd = devm_kzalloc(&pdev->dev, sizeof(*mfd), GFP_KERNEL);
    if (!mfd)
        return -ENOMEM;
    get_map = symbol_get(cannon_pmic_regmap);
    if (!get_map)
        return -EPROBE_DEFER;
    mfd->chip.dev = &pdev->dev;
    mfd->chip.regmap = get_map();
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
    symbol_put(cannon_pmic_regmap);
    return ret;
}

static void cannon_audio_remove(struct platform_device *pdev)
{
    struct cannon_audio_mfd *mfd = platform_get_drvdata(pdev);
    if (mfd && mfd->codec)
        platform_device_unregister(mfd->codec);
    symbol_put(cannon_pmic_regmap);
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