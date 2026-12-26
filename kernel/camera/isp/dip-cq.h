/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_CQ_H
#define CANNON_DIP_CQ_H

/* DIP's own module loader, distinct from the GCE instruction stream. */
#define DIP_CQ_SLOTS	150
#define DIP_CQ_SKIP	0x04004184
#define DIP_CQ_END	0x1c000000
#define DIP_CQ_BYTES	((DIP_CQ_SLOTS + 1) * 8)

struct dip_cq_entry {
	__le32 command;
	__le32 source;
};

/* No DMA addresses, triggers, or enables in the register payload. */
struct dip_cq_plane {
	__le32 offset, reserved, xsize, ysize, stride;
} __aligned(16);

struct dip_cq {
	struct dip_cq_entry slot[DIP_CQ_SLOTS + 1];
	__le32 ccm[9] __aligned(16);
	__le32 ggm[194] __aligned(16);
	__le32 g2c[6] __aligned(16);
	__le32 dm[26] __aligned(16);
	__le32 c42[2] __aligned(16);
	struct dip_cq_plane planes[3];
	__le32 tdr[8] __aligned(16);
	__le32 imgi_ctl[2] __aligned(16);
	__le32 imgi_ext __aligned(16);
	__le32 dma_ext2 __aligned(16);
	__le32 dcm3 __aligned(16);
	__le32 y_ctl __aligned(16);
	__le32 uv_ctl __aligned(16);
	__le32 origin __aligned(16);
	__le32 crsp[5] __aligned(16);
	__le32 crop[2] __aligned(16);
	__le32 pipe_defaults[2] __aligned(16);
	__le32 pipe_limit __aligned(16);
};

static inline void dip_cq_load(struct dip_cq_entry *entry, u32 offset,
			       u32 count, u32 source)
{
	u32 dst = 0x21000 + offset;

	entry->command = cpu_to_le32(((dst >> 16) << 29) |
				    ((count - 1) << 16) | (dst & 0xffff));
	entry->source = cpu_to_le32(source);
}

static const struct {
	u32 slot, reg;
} dip_pipe_groups[] = {
	{ 94, 0x4a80 }, { 97, 0x4b40 }, { 100, 0x4c40 },
	{ 117, 0x6340 }, { 124, 0x65c0 },
};

static inline void dip_cq_init(struct dip_cq *cq, u32 base)
{
	for (int i = 0; i <= DIP_CQ_SLOTS; i++) {
		cq->slot[i].command = cpu_to_le32(i == DIP_CQ_SLOTS ?
						  DIP_CQ_END : DIP_CQ_SKIP);
		cq->slot[i].source = 0;
	}
	/* DIP_ISP_PIPE::configTpipeData writes these five pairs even
	 * without tuning. The two aligned sources are shared read-only.
	 */
	cq->pipe_defaults[0] = 0;
	cq->pipe_defaults[1] = cpu_to_le32(0x10);
	cq->pipe_limit = cpu_to_le32(0x000a0100);
	for (int i = 0; i < ARRAY_SIZE(dip_pipe_groups); i++) {
		dip_cq_load(&cq->slot[dip_pipe_groups[i].slot], dip_pipe_groups[i].reg, 2,
			    base + offsetof(struct dip_cq, pipe_defaults));
		dip_cq_load(&cq->slot[dip_pipe_groups[i].slot + 1], dip_pipe_groups[i].reg + 0x40, 1,
			    base + offsetof(struct dip_cq, pipe_limit));
	}
	/* DIP_DMA::write2CQ loads the plane geometry after each base.
	 * Do not replay a base or a trigger from the DMA table.
	 */
	dip_cq_load(&cq->slot[1], 0x10, 1, base + offsetof(struct dip_cq, imgi_ext));
	dip_cq_load(&cq->slot[2], 0x1c, 1, base + offsetof(struct dip_cq, dma_ext2));
	dip_cq_load(&cq->slot[3], 0x204, 5, base + offsetof(struct dip_cq, planes[0]));
	dip_cq_load(&cq->slot[34], 0x894, 5, base + offsetof(struct dip_cq, planes[1]));
	dip_cq_load(&cq->slot[35], 0x8b4, 1, base + offsetof(struct dip_cq, origin));
	dip_cq_load(&cq->slot[36], 0x904, 5, base + offsetof(struct dip_cq, planes[2]));
	dip_cq_load(&cq->slot[37], 0x924, 1, base + offsetof(struct dip_cq, origin));
	dip_cq_load(&cq->slot[49], 0x1060, ARRAY_SIZE(cq->tdr),
		    base + offsetof(struct dip_cq, tdr));
	dip_cq_load(&cq->slot[51], 0x1118, 1, base + offsetof(struct dip_cq, dcm3));
	dip_cq_load(&cq->slot[65], 0x25c0, ARRAY_SIZE(cq->dm),
		    base + offsetof(struct dip_cq, dm));
	dip_cq_load(&cq->slot[71], 0x3040, ARRAY_SIZE(cq->ccm),
		    base + offsetof(struct dip_cq, ccm));
	dip_cq_load(&cq->slot[73], 0x30c0, ARRAY_SIZE(cq->ggm),
		    base + offsetof(struct dip_cq, ggm));
	dip_cq_load(&cq->slot[113], 0x61c0, ARRAY_SIZE(cq->c42),
		    base + offsetof(struct dip_cq, c42));
	dip_cq_load(&cq->slot[112], 0x6180, ARRAY_SIZE(cq->g2c),
		    base + offsetof(struct dip_cq, g2c));
	dip_cq_load(&cq->slot[77], 0x4000, 2, base + offsetof(struct dip_cq, imgi_ctl));
	dip_cq_load(&cq->slot[132], 0x7680, ARRAY_SIZE(cq->crsp),
		    base + offsetof(struct dip_cq, crsp));
	dip_cq_load(&cq->slot[142], 0x7a80, ARRAY_SIZE(cq->crop),
		    base + offsetof(struct dip_cq, crop));
	dip_cq_load(&cq->slot[138], 0x7980, 1, base + offsetof(struct dip_cq, y_ctl));
	dip_cq_load(&cq->slot[139], 0x79c0, 1, base + offsetof(struct dip_cq, uv_ctl));
}
#endif
