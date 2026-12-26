/* SPDX-License-Identifier: GPL-2.0-only */
#define SHOT_SIZE (2048U * 1224U)
#define SHOT_PAD SZ_64K
#define SHOT_LARGE PAGE_ALIGN(5312U * 3120U)
struct cam_shot {
	void *buf;
	dma_addr_t dma;
	void __iomem *larb;
	struct platform_device *supplier;
	bool used;
	size_t capacity;
};
