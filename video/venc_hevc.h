/* SPDX-License-Identifier: GPL-2.0-only */
/* MT6853 Main, NV12, 30 Hz. Register order matters. The setup phase
 * validates a shadow submission, and only these constants and pinned
 * addresses are used for actual MMIO. Keep the AVC v6 ABI unchanged.
 */
struct henc_preset {
	u32 height, blocks, level, motion, mode, rc, ref, chroma, mv;
	u8 header[84];
};

#define HENC_PREFIX(pt) 0,0,0,1,0x40,1,0x0c,1,0xff,0xff,pt,0x60,0,0,3,0,0xb0,0,0,3,0,0,3,0
#define HENC_SPS(pt) 0xac,9,0,0,0,1,0x42,1,1,pt,0x60,0,0,3,0,0,3,0,0,3,0,0,3,0
/* Per-picture QP disables CU deltas. Clear cu_qp_delta_enabled_flag,
 * omit diff_cu_qp_delta_depth and realign the RBSP stop bit. */
#define HENC_PPS 0,0,0,1,0x44,1,0xc1,0x71,0x81,0xd8,0x42
/* Keep 240p at 5/6/5. HD and UHD VUI colour primaries, transfer and
 * matrix are 1/1/1 (BT.709), matching the V4L2 NV12 input format.
 */
static const struct henc_preset henc_modes[] = {
	{ 240, 0x80000050, 0x45400000, 0x2123, 0x21bb, 0x3e002e, 0x20000, 0xb000, 0x1000,
	  { HENC_PREFIX(1), 0x3c, HENC_SPS(1), 0x3c, 0xa0,0x0a,8,4,7,0xc4,0xe5,0xad,0x24,0x94,
	    0x92,0xef,0,0x6a,0x0a,0x0c,0x0a,1, HENC_PPS } },
	{ 720, 0x80000398, 0x45400000, 0x2123, 0x21bb, 0xf400b7, 0x15f000, 0x74000, 0x4000,
	  { HENC_PREFIX(1), 0x5d, HENC_SPS(1), 0x5d, 0xa0,2,0x80,0x80,0x2e,0x1f,0x13,0x96,
	    0xb4,0x92,0x52,0x4b,0xbc,1,0xa8,0x08,0x08,0x08,4, HENC_PPS } },
	{ 1080, 0x811007f8, 0x47800000, 0x2923, 0x29bb, 0x16e0112, 0x30a000, 0x100000, 0x8000,
	  { HENC_PREFIX(1), 0x78, HENC_SPS(1), 0x78, 0xa0,3,0xc0,0x80,0x11,7,0xcb,0x96,
	    0xb4,0x92,0x52,0x4b,0xbc,1,0xa8,0x08,0x08,0x08,4, HENC_PPS } },
	/* 4K at 30 Hz and 50 Mbit/s requires High tier. Signal Level 5.1. */
	{ 2160, 0x80001fe0, 0x4c800000, 0x3d23, 0x3db3, 0x2da0223, 0xc1f000, 0x3fd000, 0x20000,
	  { HENC_PREFIX(0x21), 0x99, HENC_SPS(0x21), 0x99, 0xa0,1,0xe0,0x20,2,0x20,0x7c,0x4e,0x5a,0xd2,
	    0x49,0x49,0x2e,0xf0,6,0xa0,0x20,0x20,0x20,0x10, HENC_PPS } },
};
#undef HENC_PREFIX
#undef HENC_SPS
#undef HENC_PPS

static const struct henc_preset *henc_preset(u32 h)
{
	for (int i = 0; i < ARRAY_SIZE(henc_modes); i++)
		if (henc_modes[i].height == h)
			return &henc_modes[i];
	return NULL;
}

/* The compressed buffer and the two input planes never rotate. */
enum henc_slot {
	HE_BS, HE_Y, HE_UV, HE_REC, HE_REC_UV, HE_REF, HE_REF_UV,
	HE_MV, HE_LAST_MV, HE_CTX, HE_AUX, HE_TILE, HE_COUNT
};

static const u16 henc_ports[] = {
	0x64, 0x6c, 0x70, 0x74, 0x78, 0x7c, 0x80, 0x84, 0x88, 0x8c, 0x90, 0x1170
};
static_assert(ARRAY_SIZE(henc_ports) == HE_COUNT);
static_assert(HE_COUNT <= ARRAY_SIZE(frame_regs));

/* Keep the command description separate from the DMA slot table. */
struct henc_reg {
	u16 reg;
	u32 val;
};
#define HE_REGS 60
static void henc_template(struct henc_reg *dst, const struct henc_preset *p,
			  const struct cannon_workspace *pool)
{
	u32 w = pool->width, h = pool->height, rows = ALIGN(h, 32) / 16;
	u32 cols = w / 16, kbps = pool->target_rate / 1000;
	u32 cfg = h == 2160 ? 0x72a0 : 0x73a0;
	const struct henc_reg regs[] = {
		{ 4, 0x7007801e }, { 8, cfg }, { 12, 0 }, { 0x20, 0x200100ff },
		{ 0x24, rows << 16 | cols }, { 0x28, w << 16 | w << 7 | (rows * 16 - h) },
		{ 0x1154, cols << 16 | cols }, { 0x2c, p->blocks },
		{ 0x114c, rows << 20 | w }, { 0x1150, 0 }, { 0x115c, rows << 12 | cols },
		{ 0x30, p->level }, { 0x38, p->motion }, { 0x128, 0 },
		{ 0x48, 0x1060000 | kbps }, { 0x4c, 0x1e0503 }, { 0x50, 0x2000000 },
		{ 0x54, 0x808 }, { 0x1c0, 0x11 }, { 0x1c4, p->rc }, { 0x12b0, 0x1ff },
		{ 0x12c, 0x600 }, { 0x180, 0x80000040 }, { 0x184, 1 },
		{ 0x190, 30 }, { 0x194, 1 }, { 0x1240, 0 }, { 8, cfg }, { 12, 0 },
		{ 0x10, 0x800e }, { 0x14, 0 }, { 0x18, 0 }, { 0x1c, 0 },
		{ 0x20, 0x200100ff }, { 0x38, p->mode }, { 0x48, 0x1040000 | kbps },
		{ 0x4c, 0x1e0503 }, { 0x50, 0x2000000 }, { 0x54, 0x808 },
		{ 0xe4, 0 }, { 0x11c8, 0 }, { 0x68, pool->bs_size >> 7 },
		{ 0x64, 0 }, { 0x6c, 0 }, { 0x70, 0 }, { 0x94, 0 }, { 0x74, 0 },
		{ 0x78, 0 }, { 0x7c, 0 }, { 0x80, 0 }, { 0x84, 0 }, { 0x88, 0 },
		{ 0x8c, 0 }, { 0x90, 0 }, { 0x1170, 0 }, { 0xa4, 0 },
		{ 0, 0xf68fff5 }, { 0x130, 15 }, { 0x1030, 0 }, { 0xec, 1 },
	};

	static_assert(ARRAY_SIZE(regs) == HE_REGS);
	memcpy(dst, regs, sizeof(regs));
}
