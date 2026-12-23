/* SPDX-License-Identifier: GPL-2.0-only */
/* Base 320x240 IDR template. Only profile-specific fields may change. */
static const struct reg_template {
	u16 reg;
	u32 val, min_bytes;
} frame_regs[] = {
	{ 4, 0x5807801e },    { 8, 0x626e5faf },    { 12, 0x102f8000 },
	{ 0x24, 0xf0014 },    { 0x28, 0x140a000 },  { 0x2c, 0x12c },
	{ 0x30, 0x7c00000 },  { 0x48, 0x403e8 },    { 0x4c, 0x1e0503 },
	{ 0x50, 0x3000000 },  { 0x11c8, 6 },	    { 0x54, 0x808 },
	{ 0x12c, 0x200 },     { 0x1c0, 0x11 },	    { 0x1c4, 0x3e002e },
	{ 0x1204, 0 },	      { 0x1268, 0 },	    { 0x10, 0x332b406 },
	{ 0x16c, 0 },	      { 0x14, 0 },	    { 0x18, 0 },
	{ 0x1c, 0 },	      { 0x20, 0xff },	    { 0x124, 0 },
	{ 0x128, 0 },	      { 0x8c, 0, 0x9000 },  { 0x90, 0, 0x1000 },
	{ 0x68, 0x2000 },     { 0x64, 0, SZ_1M },   { 0x6c, 0, SZ_128K },
	{ 0x70, 0, SZ_128K }, { 0x94, 0 },	    { 0x74, 0, SZ_128K },
	{ 0x78, 0, 0xb000 },  { 0x7c, 0, SZ_128K }, { 0x80, 0, 0xb000 },
	{ 0x84, 0, 0x1000 },  { 0x88, 0, 0x1000 },  { 0x1030, 0 },
	{ 0x130, 15 },	      { 0xa4, 0 },	    { 0, 0xf60bf70 },
	{ 0xec, 1 }
};

/* Imported only by the V4L2 module. Its symbol reference pins the pool. */
struct cannon_workspace {
	struct reg_template regs[ARRAY_SIZE(frame_regs)];
	unsigned int width, height, bs_size, header_size, target_rate;
	u8 sps_pps[40];
	void *cpu[ARRAY_SIZE(frame_regs)];
	dma_addr_t dma[ARRAY_SIZE(frame_regs)];
};
int cannon_venc_claim(struct device *dev, struct cannon_workspace *pool);
