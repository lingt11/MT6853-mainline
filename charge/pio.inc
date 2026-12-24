/* MT6853 I2C5 v2, MT6360 FIFO. LDO bank uses single-byte CRC framing. */
static u8 ldo_crc(bool read, u8 reg, u8 val)
{
	u8 bytes[] = { (0x64 << 1) | read, reg, val };
	u8 crc = 0;

	for (int i = 0; i < ARRAY_SIZE(bytes); i++) {
		crc ^= bytes[i];
		for (int j = 0; j < 8; j++)
			crc = (crc << 1) ^ ((crc & 0x80) ? 7 : 0);
	}
	return crc;
}

static int transfer_at(u8 addr, u8 reg, int value)
{
	const u8 offsets[] = { 4, 8, 16, 20, 24, 32, 40, 44, 48, 0x44, 0x48 };
	u16 old[ARRAY_SIZE(offsets)], irq, done;
	int i, ret;
	bool rd = value < 0, ldo = addr == 0x64;
	if (readw(bus + 0x24) & 1)
		return -EBUSY;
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
	writew(addr << 1, bus + 4);
	writew(rd ? 1 : (ldo ? 4 : 2), bus + 20);
	writew(rd ? 2 : 1, bus + 24);
	writew(rd ? (ldo ? 2 : 1) : 0, bus + 0x44);
	writew(reg, bus);
	if (!rd)
		writew(value, bus);
	if (ldo && !rd) {
		writew(ldo_crc(false, reg, value), bus);
		writew(0, bus);
	}
	writew(1, bus + 0x24);
	ret = readw_poll_timeout(bus + 12, irq, irq & 0x12f, 10, 15000);
	if (ret || (irq & 0x12f) != 1 ||
	    readw_poll_timeout(bus + 0x24, done, !(done & 1), 5, 2000)) {
		pr_err_ratelimited(
			"cannon-chg: xfer %02x irq=%x start=%x fifo=%x\n", reg,
			irq, readw(bus + 0x24), readw(bus + 0xf4));
		ret = -EIO;
	} else {
		ret = rd ? (readw(bus) & 0xff) : 0;
		if (ldo && rd && (readw(bus) & 0xff) != ldo_crc(true, reg, ret))
			ret = -EBADMSG;
	}
	writew(irq & 0x1ff, bus + 12);
	for (i = ARRAY_SIZE(old) - 1; i >= 0; i--)
		writew(old[i], bus + offsets[i]);
	return ret;
}
static int transfer(u8 reg, int value)
{
	return transfer_at(0x34, reg, value);
}

/* MT6360 TCPC on the same I2C5 port. Do not touch the role or PD state. */
static int tcpc_read(u8 reg)
{
	return transfer_at(0x4e, reg, -1);
}

static int get_reg(u8 reg)
{
	return transfer(reg, -1);
}
