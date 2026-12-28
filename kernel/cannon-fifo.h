/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6853 I2C5/7. Only the board's byte and CRC transactions are supported. */
#include <linux/i2c.h>
#include <linux/pinctrl/machine.h>
#include <linux/pinctrl/consumer.h>

static const struct pinctrl_map fifo_pins[] = {
	PIN_MAP_MUX_GROUP_DEFAULT(CANNON_PORT, "10005000.pinctrl", CANNON_SCL, "func1"),
	PIN_MAP_MUX_GROUP_DEFAULT(CANNON_PORT, "10005000.pinctrl", CANNON_SDA, "func1"),
};
#include <linux/platform_device.h>
#include <linux/regmap.h>

static struct platform_device *fifo_dev;
static struct i2c_adapter fifo_adapter;
static bool fifo_live;
static struct i2c_client *clients[3];
static struct regmap *maps[3];
static const u8 targets[] = { CANNON_TARGETS };

static int fifo_idle(void)
{
	u16 state;

	return readw_poll_timeout(bus + 0x24, state, !(state & 1), 10, 2000);
}

static int fifo_xfer(struct i2c_adapter *a, struct i2c_msg *m, int n)
{
	static const u8 offsets[] = { 4, 8, 16, 20, 24, 32, 40, 44, 48, 0x44, 0x48 };
	u16 old[ARRAY_SIZE(offsets)], irq;
	bool rd = n == 2;
	int i, ret;

	if ((n != 1 && n != 2) || m[0].flags & ~I2C_M_DMA_SAFE ||
	    !memchr(targets, m[0].addr, sizeof(targets)) || m[0].addr > 127)
		return -EOPNOTSUPP;
	if (rd) {
		if (m[0].len != 1 || m[1].addr != m[0].addr ||
		    (m[1].flags & ~I2C_M_DMA_SAFE) != I2C_M_RD ||
		    m[1].len != (m[0].addr == 0x64 ? 2 : 1))
			return -EOPNOTSUPP;
	} else if (m[0].len != (m[0].addr == 0x64 ? 4 : 2)) {
		return -EOPNOTSUPP;
	}
	ret = clk_prepare_enable(leaf);
	if (ret)
		return ret;
	ret = fifo_idle();
	if (ret)
		goto out;
	for (i = 0; i < ARRAY_SIZE(old); i++)
		old[i] = readw(bus + offsets[i]);
	writew(0, bus + 8);
	writew(0x1ff, bus + 12);
	writew(1, bus + 0x38);
	writew(rd ? 0x3a : 0x28, bus + 16);
	writew(0x8001, bus + 40);
	writew(0, bus + 48);
	writew(4, bus + 0x48);
	writew(0x33f, bus + 32);
	writew(0xff, bus + 44);
	writew(m[0].addr << 1, bus + 4);
	writew(m[0].len, bus + 20);
	writew(n, bus + 24);
	writew(rd ? m[1].len : 0, bus + 0x44);
	for (i = 0; i < m[0].len; i++)
		writew(m[0].buf[i], bus);
	writew(1, bus + 0x24);
	ret = readw_poll_timeout(bus + 12, irq, irq & 0x12f, 10, 15000);
	if (fifo_idle()) {
		/* Exclusive, PIO-only controller. Never replay an uncertain write. */
		writew(1, bus + 0x50);
		udelay(10);
		ret = -ETIMEDOUT;
		if (fifo_idle())
			goto out;
	}
	if (!ret && (irq & 0x12f) != 1)
		ret = -EIO;
	if (!ret && rd)
		for (i = 0; i < m[1].len; i++)
			m[1].buf[i] = readw(bus) & 0xff;
	writew(irq & 0x1ff, bus + 12);
	if (ret)
		writew(1, bus + 0x38);
	for (i = ARRAY_SIZE(old) - 1; i >= 0; i--)
		writew(old[i], bus + offsets[i]);
out:
	clk_disable_unprepare(leaf);
	return ret ?: n;
}

static u32 fifo_caps(struct i2c_adapter *a)
{
	return I2C_FUNC_I2C;
}

static const struct i2c_algorithm fifo_algo = {
	.xfer = fifo_xfer, .functionality = fifo_caps,
};

