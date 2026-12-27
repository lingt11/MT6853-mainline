/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_DIP_CAMERA_H
#define CANNON_DIP_CAMERA_H
/* A successful begin holds runtime power until end. The caller holds the
 * module reference and serializes the entire stream with camera_lock.
 */
struct vb2_buffer;
int cannon_dip_balance(u32 red, u32 blue);
struct cannon_dip_ops {
	int (*begin)(bool rear, bool nv12);
	int (*convert)(const u8 *src, size_t bytes, u8 *dst, size_t capacity);
	void (*end)(void);
	int (*nv12)(const u8 *src, size_t bytes, struct vb2_buffer *vb);
};
extern const struct cannon_dip_ops cannon_dip_hd, cannon_dip_uhd;
/* A synchronously leased CAMSV slot, never a user address. */
int cannon_camera_window(struct device *owner, dma_addr_t dma, size_t capacity,
		     struct vb2_buffer *vb, u32 width, u32 *hist, u32 left, u32 top);
#endif
