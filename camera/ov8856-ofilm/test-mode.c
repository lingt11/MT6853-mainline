// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include "mode.h"

struct log { unsigned int count, fail; unsigned short first; unsigned char map[65536]; };

static int write8(void *ctx, unsigned short addr, unsigned char val)
{
	struct log *l = ctx;

	if (!l->count)
		l->first = addr;
	assert(addr != 0x0100 || val == 0);
	if (++l->count == l->fail)
		return -EIO;
	l->map[addr] = val;
	return 0;
}
#define RUN(l, hz, lanes, chip) \
	cannon_ov8856_program_standby(l, hz, lanes, chip, CANNON_OV8856_I2C_ADDR, 1, write8)
#define REG16(log, addr) (((log).map[addr] << 8) | (log).map[(addr) + 1])
int main(void)
{
	struct log log = {0};
	unsigned int fail;

	assert(cannon_ov8856_program_standby(&log, 24000000, 2, 0x885a,
		CANNON_OV8856_I2C_ADDR, 0, write8) == -EPERM && !log.count);

	assert(RUN(&log, 19200000, 2, 0x885a) == -EINVAL && !log.count);
	assert(RUN(&log, 24000000, 4, 0x885a) == -EINVAL && !log.count);
	assert(RUN(&log, 24000000, 2, 0x8856) == -EINVAL && !log.count);
	assert(cannon_ov8856_program_standby(&log, 24000000, 2, 0x885a,
		0x35, 1, write8) == -EINVAL && !log.count);
	assert(cannon_ov8856_program_standby(&log, 24000000, 2, 0x885a,
		CANNON_OV8856_I2C_ADDR, 1, NULL) == -EINVAL && !log.count);
	assert(RUN(&log, 24000000, 2, 0x885a) == 0);
	assert(log.first == 0x0103 && log.map[0x0100] == 0);
	assert(REG16(log, 0x3808) == 1632 && REG16(log, 0x380a) == 1224);
	assert(REG16(log, 0x380c) == 1932 && REG16(log, 0x380e) == 2482);
	assert(log.count == 241);
	for (fail = 1; fail <= 241; fail++) {
		log.count = 0;
		log.fail = fail;
		assert(RUN(&log, 24000000, 2, 0x885a) == -EIO);
		assert(log.count == fail);
	}
	return 0;
}
