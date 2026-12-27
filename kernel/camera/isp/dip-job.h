/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the dedicated Cannon IMGSYS1 instance may use this sequence. */
#define DIP_FRAME_DONE 225
#define DIP_IMGSYS_SYNC 0x15020210

static int dip_write(struct cmdq_pkt *pkt, u32 off, u32 val)
{
	u32 pa = 0x15021000 + off;

	return cmdq_pkt_write_pa(pkt, CMDQ_SUBSYS_INVALID, pa, lower_16_bits(pa), val);
}

static int dip_mask(struct cmdq_pkt *pkt, u32 pa, u32 val, u32 mask)
{
	return cmdq_pkt_write_mask_pa(pkt, CMDQ_SUBSYS_INVALID, pa,
				      lower_16_bits(pa), val, mask);
}

/* DpWrapper_ISP::onWaitEvent. The pulse is not an abort primitive.
 * Clear stale status and event before every START, including tile two.
 */
static int dip_append_job(struct cmdq_pkt *pkt, u32 tdri, u32 phase)
{
	static const u32 ack[] = {
		0x16ffffff, 0x3ff, 0xfe0000ff, 0xf807ffff, 0x7ffff, 0x7ffff,
	};
	int ret;

	ret = dip_mask(pkt, 0x15021000 + DIP_MISC_SEL, phase | BIT(4), 0x33);
	if (!ret)
		ret = dip_write(pkt, DIP_DMA_EN1, use_crzo() ? BIT(0) | BIT(5) : BIT(0));
	if (!ret)
		ret = dip_write(pkt, DIP_DMA_EN2, use_crzo() ? 0 : BIT(3) | BIT(4));
	for (int i = 0; !ret && i < (use_crzo() ? 1 : 2); i++) {
		ret = dip_write(pkt, DIP_TDRI_BASE, tdri + i * sizeof(struct dip_tile));
		for (int j = 0; !ret && j < ARRAY_SIZE(ack); j++)
			ret = dip_write(pkt, 0x10a8 + 16 * j, ack[j]);
		if (!ret)
			ret = dip_mask(pkt, DIP_IMGSYS_SYNC, 15, 15);
		if (!ret)
			ret = dip_mask(pkt, DIP_IMGSYS_SYNC, 0, 15);
		if (!ret)
			ret = cmdq_pkt_clear_event(pkt, DIP_FRAME_DONE);
		if (!ret)
			ret = dip_mask(pkt, 0x15021000 + DIP_START, 1, 1);
		if (!ret)
			ret = cmdq_pkt_wfe(pkt, DIP_FRAME_DONE, true);
	}
	if (!ret)
		ret = dip_write(pkt, DIP_DMA_EN2, 0);
	if (!ret)
		ret = dip_write(pkt, DIP_DMA_EN1, 0);
	return ret;
}
