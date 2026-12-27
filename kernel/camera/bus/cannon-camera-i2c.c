// SPDX-License-Identifier: GPL-2.0-only
/* Cannon camera control buses. PIO only, no generic bus discovery. */
#include "../camera.h"
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include "../../cannon-clocks.h"

struct cam_bus {
	struct i2c_adapter adap;
	void __iomem *io, *wrap, *gpio;
	bool power;
	u8 samsung, scl, gate;
};

static int check_msg(struct cam_bus *b, struct i2c_msg *m, int n)
{
	int addrlen;

	if ((n != 1 && n != 2) || (m[0].flags & ~I2C_M_DMA_SAFE))
		return -EOPNOTSUPP;
	if (b->samsung == 0x10 && m[0].addr == 0x0c) {
		u8 reg = m[0].buf[0];

		if (n == 2)
			return m[0].len == 1 && reg <= 7 && m[1].addr == 0x0c &&
			       m[1].len == 1 && (m[1].flags & ~I2C_M_DMA_SAFE) == I2C_M_RD ? 0 : -EOPNOTSUPP;
		if (reg == 3 && m[0].len == 3 && m[0].buf[1] < 4)
			return 0;
		if (m[0].len == 2 && ((reg == 2 && m[0].buf[1] <= 2) ||
		    (reg == 6 && m[0].buf[1] == 0x40) || (reg == 7 && m[0].buf[1] == 0x60)))
			return 0;
		return -EOPNOTSUPP;
	}
	/* Only OFILM shading records may use multi-byte FIFO reads. */
	if (n == 2 && !b->power && m[0].len == 2 &&
	    (m[0].addr == 0x50 || m[0].addr == 0x51) &&
	    (!b->samsung || m[0].addr == (b->samsung == 0x10 ? 0x50 : 0x51))) {
		u32 offset = (m[0].buf[0] << 8) | m[0].buf[1];

		if (offset >= 0x82 && offset + m[1].len <= 0x82 + 1874 &&
		    m[1].addr == m[0].addr && m[1].len && m[1].len <= 8 &&
		    (m[1].flags & ~I2C_M_DMA_SAFE) == I2C_M_RD)
			return 0;
	}
	if (n == 2 && m[0].len == 2 && !m[0].buf[0] && m[0].buf[1] <= 0x76 &&
	    ((b->samsung == 0x10 && m[0].addr == 0x50 && m[0].buf[1] >= 0x42) ||
	     (b->samsung == 0x2d && m[0].addr == 0x51 && m[0].buf[1] >= 0x62)))
		return m[1].addr == m[0].addr && m[1].len == 1 &&
		       (m[1].flags & ~I2C_M_DMA_SAFE) == I2C_M_RD ? 0 : -EOPNOTSUPP;
	if (b->samsung) {
		if (m[0].addr != b->samsung)
			return -EOPNOTSUPP;
		addrlen = 2;
	} else if (b->power && m[0].addr == 0x35)
		addrlen = 1;
	else if (!b->power && m[0].addr == 0x36)
		addrlen = 2;
	else if (!b->power && m[0].addr == 0x30)
		addrlen = 1;
	else if (!b->power && m[0].addr == 0x3c)
		addrlen = 1;
	else if (!b->power && n == 2 && (m[0].addr == 0x50 || m[0].addr == 0x51))
		addrlen = 2;
	else
		return -EOPNOTSUPP;
	if (b->samsung && n == 1)
		return m[0].len == 3 || m[0].len == 4 ? 0 : -EOPNOTSUPP;
	if (n == 1)
		return m[0].len == addrlen + 1 ? 0 : -EOPNOTSUPP;
	if (m[0].len != addrlen || m[1].addr != m[0].addr || m[1].len != 1 ||
	    (m[1].flags & ~I2C_M_DMA_SAFE) != I2C_M_RD)
		return -EOPNOTSUPP;
	return 0;
}

