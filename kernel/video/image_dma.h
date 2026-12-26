/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/dma-buf.h>
#include <linux/dma-resv.h>
#include <media/videobuf2-core.h>
MODULE_IMPORT_NS("DMA_BUF");

struct image_map {
	struct dma_buf *buf;
	struct dma_buf_attachment *attach;
	struct sg_table *sg;
	enum dma_data_direction dir;
	dma_addr_t addr;
};

static void image_unmap(struct image_map *m)
{
	if (!IS_ERR_OR_NULL(m->sg))
		dma_buf_unmap_attachment_unlocked(m->attach, m->sg, m->dir);
	if (!IS_ERR_OR_NULL(m->attach))
		dma_buf_detach(m->buf, m->attach);
	if (!IS_ERR_OR_NULL(m->buf))
		dma_buf_put(m->buf);
}

/* The engine consumes one contiguous IOVA, not necessarily contiguous RAM. */
static bool image_map_plane(struct image_map *m, struct vb2_buffer *vb,
			    size_t bytes, enum dma_data_direction dir)
{
	struct scatterlist *sg;
	size_t covered = 0;
	int i;

	m->dir = dir;
	if (vb->planes[0].dbuf) {
		m->buf = vb->planes[0].dbuf;
		get_dma_buf(m->buf);
	} else {
		m->buf = vb->vb2_queue->mem_ops->get_dmabuf(
			vb, vb->planes[0].mem_priv, O_RDWR);
	}
	if (IS_ERR_OR_NULL(m->buf) || m->buf->size < bytes)
		return false;
	m->attach = dma_buf_attach(m->buf, pool_dev);
	if (IS_ERR(m->attach))
		return false;
	m->sg = dma_buf_map_attachment_unlocked(m->attach, dir);
	if (IS_ERR(m->sg))
		return false;
	m->addr = sg_dma_address(m->sg->sgl);
	if (!m->addr || !IS_ALIGNED(m->addr, 16) ||
	    m->addr > U32_MAX - bytes)
		return false;
	for_each_sgtable_dma_sg(m->sg, sg, i) {
		if (sg_dma_address(sg) != m->addr + covered)
			return false;
		covered += sg_dma_len(sg);
		if (covered >= bytes)
			return true;
	}
	return false;
}

static unsigned long image_direct_frames;
module_param_named(image_direct_frames, image_direct_frames, ulong, 0444);
