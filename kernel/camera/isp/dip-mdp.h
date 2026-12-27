/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_MDP_H
#define CANNON_DIP_MDP_H
struct vb2_buffer;

/* Width identifies the leased input, before MDP scaling. */
static inline bool cam2_width(u32 width)
{
	return width == 1632 || width == 1600;
}

static inline u32 cam2_split(u32 width)
{
	return width == 1632 ? 460 : 450;
}

struct cannon_blit {
	int (*strip)(dma_addr_t packed, u32 dst, u32 x, u32 crop, u32 width, u32 top, u32 *hist);
	u32 dst, width;
	u32 *hist;
};
int cannon_camera_hist(struct device *dev, struct vb2_buffer *vb,
		    int (*run)(void *, const struct cannon_blit *), void *ctx, u32 width, dma_addr_t intermediate,
		    u32 *hist);
#endif