static int client_read(void *data, unsigned int reg, unsigned int *value)
{
	struct i2c_client *c = data;
	u8 cmd = reg, buf[2];
	struct i2c_msg msg[] = {
		{ .addr = c->addr, .len = 1, .buf = &cmd },
		{ .addr = c->addr, .len = c->addr == 0x64 ? 2 : 1,
		  .flags = I2C_M_RD, .buf = buf },
	};
	int ret;

	for (int i = 0; i < 2; i++) {
		ret = i2c_transfer(c->adapter, msg, 2);
		if (ret != -ETIMEDOUT)
			break;
	}
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
#ifdef CANNON_LDO_CRC
	if (c->addr == 0x64 && buf[1] != ldo_crc(true, reg, buf[0]))
		return -EBADMSG;
#endif
	*value = buf[0];
	return 0;
}

static int client_write(void *data, unsigned int reg, unsigned int val)
{
	struct i2c_client *c = data;
	u8 buf[] = { reg, val, 0, 0 };
	int len = 2, ret;

#ifdef CANNON_LDO_CRC
	if (c->addr == 0x64) {
		buf[2] = ldo_crc(false, reg, val);
		len = 4;
	}
#endif
	ret = i2c_master_send(c, buf, len);
	return ret == len ? 0 : ret < 0 ? ret : -EIO;
}

static bool fifo_precious(struct device *dev, unsigned int reg)
{
	return true;
}

static const struct regmap_config fifo_config = {
	.reg_bits = 8, .val_bits = 8, .max_register = 255,
	.reg_read = client_read, .reg_write = client_write,
	.precious_reg = fifo_precious,
};

static int fifo_probe(struct platform_device *pdev)
{
	bus = devm_platform_ioremap_resource(pdev, 0);
	return PTR_ERR_OR_ZERO(bus);
}

static struct platform_driver fifo_driver = {
	.driver = { .name = CANNON_PORT, .suppress_bind_attrs = true },
};

static int fifo_map(resource_size_t base)
{
	struct resource res = DEFINE_RES_MEM(base, 4096);
	int ret;

	ret = pinctrl_register_mappings(fifo_pins, ARRAY_SIZE(fifo_pins));
	if (ret)
		return ret;
	fifo_dev = platform_device_register_simple(CANNON_PORT, -1, &res, 1);
	if (IS_ERR(fifo_dev)) {
		pinctrl_unregister_mappings(fifo_pins);
		return PTR_ERR(fifo_dev);
	}
	ret = platform_driver_probe(&fifo_driver, fifo_probe);
	if (ret) {
		platform_device_unregister(fifo_dev);
		pinctrl_unregister_mappings(fifo_pins);
	}
	return ret;
}

static void fifo_stop(void)
{
	for (int i = ARRAY_SIZE(targets) - 1; i >= 0; i--)
		if (!IS_ERR_OR_NULL(clients[i]))
			i2c_unregister_device(clients[i]);
	if (fifo_live)
		i2c_del_adapter(&fifo_adapter);
	platform_driver_unregister(&fifo_driver);
	platform_device_unregister(fifo_dev);
	pinctrl_unregister_mappings(fifo_pins);
}

static int fifo_start(void)
{
	int ret;

	fifo_adapter.owner = THIS_MODULE;
	fifo_adapter.algo = &fifo_algo;
	fifo_adapter.dev.parent = &fifo_dev->dev;
	strscpy(fifo_adapter.name, CANNON_PORT);
	ret = i2c_add_adapter(&fifo_adapter);
	if (ret)
		return ret;
	fifo_live = true;
	for (int i = 0; i < ARRAY_SIZE(targets); i++) {
		struct i2c_board_info info = { .addr = targets[i] };

		strscpy(info.type, CANNON_CHIP);
		clients[i] = i2c_new_client_device(&fifo_adapter, &info);
		if (IS_ERR(clients[i]))
			return PTR_ERR(clients[i]);
		maps[i] = devm_regmap_init(&clients[i]->dev, NULL, clients[i], &fifo_config);
		if (IS_ERR(maps[i]))
			return PTR_ERR(maps[i]);
	}
	return 0;
}

static int transfer_at(u8 addr, u8 reg, int value)
{
	unsigned int v;
	int ret;

	for (int i = 0; i < ARRAY_SIZE(targets); i++) {
		if (addr != targets[i])
			continue;
		if (value >= 0)
			return regmap_write(maps[i], reg, value);
		ret = regmap_read(maps[i], reg, &v);
		return ret ? ret : (int)v;
	}
	return -ENXIO;
}

static int transfer(u8 reg, int value)
{
	return transfer_at(targets[0], reg, value);
}

static int get_reg(u8 reg)
{
	return transfer(reg, -1);
}
