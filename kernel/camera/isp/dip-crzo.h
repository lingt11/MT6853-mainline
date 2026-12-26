/* SPDX-License-Identifier: GPL-2.0-only */
/* Single-tile RAW10 to packed YUV422. Only use the synthetic frame.
 * The output fits in the original Y plane. Keep UV as an extra guard.
 */
#define DIP_CRZO 0x6b0
#define CRZO_WIDTH 640
#define CRZO_HEIGHT 720
#define CRZO_PITCH (CRZO_WIDTH * 2)
#define CRZO_BYTES (CRZO_PITCH * CRZO_HEIGHT)

static bool crzo_only;
module_param(crzo_only, bool, 0400);
MODULE_PARM_DESC(crzo_only, "Run one synthetic CRZO job at probe without publishing camera ops");

struct dip_crzo_tile {
	__le32 ctrl[6], c42_edge;
	__le32 out_offset, out_size, origin;
	__le32 dm_edge, raw_offset, raw_size, unpack;
};

static void crzo_pack(struct dip_crzo_tile *t, u32 phase)
{
	*t = (struct dip_crzo_tile) {
		.ctrl = {
			cpu_to_le32(((sizeof(*t) / 4 - 1) << 12) | (phase << 6) |
				    BIT(5) | 15),
			cpu_to_le32(BIT(26) | BIT(19) | BIT(1) | BIT(0)),
			cpu_to_le32(BIT(13) | BIT(3) | BIT(0)),
			cpu_to_le32(BIT(9)), /* PLNW_D2 */
			cpu_to_le32(BIT(10)),
		},
		.c42_edge = cpu_to_le32(15),
		.out_size = cpu_to_le32(((CRZO_HEIGHT - 1) << 16) | (CRZO_PITCH - 1)),
		.dm_edge = cpu_to_le32(15),
		.raw_size = cpu_to_le32(((CRZO_HEIGHT - 1) << 16) |
					(CRZO_WIDTH * 5 / 4 - 1)),
	};
}

static void crzo_cq(struct dip_cq *cq, u32 base)
{
	static const int skip[] = { 34, 35, 36, 37, 132, 138, 139, 142 };

	for (int i = 0; i < ARRAY_SIZE(skip); i++) {
		cq->slot[skip[i]].command = cpu_to_le32(DIP_CQ_SKIP);
		cq->slot[skip[i]].source = 0;
	}
	dip_cq_load(&cq->slot[26], DIP_CRZO + 4, 5,
		    base + offsetof(struct dip_cq, planes[1]));
	dip_cq_load(&cq->slot[27], DIP_CRZO + 0x24, 1,
		    base + offsetof(struct dip_cq, origin));
}
