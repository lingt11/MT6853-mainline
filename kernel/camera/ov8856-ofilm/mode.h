/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_OV8856_OFILM_MODE_H
#define CANNON_OV8856_OFILM_MODE_H
#ifdef __KERNEL__
#include <linux/array_size.h>
#include <linux/errno.h>
#include <linux/types.h>
#else
#include <errno.h>
#include <stddef.h>
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#endif

struct cannon_ov8856_reg { unsigned short addr; unsigned char value; };
#include "mode-table.h"

#define CANNON_OV8856_XCLK       24000000U
#define CANNON_OV8856_LANES      2U
#define CANNON_OV8856_CHIP_ID    0x885aU
#define CANNON_OV8856_I2C_ADDR   0x36U
#define CANNON_OV8856_WIDTH      1632U
#define CANNON_OV8856_HEIGHT     1224U
#define CANNON_OV8856_HTS        1932U
#define CANNON_OV8856_VTS        2482U

/* Fixed preview VTS. Exposure is in lines, gain in 1/128 units. */
#define OFILM_EXP_DEFAULT 1230U
#define OFILM_GAIN_DEFAULT 384U
#define OFILM_EXP_MAX (CANNON_OV8856_VTS - 6)
static inline int ofilm_exposure(void *ctx, unsigned int lines, unsigned int gain,
		int (*write8)(void *, unsigned short, unsigned char))
{
	const struct cannon_ov8856_reg regs[] = {
		{ 0x3500, lines >> 12 }, { 0x3501, (lines >> 4) & 255 },
		{ 0x3502, (lines & 15) << 4 }, { 0x3508, gain >> 8 },
		{ 0x3509, gain & 255 },
	};
	unsigned int i;

	if (!write8 || lines < 6 || lines > OFILM_EXP_MAX ||
	    gain < 128 || gain > 1920 || (gain & 1))
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		int ret = write8(ctx, regs[i].addr, regs[i].value);

		if (ret)
			return ret;
	}
	return 0;
}

/*
 * The first write is destructive software reset (0x0103). Before any
 * I2C write the caller must already own electrical isolation and prove
 * that sensor/CSI streaming is stopped; chip ID/firmware graph alone
 * do not prove either. Failed or partial writes do not establish
 * standby; caller must keep the sensor isolated or safely power it off.
 * This helper does not run stock OTP, program PHY, or start streaming.
 */
static inline int cannon_ov8856_program_standby(
	void *ctx, unsigned int measured_xclk, unsigned int lanes,
	unsigned int chip_id, unsigned int i2c_addr,
	unsigned int caller_confirmed_standby_and_isolation,
	int (*write8)(void *, unsigned short, unsigned char))
{
	const struct cannon_ov8856_reg * const sequences[] = {
		cannon_ov8856_init, cannon_ov8856_preview,
	};
	const size_t count[] = {
		ARRAY_SIZE(cannon_ov8856_init),
		ARRAY_SIZE(cannon_ov8856_preview),
	};
	size_t i, j;

	if (!caller_confirmed_standby_and_isolation)
		return -EPERM;
	if (!write8 || measured_xclk != CANNON_OV8856_XCLK ||
	    lanes != CANNON_OV8856_LANES || chip_id != CANNON_OV8856_CHIP_ID ||
	    i2c_addr != CANNON_OV8856_I2C_ADDR)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(count); i++) {
		for (j = 0; j < count[i]; j++) {
			int ret = write8(ctx, sequences[i][j].addr, sequences[i][j].value);

			if (ret)
				return ret;
		}
	}
	return 0;
}
#endif
