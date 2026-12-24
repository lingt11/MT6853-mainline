// SPDX-License-Identifier: GPL-2.0-only
/* Single mode-0 GPIO transport for Cannon kernels built without CONFIG_SPI.
 * Regmap serializes transfers. All four lines are local, non-sleeping GPIOs.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include "bmi270.h"

struct imu_bus {
	struct gpio_desc *cs, *clk, *mosi, *miso;
};

static int shift_byte(struct imu_bus *bus, u8 out, bool read)
{
	int value = 0;

	for (int i = 7; i >= 0; --i) {
		int bit = 0;

		gpiod_set_value(bus->mosi, !!(out & BIT(i)));
		ndelay(200);
		gpiod_set_value(bus->clk, 1);
		ndelay(200);
		if (read)
			bit = gpiod_get_value(bus->miso);
		gpiod_set_value(bus->clk, 0);
		if (bit < 0)
			return bit;
		value = (value << 1) | bit;
	}
	return value;
}

static int imu_read(void *ctx, const void *reg, size_t len, void *dst, size_t n)
{
	struct imu_bus *bus = ctx;
	u8 *p = dst;
	int v = 0;

	if (len != 1)
		return -EINVAL;
	gpiod_set_value(bus->cs, 1);
	shift_byte(bus, *(const u8 *)reg | BIT(7), false);
	shift_byte(bus, 0, false); /* SPI dummy byte */
	while (n--) {
		v = shift_byte(bus, 0, true);
		if (v < 0)
			break;
		*p++ = v;
	}
	gpiod_set_value(bus->cs, 0);
	udelay(2);
	return v < 0 ? v : 0;
}

static int imu_write(void *ctx, const void *buf, size_t n)
{
	struct imu_bus *bus = ctx;
	const u8 *p = buf;

	if (n < 2 || (*p & BIT(7)))
		return -EINVAL;
	gpiod_set_value(bus->cs, 1);
	for (size_t i = 0; i < n; i++) {
		shift_byte(bus, p[i], false);
		if (!(i & 127))
			cond_resched();
	}
	gpiod_set_value(bus->cs, 0);
	usleep_range(450, 600);
	return 0;
}

static const struct regmap_bus transport = {
	.read = imu_read,
	.write = imu_write,
};

static const struct regmap_config config = {
	.reg_bits = 8,
	.val_bits = 8,
};

static const struct bmi270_chip_info bmi220_chip_info = {
	.name = "bmi220",
	.chip_id = 0x26,
	.fw_name = "cannon-bmi220.fw",
};

static int imu_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct imu_bus *bus;
	struct regmap *map;
	unsigned int id;
	int ret;

	bus = devm_kzalloc(dev, sizeof(*bus), GFP_KERNEL);
	if (!bus)
		return -ENOMEM;
#define GET_LINE(key, flags) do { \
	bus->key = devm_gpiod_get(dev, #key, flags); \
	if (IS_ERR(bus->key)) \
		return PTR_ERR(bus->key); \
	if (gpiod_cansleep(bus->key)) \
		return -EINVAL; \
} while (0)
	GET_LINE(cs, GPIOD_OUT_LOW);
	GET_LINE(clk, GPIOD_OUT_LOW);
	GET_LINE(mosi, GPIOD_OUT_LOW);
	GET_LINE(miso, GPIOD_IN);
#undef GET_LINE
	map = devm_regmap_init(dev, &transport, bus, &config);
	if (IS_ERR(map))
		return PTR_ERR(map);
	/* First CS rising edge selects SPI. Require two matching IDs before writes. */
	for (int i = 0; i < 3; i++) {
		ret = regmap_read(map, 0, &id);
		if (ret)
			return ret;
		if (i && id != bmi220_chip_info.chip_id)
			return dev_err_probe(dev, -ENODEV, "unexpected IMU ID %#x\n", id);
		usleep_range(500, 800);
	}
	dev_info(dev, "BMI220 ID %#x\n", id);
	return bmi270_core_probe(dev, map, &bmi220_chip_info);
}

static const struct of_device_id imu_of[] = {
	{ .compatible = "xiaomi,cannon-imu" }, {}
};
MODULE_DEVICE_TABLE(of, imu_of);
static struct platform_driver imu_driver = {
	.driver = {
		.name = "cannon-imu",
		.of_match_table = imu_of,
		.pm = &bmi270_core_pm_ops,
	},
	.probe = imu_probe,
};
module_platform_driver(imu_driver);
MODULE_DESCRIPTION("Cannon BMI220 GPIO transport");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("IIO_BMI270");
