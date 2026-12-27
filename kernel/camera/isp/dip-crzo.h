/* SPDX-License-Identifier: GPL-2.0-only */
/* Single-tile RAW10 to packed YUV422. Two strips per HD frame.
 * Include 64 extra pixels at the seam to keep DM neighbours in range.
 */
#define DIP_CRZO 0x6b0
#define HD_HALF 640
#define CRZO_OVERLAP 64
#define CRZO_WIDTH (HD_HALF + CRZO_OVERLAP)
#define CRZO_HEIGHT 720
#define CRZO_PITCH (CRZO_WIDTH * 2)
#define CRZO_BYTES (CRZO_PITCH * CRZO_HEIGHT)

/* The early YUV tap feeds CRZ through BS_D1. With BS bypassed
 * CRZO still completes DMA, but every pixel is neutral black.
 */
#define CRZO_RGB1 (BIT(12) | BIT(9) | BIT(0)) /* DM, WB, UNP */
#define CRZO_YUV1 (BIT(0) | BIT(1))   /* G2CX_D1, C42_D1 */
#define CRZO_YUV2 (BIT(30) | BIT(9))  /* BS_D1, PLNW_D2 */
#define CRZO_MUX_YNR BIT(4)           /* CRZ_D1_SEL = 1 */

/* Neutral RAW10 ramps clip at one third of full scale with the
 * untuned DM preset. Reserve headroom before DM (171/512 on all
 * Bayer sites), then undo the common green term in the CCM.
 * Signed 13-bit coefficients, scale 512: (3R-2G, G, 3B-2G).
 */
#define CRZO_WB_BASE 0x2380
#define CRZO_WB_PAIR ((171U << 16) | 171U)
static const u32 crzo_ccm[] = {
	0x1c000600, 0, 0x02000000, 0, 0x1c000000, 0x00000600,
	0x00000009, 0x0fdf0020, 0x1ce729ce,
};

static bool crzo_only;
module_param(crzo_only, bool, 0400);
MODULE_PARM_DESC(crzo_only, "Run one synthetic CRZO job at probe without publishing camera ops");

static bool accelerate = true;
module_param(accelerate, bool, 0400);
MODULE_PARM_DESC(accelerate, "Use CRZO for HD camera streams after qualification");

static bool use_crzo(void)
{
	return crzo_only || accelerate;
}

struct dip_crzo_tile {
	__le32 ctrl[6], c42_edge;
	__le32 out_offset, out_size, origin;
	__le32 dm_edge, shade[3], raw_offset, raw_size, unpack;
};

static void crzo_pack(struct dip_crzo_tile *t, u32 phase)
{
	*t = (struct dip_crzo_tile) {
		.ctrl = {
			cpu_to_le32(((sizeof(*t) / 4 - 1) << 12) | (phase << 6) |
				    BIT(31) | BIT(24) | BIT(5) | 15),
			cpu_to_le32(BIT(26) | BIT(19) | BIT(1)),
			cpu_to_le32(BIT(13) | BIT(3) | BIT(1)),
			cpu_to_le32(BIT(9)), /* PLNW_D2 */
			cpu_to_le32(BIT(25) | BIT(10)), /* WB, UNP */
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
	static const int skip[] = { 34, 35, 36, 37, 112, 113, 132, 138, 139, 142 };

	for (int i = 0; i < ARRAY_SIZE(skip); i++) {
		cq->slot[skip[i]].command = cpu_to_le32(DIP_CQ_SKIP);
		cq->slot[skip[i]].source = 0;
	}
	/* GCE stages the six G2CX coefficients. Leave its shading
	 * registers alone and load only the C42_D1 edge controls here.
	 */
	dip_cq_load(&cq->slot[83], 0x41c0, ARRAY_SIZE(cq->c42),
		    base + offsetof(struct dip_cq, c42));
	dip_cq_load(&cq->slot[26], DIP_CRZO + 4, 5,
		    base + offsetof(struct dip_cq, planes[1]));
	dip_cq_load(&cq->slot[27], DIP_CRZO + 0x24, 1,
		    base + offsetof(struct dip_cq, origin));
}
