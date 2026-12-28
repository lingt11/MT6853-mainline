#define CANNON_SCL "GPIO107"
#define CANNON_SDA "GPIO108"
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

#define CANNON_LDO_CRC
#define CANNON_TARGETS 0x34, 0x4e, 0x64
#define CANNON_PORT "cannon-i2c5"
#define CANNON_CHIP "cannon-mt6360"
#include "../cannon-fifo.h"
/* MT6360 TCPC on the same I2C5 port. Only otg.inc changes ROLE_CTRL. */
static int tcpc_read(u8 reg)
{
	return transfer_at(0x4e, reg, -1);
}
