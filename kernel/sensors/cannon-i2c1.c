// SPDX-License-Identifier: GPL-2.0-only
/* Cannon I2C1 and I2C6. PIO only, no generic bus discovery. */
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include "cannon-clocks.h"

struct sensor_bus {
	struct i2c_adapter adap;
	void __iomem *io, *gpio;
	struct clk *leaf;
	bool amp;
};

static int check_msg(struct sensor_bus *b, struct i2c_msg *m, int n)
{
	if ((n != 1 && n != 2) || (m[0].flags & ~I2C_M_DMA_SAFE) ||
	    (b->amp ? (m[0].addr != 0x58 && m[0].addr != 0x59) :
	     (m[0].addr != 0x46 && m[0].addr != 0x0c)))
		return -EOPNOTSUPP;
	if (n == 1)
		return m[0].len >= 2 && m[0].len <= 8 ? 0 : -EOPNOTSUPP;
	return m[0].len == 1 && m[1].addr == m[0].addr && m[1].len &&
	       m[1].len <= 8 && (m[1].flags & ~I2C_M_DMA_SAFE) == I2C_M_RD ?
	       0 : -EOPNOTSUPP;
}

/* Poll the dedicated FIFO. Keep the board's open-drain and pad settings. */
static int sensor_fifo(void __iomem *io, struct i2c_msg *m, int n)
{
	static const u8 off[] = { 8, 4, 16, 20, 24, 32, 40, 44, 48, 0x44, 0x48 };
	u16 old[ARRAY_SIZE(off)], irq, v;
	int i, ret;

	if (readw(io + 0x24) || readw(io + 12) ||
	    (readw(io + 0x34) != 0x93 && readw(io + 0x34) != 0))
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(off); i++)
		old[i] = readw(io + off[i]);
	writew(0, io + 8);
	writew(1, io + 0x38);
	writew(n == 2 ? 0x3a : 0x28, io + 16);
	writew(0x8001, io + 40);
	writew(0, io + 48);
	writew(4, io + 0x48);
	writew(0x33f, io + 32);
	writew(0xff, io + 44);
	writew(m[0].addr << 1, io + 4);
	writew(m[0].len, io + 20);
	writew(n, io + 24);
	writew(n == 2 ? m[1].len : 0, io + 0x44);
	for (i = 0; i < m[0].len; i++)
		writew(m[0].buf[i], io);
	writew(1, io + 0x24);
	ret = readw_poll_timeout(io + 12, irq, irq & 0x12f, 10, 15000);
	if (readw_poll_timeout(io + 0x24, v, !v, 5, 2000)) {
		writew(1, io + 0x50);
		ret = -ETIMEDOUT;
	} else if (!ret) {
		if (irq & 6)
			ret = -ENXIO;
		else if ((irq & 0x12f) != 1)
			ret = -EIO;
		else if (n == 2)
			for (i = 0; i < m[1].len; i++)
				m[1].buf[i] = readw(io) & 255;
	}
	writew(1, io + 0x38);
	writew(readw(io + 12) & 0x1ff, io + 12);
	for (i = ARRAY_SIZE(off) - 1; i >= 0; i--)
		writew(old[i], io + off[i]);
	return ret ? ret : n;
}

static int sensor_xfer(struct i2c_adapter *adap, struct i2c_msg *msg, int n)
{
	struct sensor_bus *b = i2c_get_adapdata(adap);
	u32 lines = 3U << (b->amp ? 13 : 3);
	u32 mode;
	int ret = check_msg(b, msg, n);

	if (ret)
		return ret;
	mode = b->amp ? readl(b->gpio + 0x3d0) >> 20 : readl(b->gpio + 0x3c0) >> 12;
	if ((mode & 255) != 0x11 ||
	    (readl(b->gpio + 0x230) & lines) != lines)
		return -EBUSY;
	ret = clk_prepare_enable(b->leaf);
	if (ret)
		return ret;
	ret = sensor_fifo(b->io, msg, n);
	clk_disable_unprepare(b->leaf);
	return ret;
}

static u32 sensor_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C | I2C_FUNC_SMBUS_BYTE_DATA | I2C_FUNC_SMBUS_WORD_DATA;
}

static const struct i2c_algorithm sensor_algo = {
	.xfer = sensor_xfer,
	.functionality = sensor_func,
};

static const struct i2c_adapter_quirks sensor_quirks = {
	.flags = I2C_AQ_COMB_WRITE_THEN_READ | I2C_AQ_NO_ZERO_LEN,
	.max_num_msgs = 2,
	.max_write_len = 8,
	.max_read_len = 1,
	.max_comb_1st_msg_len = 1,
	.max_comb_2nd_msg_len = 8,
};

static int sensor_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	struct sensor_bus *b;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853") ||
	    !res || resource_size(res) != 4096 ||
	    (res->start != 0x11d20000 && res->start != 0x11f00000))
		return -ENODEV;
	ret = cannon_devm_top_clk(dev, CLK_TOP_I2C_SEL, 124800000);
	if (ret)
		return ret;
	b = devm_kzalloc(dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->io = devm_ioremap_resource(dev, res);
	if (IS_ERR(b->io))
		return PTR_ERR(b->io);
	b->amp = res->start == 0x11f00000;

	ret = cannon_bus_gate(dev, &b->leaf, b->amp ? 7 : 4);
	if (ret)
		return ret;
	b->gpio = devm_ioremap(dev, 0x10005000, 4096);
	if (!b->gpio)
		return -ENOMEM;
	b->adap.owner = THIS_MODULE;
	b->adap.algo = &sensor_algo;
	b->adap.quirks = &sensor_quirks;
	b->adap.dev.parent = dev;
	b->adap.dev.of_node = dev->of_node;
	strscpy(b->adap.name, b->amp ? "Cannon amp I2C6" : "Cannon sensor I2C1", sizeof(b->adap.name));
	i2c_set_adapdata(&b->adap, b);
	return devm_i2c_add_adapter(dev, &b->adap);
}

static const struct of_device_id sensor_match[] = {
	{ .compatible = "xiaomi,cannon-i2c1" },
	{ .compatible = "xiaomi,cannon-i2c6" },
	{}
};
MODULE_DEVICE_TABLE(of, sensor_match);
static struct platform_driver sensor_driver = {
	.probe = sensor_probe,
	.driver = { .name = "cannon-fifo", .of_match_table = sensor_match },
};
module_platform_driver(sensor_driver);
MODULE_DESCRIPTION("Cannon I2C1 and I2C6");
MODULE_LICENSE("GPL");
