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
struct dip_cq {
	struct dip_cq_entry slot[DIP_CQ_SLOTS + 1];
	__le32 ccm[9] __aligned(16);
	__le32 ggm[194] __aligned(16);
	__le32 g2c[6] __aligned(16);
	__le32 dm[26] __aligned(16);
	__le32 c42[2] __aligned(16);
};

static inline void dip_cq_load(struct dip_cq_entry *entry, u32 offset,
			       u32 count, u32 source)
{
	u32 dst = 0x21000 + offset;

	entry->command = cpu_to_le32(((dst >> 16) << 29) |
				    ((count - 1) << 16) | (dst & 0xffff));
	entry->source = cpu_to_le32(source);
}

static inline void dip_cq_init(struct dip_cq *cq, u32 base)
{
	for (int i = 0; i <= DIP_CQ_SLOTS; i++) {
		cq->slot[i].command = cpu_to_le32(i == DIP_CQ_SLOTS ?
						  DIP_CQ_END : DIP_CQ_SKIP);
		cq->slot[i].source = 0;
	}
	dip_cq_load(&cq->slot[65], 0x25c0, ARRAY_SIZE(cq->dm),
		    base + offsetof(struct dip_cq, dm));
	dip_cq_load(&cq->slot[71], 0x3040, ARRAY_SIZE(cq->ccm),
		    base + offsetof(struct dip_cq, ccm));
	dip_cq_load(&cq->slot[73], 0x30c0, ARRAY_SIZE(cq->ggm),
		    base + offsetof(struct dip_cq, ggm));
	dip_cq_load(&cq->slot[83], 0x41c0, ARRAY_SIZE(cq->c42),
		    base + offsetof(struct dip_cq, c42));
	dip_cq_load(&cq->slot[112], 0x6180, ARRAY_SIZE(cq->g2c),
		    base + offsetof(struct dip_cq, g2c));
}
#endif
