// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/spi/spi.h>
#include "bmi270.h"

/* Keep CS asserted across FIFO-sized chunks, including the init image. */
static int bmi_write(void *ctx, const void *data, size_t len)
{
	struct spi_transfer *xf;
	unsigned int n = DIV_ROUND_UP(len, 32);
	int ret;

	xf = kcalloc(n, sizeof(*xf), GFP_KERNEL);
	if (!xf)
		return -ENOMEM;
	for (unsigned int i = 0; i < n; i++) {
		xf[i].tx_buf = (const u8 *)data + i * 32;
		xf[i].len = min_t(size_t, len - i * 32, 32);
	}
	ret = spi_sync_transfer(ctx, xf, n);
	kfree(xf);
	usleep_range(450, 600);
	return ret;
}

static int bmi_read(void *ctx, const void *reg, size_t size, void *buf, size_t len)
{
	u8 cmd[] = { *(const u8 *)reg | BIT(7), 0 };

	return spi_write_then_read(ctx, cmd, sizeof(cmd), buf, len);
}

static const struct regmap_bus bus = { .read = bmi_read, .write = bmi_write };
static const struct regmap_config config = { .reg_bits = 8, .val_bits = 8 };
static const struct bmi270_chip_info info = {
	.name = "bmi220", .chip_id = 0x26, .fw_name = "cannon-bmi220.fw",
};

static int bmi_probe(struct spi_device *spi)
{
	struct regmap *map = devm_regmap_init(&spi->dev, &bus, spi, &config);
	unsigned int id;
	int ret;

	if (IS_ERR(map))
		return PTR_ERR(map);
	/* The first CS rising edge selects SPI. */
	for (int i = 0; i < 3; i++) {
		ret = regmap_read(map, 0, &id);
		if (ret)
			return ret;
		if (i && id != info.chip_id)
			return dev_err_probe(&spi->dev, -ENODEV, "unexpected IMU ID %#x\n", id);
		usleep_range(500, 800);
	}
	return bmi270_core_probe(&spi->dev, map, &info);
}

static const struct of_device_id matches[] = {
	{ .compatible = "xiaomi,cannon-bmi220" }, {}
};
MODULE_DEVICE_TABLE(of, matches);
static const struct spi_device_id ids[] = { { "cannon-bmi220" }, {} };
MODULE_DEVICE_TABLE(spi, ids);
static struct spi_driver bmi_driver = {
	.driver = {
		.name = "cannon-bmi220",
		.of_match_table = matches,
		.pm = &bmi270_core_pm_ops,
	},
	.id_table = ids,
	.probe = bmi_probe,
};
module_spi_driver(bmi_driver);
MODULE_DESCRIPTION("Cannon BMI220 on MediaTek SPI2");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("IIO_BMI270");