/* Poll the dedicated FIFO. Keep the board's open-drain and pad settings. */
static int cam_fifo(void __iomem *io, struct i2c_msg *m, int n)
{
	static const u8 off[] = { 8, 4, 16, 20, 24, 32, 40, 44, 48, 0x44, 0x48 };
	u16 old[ARRAY_SIZE(off)], irq, v;
	int i, ret;

	if (readw(io + 0x24) || readw(io + 12) ||
	    readw(io + 0x34) != 0x93 || readw(io + 8) != 0x1ff)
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

static int cam_xfer(struct i2c_adapter *adap, struct i2c_msg *msg, int n)
{
	struct cam_bus *b = i2c_get_adapdata(adap);
	u32 mask = BIT(b->gate);
	u32 lines = 3U << (b->scl % 32);
	u32 mode, gated, v;
	int ret = check_msg(b, msg, n);

	if (ret)
		return ret;
	mode = readl(b->gpio + 0x300 + 16 * (b->scl / 8)) >> (4 * (b->scl % 8));
	if ((mode & 255) != 0x11 ||
	    (readl(b->gpio + 0x200 + 16 * (b->scl / 32)) & lines) != lines)
		return -EBUSY;
	gated = readl(b->wrap + 0xe00) & mask;
	if (gated)
		writel(mask, b->wrap + 0xe04);
	ret = readl_poll_timeout(b->wrap + 0xe00, v, !(v & mask), 5, 1000);
	if (!ret)
		ret = cam_fifo(b->io, msg, n);
	if (gated) {
		writel(mask, b->wrap + 0xe08);
		readl(b->wrap + 0xe00);
	}
	return ret;
}

static u32 cam_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C;
}

static const struct i2c_algorithm cam_algo = {
	.xfer = cam_xfer,
	.functionality = cam_func,
};

static const struct i2c_adapter_quirks cam_quirks = {
	.flags = I2C_AQ_COMB_WRITE_THEN_READ | I2C_AQ_NO_ZERO_LEN,
	.max_num_msgs = 2,
	.max_write_len = 4,
	.max_read_len = 8,
	.max_comb_1st_msg_len = 2,
	.max_comb_2nd_msg_len = 8,
};

static int cam_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	struct cam_bus *b;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853") ||
	    !res || resource_size(res) != 4096 ||
	    (res->start != 0x11d02000 && res->start != 0x11d03000 &&
	     res->start != 0x11d21000 && res->start != 0x11d22000))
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
	if (res->start == 0x11d21000 || res->start == 0x11d22000) {
		bool main = res->start == 0x11d21000;

		b->samsung = main ? 0x10 : 0x2d;
		b->scl = main ? 101 : 105;
		b->gate = main ? 1 : 2;
		b->wrap = devm_ioremap(dev, 0x11d23000, 4096);
	} else {
		b->power = res->start == 0x11d03000;
		b->scl = b->power ? 141 : 113;
		b->gate = b->power ? 3 : 2;
		b->wrap = devm_ioremap(dev, 0x11d04000, 4096);
	}
	b->gpio = devm_ioremap(dev, 0x10005000, 4096);
	if (!b->wrap || !b->gpio)
		return -ENOMEM;
	b->adap.owner = THIS_MODULE;
	b->adap.algo = &cam_algo;
	b->adap.quirks = &cam_quirks;
	b->adap.dev.parent = dev;
	b->adap.dev.of_node = dev->of_node;
	snprintf(b->adap.name, sizeof(b->adap.name), "Cannon camera I2C%d", b->samsung ? 2 * b->gate : (b->power ? 9 : 8));
	i2c_set_adapdata(&b->adap, b);
	return devm_i2c_add_adapter(dev, &b->adap);
}

static const struct of_device_id cam_match[] = {
	{ .compatible = "xiaomi,cannon-camera-i2c" },
	{}
};
MODULE_DEVICE_TABLE(of, cam_match);
struct platform_driver cam_driver = {
	.probe = cam_probe,
	.driver = { .name = "cannon-camera-i2c", .of_match_table = cam_match },
};
MODULE_DESCRIPTION("Cannon camera control buses");
MODULE_LICENSE("GPL");
