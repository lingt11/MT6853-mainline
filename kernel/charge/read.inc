struct chip_state {
	int id, path, ctrl, aicr, cv, ichg, timer, wdt, stat, pwr;
};
static int sample(struct chip_state *st)
{
	int id = get_reg(0);
	if (id < 0 || (id & 0xf0) != 0x50) {
		pr_err_ratelimited("cannon-chg: unexpected device %d\n", id);
		return -ENODEV;
	}
	st->id = id;
#define READ_FIELD(field, addr)            \
	do {                               \
		st->field = get_reg(addr); \
		if (st->field < 0)         \
			return st->field;  \
	} while (0)
	READ_FIELD(path, 0x11);
	READ_FIELD(ctrl, 0x12);
	READ_FIELD(aicr, 0x13);
	READ_FIELD(cv, 0x14);
	READ_FIELD(ichg, 0x17);
	READ_FIELD(timer, 0x1c);
	READ_FIELD(wdt, 0x1d);
	READ_FIELD(stat, 0x4a);
	READ_FIELD(pwr, 0xe0);
#undef READ_FIELD
	if (get_reg(0) != id || get_reg(0x12) != st->ctrl)
		return -EIO;
	return 0;
}
static void report(struct chip_state *st)
{
	pr_info("cannon-chg: id=%02x path=%02x ctrl=%02x aicr=%02x cv=%02x ichg=%02x tmr=%02x wdt=%02x stat=%02x pwr=%02x\n",
		st->id, st->path, st->ctrl, st->aicr, st->cv, st->ichg,
		st->timer, st->wdt, st->stat, st->pwr);
}
