/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_MDP_H
#define CANNON_DIP_MDP_H
struct vb2_buffer;
struct cannon_blit {
	int (*strip)(dma_addr_t packed, u32 dst, u32 x, u32 crop, u32 width, u32 top);
	u32 dst, width;
};
int cannon_camera_nv12(struct device *dev, struct vb2_buffer *vb,
		    int (*run)(void *, const struct cannon_blit *), void *ctx, u32 width);
#endif
