// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 Cannon H.264/HEVC M2M and opt-in VP8 and VP9 decoders. */
#include <linux/dma-mapping.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/pm_runtime.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-vmalloc.h>
#include "venc_regs.h"
#include "venc_hevc.h"
#include "vdec_queue.h"
#include "image.h"
#include "image_dma.h"

static unsigned long venc_direct_frames, venc_staged_frames;
module_param_named(venc_direct_frames, venc_direct_frames, ulong, 0444);
module_param_named(venc_staged_frames, venc_staged_frames, ulong, 0444);

/* Format discovery never allocates the shared hardware workspace. */
static unsigned int desktop_uid;
module_param(desktop_uid, uint, 0600);
MODULE_PARM_DESC(desktop_uid, "Additional trusted V4L2 user, 0 for admin only");
bool cannon_image_allowed(void)
{
	unsigned int uid = READ_ONCE(desktop_uid);

	return capable(CAP_SYS_ADMIN) || (uid && uid_eq(current_euid(), KUIDT_INIT(uid)));
}

static const u8 aud[] = { 0, 0, 0, 1, 9, 0x10 };
static const u8 idr_prefix[] = { 0, 0, 0, 1, 0x65 };
static const u8 p_prefix[] = { 0, 0, 0, 1, 0x41 };
#define CANNON_GOP_MAX 30

struct enc_input {
	struct v4l2_m2m_buffer m2m;
	unsigned int gop, rate;
	int min_qp, max_qp;
	bool force;
};

struct cannon_enc {
	struct v4l2_device v4l2;
	struct v4l2_ctrl_handler controls;
	struct v4l2_ctrl *gop, *rate, *min_qp, *max_qp;
	struct v4l2_ctrl *avc_level, *hevc_level, *hevc_tier;
	bool force;
	struct video_device node;
	struct v4l2_m2m_dev *m2m;
	struct platform_device *larb;
	void __iomem *regs, *smi;
	struct mutex lock;
	atomic_t opened;
	bool wedged, retain, decode, pending_size;
	bool direct, want_hevc, raw_set, coded_set;
	const char *driver_name, *card_name;
	u32 fourcc;
	unsigned int mpeg;
	bool hevc, vp8, vp9;
	const struct henc_preset *henc;
	const struct cannon_codec_ops *backend;
	struct cannon_workspace pool;
	void *y, *uv, *bs;
	u64 first_ns, first_done_ns, last_ns, in_ns, hw_ns, out_ns;
	u32 jobs;
};

struct enc_session {
	struct v4l2_fh fh;
	struct cannon_enc *enc;
	struct work_struct work, convert;
	struct vb2_v4l2_buffer *pending_dst;
	struct vb2_v4l2_buffer *deferred;
	struct cannon_picture pic;
	struct mutex drain;
	u32 src_seq, dst_seq, next_frame;
	int qp, debt;
	unsigned int last_rate;
	bool restart, decode_failed, error_dequeued, resize;
};

/* Reproduce the per-picture differences from the stock AVC commands.
 * DMA pairs are always taken from the kernel-validated workspace. The
 * first P references the IDR, later P pictures reference the last P.
 */
static u32 picture_value(const struct cannon_workspace *pool, unsigned int i,
			 unsigned int frame, u32 qp)
{
	const struct reg_template *r = &pool->regs[i];

	if (r->min_bytes) {
		if (frame & 1) {
			switch (r->reg) {
			case 0x74:
			case 0x78:
				i += 2;
				break;
			case 0x7c:
			case 0x80:
				i -= 2;
				break;
			case 0x84:
				i++;
				break;
			case 0x88:
				i--;
				break;
			}
		}
		return pool->dma[i] >> 4;
	}
	/* Stock h264_enc_set_ConfigQP disables the internal RC and
	 * programs both quantizers, leaving geometry and DMA unchanged.
	 */
	switch (r->reg) {
	case 0:
		return 0x0200bf60;
	case 4:
		return (r->val & ~GENMASK(31, 26)) | (qp << 26);
	case 8:
		return (r->val & ~GENMASK(15, 10)) | (qp << 10);
	case 0x48:
		return 0;
	case 0x4c:
		return 30 << 16;
	case 0x10:
		if (!frame)
			return r->val;
		return (r->val & ~0x3006U) | (frame > 1 ? BIT(8) : 0);
	case 0x14:
	case 0x18:
		return frame;
	default:
		return r->val;
	}
}

/* Swap reconstructed/reference surfaces in pairs. The table supplied
 * by the backend contains only privately allocated DMA slots. */
static void henc_program(struct cannon_enc *enc, void __iomem *base, u32 frame, u32 qp)
{
	struct henc_reg regs[HE_REGS];
	u32 slot = 0;

	henc_template(regs, enc->henc, &enc->pool);
	for (int i = 0; i < HE_REGS; i++) {
		u32 reg = regs[i].reg, value = regs[i].val;

		if (slot < HE_COUNT && reg == henc_ports[slot]) {
			u32 index = slot++;

			if (frame & 1) {
				if (index >= HE_REC && index <= HE_REF_UV)
					index = index < HE_REF ? index + 2 : index - 2;
				else if (index == HE_MV || index == HE_LAST_MV)
					index = index == HE_MV ? HE_LAST_MV : HE_MV;
			}
			value = enc->pool.dma[index] >> 4;
		}
		/* Drive both quantizers explicitly. The VENC power cycle
		 * between pictures discards the firmware rate controller state. */
		switch (reg) {
		case 0:
			value = 0x0200ffe5;
			break;
		case 4:
			value = (value & ~GENMASK(31, 26)) | (qp << 26);
			break;
		case 8:
			value = (value & ~GENMASK(15, 10)) | (qp << 10);
			break;
		case 0x48:
			value = 0;
			break;
		case 0x4c:
			value = 30 << 16;
			break;
		case 0x10:
			/* IDR, first P after IDR, then P referencing P. */
			if (frame)
				value = frame == 1 ? 0x8000 : 0x8100;
			break;
		case 0x14:
		case 0x18:
			value = frame;
			break;
		}
		writel(value, base + reg);
	}
}

static bool henc_valid(const u8 *bs, bool inter)
{
	if (bs[0] || bs[1] || bs[2] || bs[3] != 1 || bs[5] != 1)
		return false;
	return inter ? bs[4] == 2 : bs[4] == 38 || bs[4] == 40;
}

static int run_picture(struct cannon_enc *enc, u8 *src, u8 *dst,
		       unsigned int frame, u32 qp, dma_addr_t input)
{
	void __iomem *base = enc->regs;
	u32 irq, busy, bytes;
	u64 begin = ktime_get_ns(), started, done;
	unsigned int luma = enc->pool.width * enc->pool.height;
	unsigned int head = sizeof(aud) + (frame ? 0 : enc->pool.header_size);
	u32 geometry = (DIV_ROUND_UP(enc->pool.height, 16) << 16) |
		       (enc->pool.width / 16);
	unsigned int i;
	int ret;

	if (enc->wedged)
		return -EIO;
	if (enc->henc) {
		head = frame ? 0 : enc->pool.header_size;
		geometry = ((ALIGN(enc->pool.height, 32) / 16) << 16) |
			   (enc->pool.width / 16);
	}
	ret = pm_runtime_resume_and_get(&enc->larb->dev);
	if (ret)
		return ret;
	ret = -EIO;
	for (i = 0; i < 9; i++)
		if ((readl(enc->smi + 0x380 + 4 * i) & 0xff01) != 1)
			goto off;
	if (readl(enc->smi) || readl(base + 0x5c))
		goto off;
	if (!input) {
		memcpy(enc->y, src, luma);
		memcpy(enc->uv, src + luma, luma / 2);
	}
	memset(enc->bs, 0, sizeof(idr_prefix));
	writel(0, base + 0xa8);
	readl(base + 0xa8);
	writel(1, base + 0xa8);
	readl(base + 0xa8);
	writel(geometry, base + 0x24);
	if (readl(base + 0x24) != geometry)
		goto off;
	if (enc->henc) {
		henc_program(enc, base, frame, qp);
	} else {
		for (i = 0; i < ARRAY_SIZE(frame_regs); i++) {
			const struct reg_template *r = &enc->pool.regs[i];

			writel(picture_value(&enc->pool, i, frame, qp), base + r->reg);
		}
	}
	/* Input registers use 16-byte units in both codecs. Never change
	 * the firmware slot table or expose reference surfaces. */
	if (input) {
		writel(input >> 4, base + 0x6c);
		writel((input + luma) >> 4, base + 0x70);
	}
	dma_wmb();
	started = ktime_get_ns();
	writel(4, base + 0x58);
	ret = readl_poll_timeout(base + 0x5c, irq, irq & 4, 20, 200000);
	done = ktime_get_ns();
	bytes = readl(base + 0x98);
	writel(irq & 0x3f, base + 0x60);
	if (enc->henc)
		writel(0, base + 0x38);
	writel(0, base + 0xec);
	writel(0, base + 0xa8);
	readl(base + 0xa8);
	if (readl_poll_timeout(enc->smi, busy, !busy, 20, 100000) &&
	    readl_poll_timeout(enc->smi, busy, !busy, 250, 100000)) {
		enc->wedged = true;
		enc->retain = true;
		__module_get(THIS_MODULE);
		dev_err(enc->v4l2.dev,
			"LARB7 busy, retaining power and DMA until reboot\n");
		return -EBUSY;
	}
	dma_rmb();
	if (ret || bytes < 6 || bytes > enc->pool.bs_size ||
	    (enc->henc ? !henc_valid(enc->bs, frame) :
	     memcmp(enc->bs, frame ? p_prefix : idr_prefix, sizeof(idr_prefix)))) {
		dev_err_ratelimited(enc->v4l2.dev,
				    "bad %s picture irq=%x bytes=%u rc=%d\n",
				    enc->henc ? "HEVC" : "AVC", irq, bytes, ret);
		ret = ret ?: -EIO;
		goto off;
	}
	if (enc->henc) {
		if (!frame)
			memcpy(dst, enc->henc->header, head);
	} else {
		memcpy(dst, aud, sizeof(aud));
		if (frame)
			dst[sizeof(aud) - 1] = 0x30;
		else
			memcpy(dst + sizeof(aud), enc->pool.sps_pps,
			       enc->pool.header_size);
	}
	memcpy(dst + head, enc->bs, bytes);
	ret = head + bytes;
	if (!enc->jobs++)
		enc->first_ns = begin;
	enc->last_ns = ktime_get_ns();
	enc->in_ns += started - begin;
	enc->hw_ns += done - started;
	enc->out_ns += enc->last_ns - done;
off:
	if (ret < 0)
		enc->wedged = true;
	pm_runtime_put_sync(&enc->larb->dev);
	return ret;
}

/* Only accessed after flushing convert, or by convert itself. */
static void return_anchor(struct enc_session *s, enum vb2_buffer_state state)
{
	struct vb2_v4l2_buffer *buf = s->deferred;

	if (!buf)
		return;
	s->deferred = NULL;
	buf->sequence = s->dst_seq++;
	v4l2_m2m_buf_done(buf, state);
}

/* Convert in decode order. The future anchor belongs to the driver
 * until the last intervening B picture reaches the capture queue.
 */
static void convert_worker(struct work_struct *work)
{
	struct enc_session *s = container_of(work, struct enc_session, convert);
	struct vb2_v4l2_buffer *dst = s->pending_dst;
	u64 start = ktime_get_ns();

	s->enc->backend->copy(s->pic.slot, vb2_plane_vaddr(&dst->vb2_buf, 0));
	s->enc->out_ns += ktime_get_ns() - start;
	s->enc->last_ns = ktime_get_ns();
	if (!s->enc->first_done_ns)
		s->enc->first_done_ns = s->enc->last_ns;
	if (s->pic.delay) {
		s->deferred = dst;
	} else {
		dst->sequence = s->dst_seq++;
		v4l2_m2m_buf_done(dst, VB2_BUF_STATE_DONE);
		if (s->pic.release)
			return_anchor(s, VB2_BUF_STATE_DONE);
	}
}

/* A soft rate target for the 30 Hz presets. Track at most four frames
 * of debt. Spread the cost of the IDR over subsequent P pictures. Equal
 * bounds select a constant quantizer, independent of the bitrate.
 */
static int encode_frame(struct cannon_enc *enc, struct vb2_buffer *vb,
			u8 *src, u8 *dst, unsigned int index, u32 qp)
{
	struct dma_buf *buf = vb->planes[0].dbuf;
	struct image_map rd = {};
	struct device *dev;
	u32 height = enc->pool.height;
	u32 rows = ALIGN(height, enc->henc ? 32 : 16);
	u32 size = enc->pool.width * (height + rows / 2);
	bool direct = false;
	int ret;

	if (buf) {
		long ready = dma_resv_wait_timeout(buf->resv, DMA_RESV_USAGE_WRITE,
						  true, msecs_to_jiffies(500));
		if (ready <= 0)
			return ready ?: -ETIMEDOUT;
	}
	dev = cannon_venc_acquire();
	if (IS_ERR(dev))
		return PTR_ERR(dev);
	/* The crop register masks incomplete CTUs. Keep UV at the visible
	 * Y boundary, but require mapped storage through the final UV row.
	 * The padded Y span is contained within the NV12 allocation too. */
	if (buf && vb2_plane_size(vb, 0) >= size)
		direct = image_map_plane(&rd, dev, vb, size, DMA_TO_DEVICE);
	if (buf && !direct) {
		image_unmap(&rd);
		ret = dma_buf_begin_cpu_access(buf, DMA_FROM_DEVICE);
		if (ret)
			goto unlock;
	}
	ret = run_picture(enc, src, dst, index, qp, direct ? rd.addr : 0);
	if (direct) {
		if (!enc->retain)
			image_unmap(&rd);
		if (ret > 0)
			venc_direct_frames++;
	} else if (buf) {
		int err = dma_buf_end_cpu_access(buf, DMA_FROM_DEVICE);

		if (ret > 0) {
			venc_staged_frames++;
			if (err)
				ret = err;
		}
	}
unlock:
	cannon_venc_release(enc->retain);
	return ret;
}

static int encode_input(struct enc_session *s, struct enc_input *in,
			unsigned int index, u8 *src, u8 *dst)
{
	int budget = DIV_ROUND_CLOSEST(in->rate, 8 * 30);
	int bytes, delta;

	if (s->restart || s->last_rate != in->rate) {
		s->qp = s->enc->henc ? 28 : 24;
		s->debt = 0;
		s->last_rate = in->rate;
	}
	s->qp = clamp(s->qp, in->min_qp, in->max_qp);
	bytes = encode_frame(s->enc, &in->m2m.vb.vb2_buf, src, dst, index, s->qp);
	if (bytes < 0)
		return bytes;

	s->debt = clamp(s->debt + bytes - budget, -4 * budget, 4 * budget);
	if (!index && in->gop > 1)
		return bytes;
	delta = bytes - budget + s->debt / 4;
	if (delta > budget / 8)
		s->qp += delta > budget ? 3 : 1;
	else if (delta < -budget / 8)
		s->qp -= delta < -budget / 2 ? 2 : 1;
	return bytes;
}

static void enc_worker(struct work_struct *work)
{
	struct enc_session *s = container_of(work, struct enc_session, work);
	struct cannon_enc *enc = s->enc;
	struct v4l2_m2m_ctx *m = s->fh.m2m_ctx;
	struct vb2_v4l2_buffer *src = v4l2_m2m_next_src_buf(m);
	struct vb2_v4l2_buffer *dst = v4l2_m2m_next_dst_buf(m);
	u8 *in = vb2_plane_vaddr(&src->vb2_buf, 0);
	u8 *out = vb2_plane_vaddr(&dst->vb2_buf, 0);
	struct cannon_picture pic = {};
	int len;

	if (s->enc->decode) {
		if (!s->enc->jobs)
			s->enc->first_ns = ktime_get_ns();
		if ((enc->mpeg || enc->hevc || enc->vp8 || enc->vp9) && vb2_plane_size(&dst->vb2_buf, 0) <
		    s->enc->pool.width * s->enc->pool.height * 3 / 2) {
			len = -ENOSPC;
		} else {
			len = s->enc->backend->submit(
				in, vb2_get_plane_payload(&src->vb2_buf, 0),
				s->restart, &pic);
		}
		if ((enc->hevc || enc->vp8 || enc->vp9) && len == -EPIPE) {
			const struct v4l2_event change = {
				.type = V4L2_EVENT_SOURCE_CHANGE,
				.u.src_change.changes = V4L2_EVENT_SRC_CH_RESOLUTION,
			};
			struct cannon_workspace *pool = &s->enc->pool;

			/* Keep the IDR queued until the new CAPTURE queue starts. */
			flush_work(&s->convert);
			WRITE_ONCE(s->resize, true);
			s->enc->backend->format(&pool->width, &pool->height,
						&pool->bs_size);
			v4l2_event_queue_fh(&s->fh, &change);
			dst = v4l2_m2m_dst_buf_remove(m);
			vb2_set_plane_payload(&dst->vb2_buf, 0, 0);
			dst->flags |= V4L2_BUF_FLAG_LAST;
			v4l2_m2m_buf_done(dst, VB2_BUF_STATE_DONE);
			v4l2_m2m_job_finish(s->enc->m2m, m);
			return;
		}
		s->restart = len < 0;
		if (len < 0)
			WRITE_ONCE(s->decode_failed, true);
	} else {
		struct enc_input *input = container_of(src, struct enc_input, m2m.vb);
		unsigned int index = s->next_frame;

		if (s->restart || input->force || index >= input->gop)
			index = 0;
		len = encode_input(s, input, index, in, out);
		pic.kind = index ? CANNON_P : CANNON_IDR;
		s->restart = len < 0;
		s->next_frame = index + 1;
	}
	if (len < 0)
		dev_err_ratelimited(s->enc->v4l2.dev, "frame failed: %d\n",
				    len);

	guard(mutex)(&s->drain);
	/* No previous buffer may be overtaken, even on an error. */
	if (s->enc->decode)
		flush_work(&s->convert);
	/* A packet containing only invisible VP8/VP9 frames consumes OUTPUT,
	 * but the queued CAPTURE buffer belongs to the next display frame.
	 * When draining, return a single empty LAST instead. */
	if ((enc->vp8 || enc->vp9) && !len) {
		src = v4l2_m2m_src_buf_remove(m);
		src->sequence = s->src_seq++;
		if (v4l2_m2m_is_last_draining_src_buf(m, src)) {
			dst = v4l2_m2m_dst_buf_remove(m);
			dst->sequence = s->dst_seq++;
			vb2_set_plane_payload(&dst->vb2_buf, 0, 0);
			v4l2_m2m_last_buffer_done(m, dst);
		}
		v4l2_m2m_buf_done(src, VB2_BUF_STATE_DONE);
		v4l2_m2m_job_finish(s->enc->m2m, m);
		return;
	}
	if (len < 0)
		return_anchor(s, VB2_BUF_STATE_ERROR);
	v4l2_m2m_buf_copy_metadata(src, dst);
	src->sequence = s->src_seq++;
	if (!s->enc->decode || len < 0)
		dst->sequence = s->dst_seq++;
	dst->field = V4L2_FIELD_NONE;
	dst->flags &= ~(V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_PFRAME |
			V4L2_BUF_FLAG_BFRAME | V4L2_BUF_FLAG_LAST);
	if (len > 0)
		dst->flags |= pic.kind == CANNON_P ? V4L2_BUF_FLAG_PFRAME :
			      pic.kind == CANNON_B ? V4L2_BUF_FLAG_BFRAME :
						     V4L2_BUF_FLAG_KEYFRAME;
	vb2_set_plane_payload(&dst->vb2_buf, 0, len > 0 ? len : 0);
	if (v4l2_m2m_is_last_draining_src_buf(m, src)) {
		if (s->deferred) {
			s->deferred->flags |= V4L2_BUF_FLAG_LAST;
			pic.release = true;
		} else {
			dst->flags |= V4L2_BUF_FLAG_LAST;
			pic.delay = 0;
		}
		v4l2_m2m_mark_stopped(m);
	}
	if (s->enc->decode && len > 0) {
		src = v4l2_m2m_src_buf_remove(m);
		s->pending_dst = v4l2_m2m_dst_buf_remove(m);
		s->pic = pic;
		s->enc->jobs++;
		queue_work(system_unbound_wq, &s->convert);
		/* The decoder has consumed the compressed bytes and metadata.
		 * Let single-input clients submit the next packet while MDP
		 * owns CAPTURE. No worker may read src after this point.
		 */
		v4l2_m2m_buf_done(src, VB2_BUF_STATE_DONE);
		/* Mixed multi-reference streams reuse one non-reference bank. */
		if (pic.drain_bank)
			flush_work(&s->convert);
		v4l2_m2m_job_finish(s->enc->m2m, m);
		return;
	}
	v4l2_m2m_buf_done_and_job_finish(s->enc->m2m, m,
					 len > 0 ? VB2_BUF_STATE_DONE :
						   VB2_BUF_STATE_ERROR);
}

static void enc_run(void *priv)
{
	struct enc_session *s = priv;

	schedule_work(&s->work);
}

static int codec_ready(void *priv)
{
	struct enc_session *s = priv;

	return !READ_ONCE(s->resize);
}

static const struct v4l2_m2m_ops enc_ops = {
	.device_run = enc_run,
	.job_ready = codec_ready,
};

static int request_codec(struct cannon_enc *enc, unsigned int width, unsigned int height);

static unsigned int enc_bs_size(unsigned int height)
{
	return height == 2160 ? SZ_16M : height == 240 ? SZ_1M : SZ_4M;
}

/* Reserve the larger of the two headers before the VCU is loaded. */
#define ENC_HEADROOM 128

static unsigned int image_size(struct cannon_enc *enc, unsigned int type)
{
	if (!!V4L2_TYPE_IS_OUTPUT(type) != enc->decode)
		return enc->pool.width * enc->pool.height * 3 / 2;
	if (enc->direct)
		return enc->pool.bs_size + ENC_HEADROOM;
	return enc->decode ?
		       enc->pool.bs_size :
		       enc->pool.bs_size + enc->pool.header_size + sizeof(aud);
}

static int setup(struct vb2_queue *q, unsigned int *count, unsigned int *planes,
		 unsigned int sizes[], struct device *devices[])
{
	struct enc_session *s = vb2_get_drv_priv(q);
	struct cannon_enc *enc = s->enc;

	if (enc->direct) {
		unsigned int used = vb2_get_num_buffers(q);
		int ret;

		if (!cannon_image_allowed())
			return -EPERM;
		if (!enc->raw_set || !enc->coded_set ||
		    (*planes && (*planes != 1 || sizes[0] != image_size(enc, q->type))))
			return -EINVAL;
		if (used >= 8)
			return -ENOBUFS;
		*count = min(*count, 8U - used);
		if (!enc->backend) {
			ret = request_codec(enc, enc->pool.width, enc->pool.height);
			if (ret)
				return ret;
		}
	}
	if (!s->enc->backend || s->enc->pending_size)
		return -EAGAIN;
	if (*planes && (*planes != 1 || sizes[0] < image_size(s->enc, q->type)))
		return -EINVAL;
	*planes = 1;
	sizes[0] = image_size(s->enc, q->type);
	/* Export a tight NV12 image with room for the chroma fetch of the
	 * last VENC CTU. The extra bytes never enter the visible payload. */
	if (enc->decode && !V4L2_TYPE_IS_OUTPUT(q->type))
		sizes[0] += enc->pool.width * (ALIGN(enc->pool.height, 32) -
					       enc->pool.height) / 2;
	return 0;
}

static int prepare(struct vb2_buffer *b)
{
	struct enc_session *s = vb2_get_drv_priv(b->vb2_queue);
	unsigned int size = image_size(s->enc, b->type);
	bool out = V4L2_TYPE_IS_OUTPUT(b->type);

	if (vb2_plane_size(b, 0) < size ||
	    (out && (s->enc->decode ? (!vb2_get_plane_payload(b, 0) ||
				vb2_get_plane_payload(b, 0) > size) :
			       vb2_get_plane_payload(b, 0) < size)))
		return -EINVAL;
	to_vb2_v4l2_buffer(b)->field = V4L2_FIELD_NONE;
	if (!out || !s->enc->decode)
		vb2_set_plane_payload(b, 0, out ? size : 0);
	return 0;
}

static void enqueue(struct vb2_buffer *b)
{
	struct enc_session *s = vb2_get_drv_priv(b->vb2_queue);
	struct v4l2_m2m_ctx *m = s->fh.m2m_ctx;
	struct vb2_v4l2_buffer *buf = to_vb2_v4l2_buffer(b);

	if (!V4L2_TYPE_IS_OUTPUT(b->type) && v4l2_m2m_dst_buf_is_last(m)) {
		buf->sequence = s->dst_seq++;
		v4l2_m2m_last_buffer_done(m, buf);
		return;
	}
	v4l2_m2m_buf_queue(m, buf);
}

static int start(struct vb2_queue *q, unsigned int count)
{
	struct enc_session *s = vb2_get_drv_priv(q);

	if (V4L2_TYPE_IS_OUTPUT(q->type))
		s->src_seq = 0;
	else {
		s->dst_seq = 0;
		WRITE_ONCE(s->resize, false);
	}
	s->restart = true;
	v4l2_m2m_update_start_streaming_state(s->fh.m2m_ctx, q);
	return 0;
}

static void stop(struct vb2_queue *q)
{
	struct enc_session *s = vb2_get_drv_priv(q);
	struct v4l2_m2m_ctx *m = s->fh.m2m_ctx;
	struct vb2_v4l2_buffer *buf;

	flush_work(&s->work);
	flush_work(&s->convert);
	return_anchor(s, VB2_BUF_STATE_ERROR);
	v4l2_m2m_update_stop_streaming_state(m, q);
	while ((buf = V4L2_TYPE_IS_OUTPUT(q->type) ?
			      v4l2_m2m_src_buf_remove(m) :
			      v4l2_m2m_dst_buf_remove(m)))
		v4l2_m2m_buf_done(buf, VB2_BUF_STATE_ERROR);
}

static const struct vb2_ops qops = {
	.queue_setup = setup,
	.buf_prepare = prepare,
	.buf_queue = enqueue,
	.start_streaming = start,
	.stop_streaming = stop,
};

static int queues_init(void *priv, struct vb2_queue *src, struct vb2_queue *dst)
{
	struct enc_session *s = priv;
	struct vb2_queue *q;
	int i, ret;

	for (i = 0; i < 2; i++) {
		q = i ? dst : src;
		q->type = i ? V4L2_BUF_TYPE_VIDEO_CAPTURE :
			      V4L2_BUF_TYPE_VIDEO_OUTPUT;
		q->io_modes = VB2_MMAP;
		if (!s->enc->decode && q == src)
			q->io_modes |= VB2_DMABUF;
		q->drv_priv = s;
		q->buf_struct_size = !s->enc->decode && q == src ?
					     sizeof(struct enc_input) :
					     sizeof(struct v4l2_m2m_buffer);
		q->ops = &qops;
		q->mem_ops = &vb2_vmalloc_memops;
		q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
		q->lock = &s->enc->lock;
		ret = vb2_queue_init(q);
		if (ret)
			return ret;
	}
	return 0;
}

static int bind_encoder(struct cannon_enc *enc)
{
	unsigned int i;
	int ret;

	ret = enc->backend->claim(enc->v4l2.dev, &enc->pool);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(frame_regs); i++) {
		const struct reg_template *r = &enc->pool.regs[i];

		if (!r->min_bytes)
			continue;
		if (!enc->pool.cpu[i] || !IS_ALIGNED(enc->pool.dma[i], 16) ||
		    upper_32_bits(enc->pool.dma[i] + r->min_bytes - 1))
			return -ERANGE;
		switch (r->reg) {
		case 0x6c:
			enc->y = enc->pool.cpu[i];
			break;
		case 0x70:
			enc->uv = enc->pool.cpu[i];
			break;
		case 0x64:
			enc->bs = enc->pool.cpu[i];
			break;
		}
	}
	return enc->y && enc->uv && enc->bs ? 0 : -ENODATA;
}

/* Flush both work items before returning ownership to the shared engine. */
static void detach_backend(struct cannon_enc *enc)
{
	if (enc->retain)
		return;
	if (enc->backend)
		cannon_session_end(enc->backend, !enc->decode);
	enc->backend = NULL;
	enc->pool = (struct cannon_workspace){};
	enc->henc = NULL;
	enc->y = enc->uv = enc->bs = NULL;
}

/* Clients such as GStreamer read both controls during negotiation.
 * These fields are fixed in the SPS. Allow setting only matching values.
 */
static void format_controls(struct cannon_enc *enc, bool avc)
{
	unsigned int h = enc->pool.height;
	int al = h == 2160 ? V4L2_MPEG_VIDEO_H264_LEVEL_5_1 :
		 h == 1080 ? V4L2_MPEG_VIDEO_H264_LEVEL_4_0 :
			     V4L2_MPEG_VIDEO_H264_LEVEL_3_1;
	int hl = h == 2160 ? V4L2_MPEG_VIDEO_HEVC_LEVEL_5_1 :
		 h == 1080 ? V4L2_MPEG_VIDEO_HEVC_LEVEL_4 :
		 h == 720 ? V4L2_MPEG_VIDEO_HEVC_LEVEL_3_1 :
			    V4L2_MPEG_VIDEO_HEVC_LEVEL_2;
	int tier = h == 2160 ? V4L2_MPEG_VIDEO_HEVC_TIER_HIGH :
			       V4L2_MPEG_VIDEO_HEVC_TIER_MAIN;

	mutex_lock(enc->controls.lock);
	__v4l2_ctrl_modify_range(enc->avc_level, al, al, 0, al);
	__v4l2_ctrl_modify_range(enc->hevc_level, hl, hl, 0, hl);
	__v4l2_ctrl_modify_range(enc->hevc_tier, tier, tier, 0, tier);
	v4l2_ctrl_activate(enc->min_qp, avc);
	v4l2_ctrl_activate(enc->max_qp, avc);
	mutex_unlock(enc->controls.lock);
}

static void reset_controls(struct cannon_enc *enc)
{
	format_controls(enc, !enc->henc);
	v4l2_ctrl_s_ctrl(enc->rate, enc->pool.target_rate ?: 1000000);
	v4l2_ctrl_s_ctrl(enc->gop, enc->direct ? CANNON_GOP_MAX : 1);
	v4l2_ctrl_s_ctrl(enc->min_qp, 2);
	v4l2_ctrl_s_ctrl(enc->max_qp, 51);
}

static void clear_workspace(struct cannon_enc *enc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(frame_regs); i++)
		if (enc->pool.cpu[i] && enc->pool.regs[i].reg != 0x8c)
			memset(enc->pool.cpu[i], 0,
			       enc->pool.regs[i].min_bytes);
}

static unsigned long venc_reopens;
module_param(venc_reopens, ulong, 0444);

/* enc_release flushes both workers and drops the old backend before the
 * next open. Only a fully drained failure may start a fresh IDR session.
 * An unconfirmed stop pins the engine, PM reference and DMA attachments. */
static int recover_encoder(struct cannon_enc *enc)
{
	struct device *dev;
	u32 busy;
	int ret;

	if (enc->retain || enc->backend || enc->decode)
		return -EIO;
	dev = &enc->larb->dev;
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return ret;
	ret = readl_poll_timeout(enc->smi, busy, !busy, 100, 20000);
	if (!ret && (readl(enc->regs + 0x5c) || readl(enc->smi)))
		ret = -EBUSY;
	if (!ret) {
		enc->wedged = false;
		venc_reopens++;
	}
	pm_runtime_put_sync(dev);
	return ret;
}

static int enc_open(struct file *file)
{
	struct cannon_enc *enc = video_drvdata(file);
	struct enc_session *s;
	int ret;

	if (!cannon_image_allowed())
		return -EPERM;
	if (atomic_xchg(&enc->opened, 1))
		return -EBUSY;
	if (enc->wedged) {
		ret = recover_encoder(enc);
		if (ret) {
			atomic_set_release(&enc->opened, 0);
			return ret;
		}
	}
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s) {
		atomic_set_release(&enc->opened, 0);
		return -ENOMEM;
	}
	enc->direct = !enc->decode;
	enc->raw_set = enc->coded_set = enc->want_hevc = false;
	enc->pool.width = enc->mpeg == 263 ? 176 : 320;
	enc->pool.height = enc->mpeg == 263 ? 144 : 240;
	enc->pool.bs_size = SZ_1M;
	enc->pending_size = true;
	if (enc->direct)
		reset_controls(enc);
	enc->force = false;
	s->enc = enc;
	mutex_init(&s->drain);
	INIT_WORK(&s->work, enc_worker);
	INIT_WORK(&s->convert, convert_worker);
	v4l2_fh_init(&s->fh, video_devdata(file));
	s->fh.m2m_ctx = v4l2_m2m_ctx_init(enc->m2m, s, queues_init);
	if (IS_ERR(s->fh.m2m_ctx)) {
		ret = PTR_ERR(s->fh.m2m_ctx);
		detach_backend(enc);
		v4l2_fh_exit(&s->fh);
		kfree(s);
		atomic_set_release(&enc->opened, 0);
		return ret;
	}
	v4l2_fh_add(&s->fh, file);
	return 0;
}

static int enc_release(struct file *file)
{
	struct enc_session *s =
		container_of(file->private_data, struct enc_session, fh);

	struct cannon_enc *enc = s->enc;

	v4l2_m2m_ctx_release(s->fh.m2m_ctx);
	flush_work(&s->work);
	flush_work(&s->convert);
	if (enc->decode && enc->jobs) {
		dev_info(enc->v4l2.dev,
			 "decoded=%u span_us=%llu convert_us=%llu first_us=%llu\n",
			 enc->jobs,
			 (enc->last_ns - enc->first_ns) / 1000,
			 enc->out_ns / 1000,
			 (enc->first_done_ns - enc->first_ns) / 1000);
		enc->first_done_ns = 0;
		enc->jobs = 0;
		enc->out_ns = 0;
	} else if (enc->jobs) {
		dev_info(
			enc->v4l2.dev,
			"frames=%u span_us=%llu setup_us=%llu hardware_us=%llu output_us=%llu\n",
			enc->jobs, (enc->last_ns - enc->first_ns) / 1000,
			enc->in_ns / 1000, enc->hw_ns / 1000,
			enc->out_ns / 1000);
		enc->jobs = 0;
		enc->in_ns = enc->hw_ns = enc->out_ns = 0;
	}
	v4l2_fh_del(&s->fh, file);
	v4l2_fh_exit(&s->fh);
	detach_backend(enc);
	atomic_set_release(&enc->opened, 0);
	kfree(s);
	return 0;
}

static const struct v4l2_file_operations fops = {
	.owner = THIS_MODULE,
	.open = enc_open,
	.release = enc_release,
	.unlocked_ioctl = video_ioctl2,
	.poll = v4l2_m2m_fop_poll,
	.mmap = v4l2_m2m_fop_mmap,
};

static int querycap(struct file *file, void *priv, struct v4l2_capability *cap)
{
	struct cannon_enc *enc = video_drvdata(file);

	strscpy(cap->driver, enc->driver_name);
	strscpy(cap->card, video_devdata(file)->name);
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s", enc->driver_name);
	return 0;
}

static int enum_fmt(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	struct cannon_enc *enc = video_drvdata(file);

	if (enc->direct && !V4L2_TYPE_IS_OUTPUT(f->type) && f->index == 1) {
		f->pixelformat = V4L2_PIX_FMT_HEVC;
		f->flags = V4L2_FMT_FLAG_COMPRESSED;
		return 0;
	}
	if (f->index)
		return -EINVAL;
	if (!!V4L2_TYPE_IS_OUTPUT(f->type) != enc->decode)
		f->pixelformat = V4L2_PIX_FMT_NV12;
	else {
		f->pixelformat = enc->fourcc;
		f->flags = V4L2_FMT_FLAG_COMPRESSED;
		if (enc->decode && (enc->hevc || enc->vp8 || enc->vp9))
			f->flags |= V4L2_FMT_FLAG_DYN_RESOLUTION;
	}
	return 0;
}

static const struct v4l2_frmsize_discrete profiles[] = {
	{ 320, 240 }, { 1280, 720 }, { 1920, 1080 }, { 3840, 2160 }
};

static int enum_sizes(struct file *file, void *priv, struct v4l2_frmsizeenum *f)
{
	struct cannon_enc *enc = video_drvdata(file);

	if (enc->mpeg) {
		if (f->pixel_format != enc->fourcc &&
		    f->pixel_format != V4L2_PIX_FMT_NV12)
			return -EINVAL;
		if (enc->mpeg == 263) {
			if (f->index >= ARRAY_SIZE(h263_sizes))
				return -EINVAL;
			f->type = V4L2_FRMSIZE_TYPE_DISCRETE;
			f->discrete = h263_sizes[f->index];
			return 0;
		}
		if (f->index)
			return -EINVAL;
		f->type = V4L2_FRMSIZE_TYPE_STEPWISE;
		f->stepwise = (struct v4l2_frmsize_stepwise) {
			.min_width = 160, .max_width = enc->mpeg == 2 ? 1920 : 1280,
			.min_height = 128, .max_height = enc->mpeg == 2 ? 1088 : 720,
			.step_width = 16, .step_height = 16,
		};
		return 0;
	}
	if (enc->decode) {
		if (f->index || (f->pixel_format != enc->fourcc &&
				 f->pixel_format != V4L2_PIX_FMT_NV12))
			return -EINVAL;
		if (enc->hevc || enc->vp8 || enc->vp9) {
			f->type = V4L2_FRMSIZE_TYPE_STEPWISE;
			f->stepwise = (struct v4l2_frmsize_stepwise) {
				.min_width = 320, .max_width = enc->vp8 ? VP8_MAX_W : DEC_MAX_W,
				.step_width = enc->vp8 ? 2 : 64,
				.min_height = 240, .max_height = enc->vp8 ? VP8_MAX_H : DEC_MAX_H,
				.step_height = enc->vp8 ? 2 : 8,
			};
			return 0;
		}
		f->type = V4L2_FRMSIZE_TYPE_STEPWISE;
		f->stepwise = (struct v4l2_frmsize_stepwise) {
			.min_width = DEC_MIN_W, .max_width = DEC_MAX_W, .step_width = 2,
			.min_height = DEC_MIN_H, .max_height = DEC_MAX_H, .step_height = 2,
		};
		return 0;
	}
	if (f->index >= ARRAY_SIZE(profiles) ||
	    (f->pixel_format != V4L2_PIX_FMT_NV12 &&
	     f->pixel_format != V4L2_PIX_FMT_H264 &&
	     f->pixel_format != V4L2_PIX_FMT_HEVC))
		return -EINVAL;
	f->type = V4L2_FRMSIZE_TYPE_DISCRETE;
	f->discrete = profiles[f->index];
	return 0;
}

static const struct v4l2_fract enc_period = { 1, 30 };

static int enum_intervals(struct file *file, void *priv,
			  struct v4l2_frmivalenum *iv)
{
	unsigned int i;

	if (iv->index || (iv->pixel_format != V4L2_PIX_FMT_NV12 &&
			  iv->pixel_format != V4L2_PIX_FMT_H264 &&
			  iv->pixel_format != V4L2_PIX_FMT_HEVC))
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(profiles); i++) {
		if (profiles[i].width != iv->width || profiles[i].height != iv->height)
			continue;
		iv->type = V4L2_FRMIVAL_TYPE_DISCRETE;
		iv->discrete = enc_period;
		return 0;
	}
	return -EINVAL;
}

/* The converter writes tightly packed NV12 without coded-frame padding.
 * Use the same dimensions as G_FMT, including after SOURCE_CHANGE.
 */
static int dec_selection(struct file *file, void *priv, struct v4l2_selection *sel)
{
	struct cannon_enc *enc = video_drvdata(file);

	if (sel->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
		return -EINVAL;
	switch (sel->target) {
	case V4L2_SEL_TGT_COMPOSE:
	case V4L2_SEL_TGT_COMPOSE_DEFAULT:
	case V4L2_SEL_TGT_COMPOSE_BOUNDS:
	case V4L2_SEL_TGT_COMPOSE_PADDED:
		sel->r = (struct v4l2_rect) {
			.width = enc->pool.width,
			.height = enc->pool.height,
		};
		sel->flags = 0;
		return 0;
	default:
		return -EINVAL;
	}
}

/* The encoder consumes the complete, tightly packed NV12 input. */
static int enc_selection(struct file *file, void *priv, struct v4l2_selection *sel)
{
	struct cannon_enc *enc = video_drvdata(file);

	if (sel->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return -EINVAL;
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
		sel->r = (struct v4l2_rect) {
			.width = enc->pool.width, .height = enc->pool.height,
		};
		sel->flags = 0;
		return 0;
	default:
		return -EINVAL;
	}
}

static int fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct cannon_enc *enc = video_drvdata(file);
	bool raw = !!V4L2_TYPE_IS_OUTPUT(f->type) != enc->decode;

	f->fmt.pix = (struct v4l2_pix_format){
		.width = enc->pool.width,
		.height = enc->pool.height,
		.field = V4L2_FIELD_NONE,
		.pixelformat = raw ? V4L2_PIX_FMT_NV12 :
			       (enc->want_hevc ? V4L2_PIX_FMT_HEVC : enc->fourcc),
		.bytesperline = raw ? enc->pool.width : 0,
		.sizeimage = image_size(enc, f->type),
		.colorspace = enc->pool.height == 240 ?
				      V4L2_COLORSPACE_SMPTE170M :
				      V4L2_COLORSPACE_REC709,
	};
	return 0;
}

/* Negotiate both queues without borrowing the active decoder or powering
 * the encoder. Some clients try zero-sized formats during device discovery.
 */
static int direct_fmt(struct cannon_enc *enc, struct v4l2_format *f, bool commit)
{
	struct v4l2_pix_format *pix = &f->fmt.pix;
	bool raw = V4L2_TYPE_IS_OUTPUT(f->type);
	bool h265 = pix->pixelformat == V4L2_PIX_FMT_HEVC;
	unsigned int w = pix->width ?: enc->pool.width;
	unsigned int h = pix->height ?: enc->pool.height;
	unsigned int i, best = 0;
	u64 distance = U64_MAX;

	/* Use identical rounding for TRY_FMT and S_FMT. Never change the
	 * dimensions of a queue already negotiated by the other side.
	 */
	for (i = 0; i < ARRAY_SIZE(profiles); i++) {
		u64 diff = abs((s64)w - profiles[i].width) +
			   abs((s64)h - profiles[i].height);

		if (diff < distance) {
			best = i;
			distance = diff;
		}
	}
	w = profiles[best].width;
	h = profiles[best].height;
	if (raw ? enc->coded_set : enc->raw_set) {
		w = enc->pool.width;
		h = enc->pool.height;
	}
	if (commit) {
		if (enc->backend)
			return -EBUSY;
		enc->pool.width = w;
		enc->pool.height = h;
		enc->pool.bs_size = enc_bs_size(h);
		if (raw) {
			enc->raw_set = true;
		} else {
			enc->coded_set = true;
			enc->want_hevc = h265;
		}
		format_controls(enc, !enc->want_hevc);
	}
	*pix = (struct v4l2_pix_format){
		.width = w, .height = h, .field = V4L2_FIELD_NONE,
		.pixelformat = raw ? V4L2_PIX_FMT_NV12 : (h265 ? V4L2_PIX_FMT_HEVC : V4L2_PIX_FMT_H264),
		.bytesperline = raw ? w : 0,
		.sizeimage = raw ? w * h * 3 / 2 : enc_bs_size(h) + ENC_HEADROOM,
		.colorspace = h == 240 ? V4L2_COLORSPACE_SMPTE170M : V4L2_COLORSPACE_REC709,
	};
	return 0;
}

static int try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct cannon_enc *enc = video_drvdata(file);
	unsigned int w = f->fmt.pix.width, h = f->fmt.pix.height;

	if (enc->direct)
		return direct_fmt(enc, f, false);
	if (enc->pending_size && enc->vp8 && w && h && !vp8_size_ok(w, h))
		return -EINVAL;
	if (enc->pending_size && (enc->hevc || enc->vp9) && w && h &&
	    (!cannon_size_ok(w, h) || w % 64 || h % 8))
		return -EINVAL;
	if (!enc->pending_size || !(enc->mpeg ? mpeg_size_ok(enc->mpeg, w, h) : cannon_size_ok(w, h)))
		return fmt(file, priv, f);
	fmt(file, priv, f);
	f->fmt.pix.width = w;
	f->fmt.pix.height = h;
	f->fmt.pix.colorspace = h == 240 ? V4L2_COLORSPACE_SMPTE170M :
					  V4L2_COLORSPACE_REC709;
	if (V4L2_TYPE_IS_OUTPUT(f->type)) {
		f->fmt.pix.sizeimage = !enc->mpeg && !enc->hevc && !enc->vp8 && !enc->vp9 && w == 320 && h == 240 ? SZ_64K : SZ_1M;
	} else {
		f->fmt.pix.bytesperline = w;
		f->fmt.pix.sizeimage = w * h * 3 / 2;
	}
	return 0;
}

static bool matches_request(struct cannon_enc *enc, unsigned int w, unsigned int h)
{
	if (!enc->backend)
		return false;
	if (enc->decode)
		return enc->pending_size;
	return !enc->pending_size && enc->want_hevc == !!enc->henc &&
	       enc->pool.width == w && enc->pool.height == h &&
	       enc->pool.bs_size == enc_bs_size(h) &&
	       enc->pool.header_size <= ENC_HEADROOM - sizeof(aud);
}

static int request_codec(struct cannon_enc *enc, unsigned int width, unsigned int height)
{
	const struct cannon_codec_ops *ops;
	int ret;

	ops = cannon_session_begin(enc->want_hevc ? V4L2_PIX_FMT_HEVC : enc->fourcc,
				   !enc->decode, width, height);
	if (IS_ERR(ops))
		return PTR_ERR(ops);
	enc->backend = ops;
	if (enc->decode)
		return 0;
	enc->pending_size = false;
	ret = bind_encoder(enc);
	if (!ret && enc->want_hevc) {
		enc->henc = henc_preset(height);
		if (!enc->henc || !enc->pool.header_size ||
		    enc->pool.header_size > sizeof(enc->henc->header))
			ret = -EINVAL;
	}
	if (!ret && !matches_request(enc, width, height))
		ret = -EINVAL;
	if (ret) {
		detach_backend(enc);
		enc->pending_size = true;
		enc->pool.width = width;
		enc->pool.height = height;
		enc->pool.bs_size = enc_bs_size(height);
		return ret;
	}
	clear_workspace(enc);
	cannon_venc_ready();
	return 0;
}

static int set_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct v4l2_fh *fh = file_to_v4l2_fh(file);
	struct cannon_enc *enc = video_drvdata(file);

	if (vb2_is_busy(v4l2_m2m_get_vq(fh->m2m_ctx, f->type)))
		return -EBUSY;
	if (enc->direct)
		return direct_fmt(enc, f, true);
	if (!enc->backend) {
		struct v4l2_pix_format *pix = &f->fmt.pix;
		int ret;

		if (!enc->decode || !cannon_image_allowed() || !enc->pending_size)
			return -EAGAIN;
		if (!V4L2_TYPE_IS_OUTPUT(f->type) ||
		    pix->pixelformat != enc->fourcc ||
		    !(enc->mpeg ? mpeg_size_ok(enc->mpeg, pix->width, pix->height) :
		      cannon_size_ok(pix->width, pix->height)))
			return -EINVAL;
		if (enc->vp8 && !vp8_size_ok(pix->width, pix->height))
			return -EINVAL;
		if ((enc->hevc || enc->vp9) && (pix->width % 64 || pix->height % 8))
			return -EINVAL;
		if (enc->vp9 && (pix->width > VP9_MAX_W || pix->height > VP9_MAX_H))
			return -EINVAL;
		ret = request_codec(enc, pix->width, pix->height);
		if (ret)
			return ret;
	}
	if (enc->pending_size) {
		struct v4l2_pix_format *pix = &f->fmt.pix;
		int ret;

		if (!V4L2_TYPE_IS_OUTPUT(f->type) ||
		    pix->pixelformat != enc->fourcc)
			return -EINVAL;
		ret = enc->backend->select_size(pix->width, pix->height);
		if (!ret)
			ret = enc->backend->format(&enc->pool.width, &enc->pool.height,
						   &enc->pool.bs_size);
		if (ret) {
			detach_backend(enc);
			return ret;
		}
		enc->pending_size = false;
	}
	return fmt(file, priv, f);
}

static int enc_cmd(struct file *file, void *priv, struct v4l2_encoder_cmd *cmd)
{
	struct enc_session *s =
		container_of(file_to_v4l2_fh(file), struct enc_session, fh);

	guard(mutex)(&s->drain);
	return v4l2_m2m_ioctl_encoder_cmd(file, priv, cmd);
}

static int dec_cmd(struct file *file, void *priv, struct v4l2_decoder_cmd *cmd)
{
	struct enc_session *s =
		container_of(file_to_v4l2_fh(file), struct enc_session, fh);

	guard(mutex)(&s->drain);
	flush_work(&s->convert);
	if (cmd->cmd == V4L2_DEC_CMD_STOP && s->deferred &&
	    !v4l2_m2m_next_src_buf(s->fh.m2m_ctx))
		return_anchor(s, VB2_BUF_STATE_DONE);
	return v4l2_m2m_ioctl_decoder_cmd(file, priv, cmd);
}

static int codec_subscribe(struct v4l2_fh *fh,
			   const struct v4l2_event_subscription *sub)
{
	struct cannon_enc *enc = video_get_drvdata(fh->vdev);

	if ((enc->hevc || enc->vp8 || enc->vp9) && sub->type == V4L2_EVENT_SOURCE_CHANGE && !sub->id)
		return v4l2_src_change_event_subscribe(fh, sub);
	if (sub->type != V4L2_EVENT_EOS || sub->id)
		return -EINVAL;
	return v4l2_event_subscribe(fh, sub, 1, NULL);
}

static int codec_dqbuf(struct file *file, void *priv, struct v4l2_buffer *buf)
{
	struct enc_session *s = container_of(file_to_v4l2_fh(file),
					     struct enc_session, fh);
	const struct v4l2_event eos = { .type = V4L2_EVENT_EOS };
	int ret;

	if (buf->type == V4L2_BUF_TYPE_VIDEO_CAPTURE && s->error_dequeued)
		return -EIO;
	ret = v4l2_m2m_ioctl_dqbuf(file, priv, buf);

	/* Some clients render zero-length buffers marked ERROR as pictures. */
	if (!ret && buf->type == V4L2_BUF_TYPE_VIDEO_CAPTURE &&
	    !buf->bytesused && (buf->flags & V4L2_BUF_FLAG_ERROR)) {
		/* libavcodec maps capture DQBUF errors to EOF. Give nonblocking
		 * clients one turn to observe the fatal error on OUTPUT QBUF. */
		if (s->enc->decode && (file->f_flags & O_NONBLOCK)) {
			s->error_dequeued = true;
			return -EAGAIN;
		}
		return -EIO;
	}
	/* Do not let a priority event overtake queued display pictures. */
	if (!ret && !READ_ONCE(s->resize) && buf->type == V4L2_BUF_TYPE_VIDEO_CAPTURE &&
	    (buf->flags & V4L2_BUF_FLAG_LAST))
		v4l2_event_queue_fh(file_to_v4l2_fh(file), &eos);
	return ret;
}

static int codec_interval(struct file *file, void *priv,
			  struct v4l2_streamparm *p)
{
	if (p->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return -EINVAL;
	p->parm.output = (struct v4l2_outputparm){
		.capability = V4L2_CAP_TIMEPERFRAME,
		.timeperframe = enc_period,
	};
	return 0;
}

static int force_key_frame(struct v4l2_ctrl *ctrl)
{
	struct cannon_enc *enc = container_of(ctrl->handler, struct cannon_enc,
					      controls);

	enc->force = true;
	return 0;
}

static const struct v4l2_ctrl_ops force_ops = {
	.s_ctrl = force_key_frame,
};

/* Capture the controls at QBUF, even for buffers queued before STREAMON.
 * The video node serializes control updates and queue operations.
 */
static int codec_qbuf(struct file *file, void *priv, struct v4l2_buffer *buf)
{
	struct v4l2_fh *fh = file_to_v4l2_fh(file);
	struct cannon_enc *enc = video_drvdata(file);
	struct vb2_buffer *vb;
	struct enc_input *input;
	int ret;

	if (enc->decode && READ_ONCE(container_of(fh, struct enc_session,
						  fh)->decode_failed))
		return -EIO;
	if (enc->decode || buf->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return v4l2_m2m_ioctl_qbuf(file, priv, buf);
	vb = vb2_get_buffer(v4l2_m2m_get_src_vq(fh->m2m_ctx), buf->index);
	if (!vb || vb->state != VB2_BUF_STATE_DEQUEUED)
		return -EINVAL;
	input = container_of(to_vb2_v4l2_buffer(vb), struct enc_input, m2m.vb);
	input->gop = v4l2_ctrl_g_ctrl(enc->gop);
	input->rate = v4l2_ctrl_g_ctrl(enc->rate);
	input->min_qp = v4l2_ctrl_g_ctrl(enc->min_qp);
	input->max_qp = v4l2_ctrl_g_ctrl(enc->max_qp);
	if (input->min_qp > input->max_qp)
		return -EINVAL;
	input->force = enc->force;
	ret = v4l2_m2m_ioctl_qbuf(file, priv, buf);
	if (!ret)
		enc->force = false;
	return ret;
}

/* Expose only controls implemented by this fixed-frame-rate path. */
static int enc_controls(struct cannon_enc *enc)
{
	struct v4l2_ctrl_handler *hdl = &enc->controls;
	unsigned int rate = 1000000;
	unsigned int joined = V4L2_MPEG_VIDEO_HEADER_MODE_JOINED_WITH_1ST_FRAME;

	v4l2_ctrl_handler_init(hdl, 14);
	v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_PROFILE,
			       V4L2_MPEG_VIDEO_H264_PROFILE_BASELINE, 0,
			       V4L2_MPEG_VIDEO_H264_PROFILE_BASELINE);
	v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_HEVC_PROFILE,
			       V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN, 0,
			       V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN);
	enc->avc_level = v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_LEVEL,
						V4L2_MPEG_VIDEO_H264_LEVEL_5_1, 0,
						V4L2_MPEG_VIDEO_H264_LEVEL_3_1);
	enc->hevc_level = v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_HEVC_LEVEL,
						 V4L2_MPEG_VIDEO_HEVC_LEVEL_5_1, 0,
						 V4L2_MPEG_VIDEO_HEVC_LEVEL_2);
	enc->hevc_tier = v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_HEVC_TIER,
						V4L2_MPEG_VIDEO_HEVC_TIER_HIGH, 0,
						V4L2_MPEG_VIDEO_HEVC_TIER_MAIN);
	v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_B_FRAMES, 0, 0, 1, 0);
	enc->gop = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_GOP_SIZE,
				     1, CANNON_GOP_MAX, 1, 1);
	v4l2_ctrl_new_std(hdl, &force_ops, V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME,
			  0, 0, 0, 0);
	enc->rate = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_BITRATE,
				      64000, 100000000, 1, rate);
	enc->min_qp = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_MIN_QP,
					0, 51, 1, 2);
	enc->max_qp = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_MAX_QP,
					0, 51, 1, 51);
	v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_FRAME_RC_ENABLE,
			  1, 1, 1, 1);
	v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_HEADER_MODE,
			       joined, BIT(0), joined);
	v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_MPEG_VIDEO_REPEAT_SEQ_HEADER, 1,
			  1, 1, 1);
	enc->node.ctrl_handler = hdl;
	return hdl->error;
}

/* Export only the converted NV12 queue, never the VDEC reference banks.
 * Consumers must finish reading before the client queues the slot again. */
static int dec_expbuf(struct file *file, void *priv, struct v4l2_exportbuffer *eb)
{
	if (eb->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || eb->plane ||
	    eb->flags != O_CLOEXEC)
		return -EINVAL;
	return v4l2_m2m_ioctl_expbuf(file, priv, eb);
}

/* A client can keep its fd open after discarding both queues. Return
 * VENC and any borrowed MDP power references without losing S_FMT. */
static int codec_reqbufs(struct file *file, void *priv, struct v4l2_requestbuffers *req)
{
	struct cannon_enc *enc = video_drvdata(file);
	struct v4l2_fh *fh = file_to_v4l2_fh(file);
	struct v4l2_m2m_ctx *m = fh->m2m_ctx;
	struct enc_session *s = container_of(fh, struct enc_session, fh);
	int ret = v4l2_m2m_ioctl_reqbufs(file, priv, req);

	if (!enc->decode && enc->backend && !enc->retain &&
	    (ret || !req->count) &&
	    !vb2_is_busy(v4l2_m2m_get_src_vq(m)) &&
	    !vb2_is_busy(v4l2_m2m_get_dst_vq(m))) {
		u32 w = enc->pool.width, h = enc->pool.height;

		flush_work(&s->work);
		flush_work(&s->convert);
		detach_backend(enc);
		enc->pool.width = w;
		enc->pool.height = h;
		enc->pool.bs_size = enc_bs_size(h);
		s->restart = true;
	}
	return ret;
}

static struct v4l2_ioctl_ops dec_ioctls;
static const struct v4l2_ioctl_ops ioctls = {
	.vidioc_querycap = querycap,
	.vidioc_g_selection = enc_selection,
	.vidioc_s_parm = codec_interval,
	.vidioc_g_parm = codec_interval,
	.vidioc_enum_fmt_vid_cap = enum_fmt,
	.vidioc_enum_fmt_vid_out = enum_fmt,
	.vidioc_enum_framesizes = enum_sizes,
	.vidioc_enum_frameintervals = enum_intervals,
	.vidioc_g_fmt_vid_cap = fmt,
	.vidioc_g_fmt_vid_out = fmt,
	.vidioc_try_fmt_vid_cap = try_fmt,
	.vidioc_try_fmt_vid_out = try_fmt,
	.vidioc_s_fmt_vid_cap = set_fmt,
	.vidioc_s_fmt_vid_out = set_fmt,
	.vidioc_reqbufs = codec_reqbufs,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = codec_qbuf,
	.vidioc_dqbuf = codec_dqbuf,
	.vidioc_subscribe_event = codec_subscribe,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
	.vidioc_try_encoder_cmd = v4l2_m2m_ioctl_try_encoder_cmd,
	.vidioc_encoder_cmd = enc_cmd,
};

static void drop_larb(void *data)
{
	platform_device_put(data);
}

static int register_codec(struct device *dev, struct cannon_enc *enc)
{
	struct video_device *node;
	int ret;

	mutex_init(&enc->lock);
	ret = v4l2_device_register(dev, &enc->v4l2);
	if (ret)
		return ret;
	enc->m2m = v4l2_m2m_init(&enc_ops);
	if (IS_ERR(enc->m2m)) {
		ret = PTR_ERR(enc->m2m);
		goto unregister;
	}
	node = &enc->node;
	strscpy(node->name, enc->card_name);
	node->v4l2_dev = &enc->v4l2;
	node->fops = &fops;
	node->ioctl_ops = enc->decode ? &dec_ioctls : &ioctls;
	node->release = video_device_release_empty;
	node->lock = &enc->lock;
	node->vfl_dir = VFL_DIR_M2M;
	node->device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	if (!enc->decode) {
		ret = enc_controls(enc);
		if (ret)
			goto controls;
	}
	video_set_drvdata(node, enc);
	ret = video_register_device(node, VFL_TYPE_VIDEO, -1);
	if (!ret)
		return 0;
controls:
	if (!enc->decode)
		v4l2_ctrl_handler_free(&enc->controls);
	v4l2_m2m_release(enc->m2m);
unregister:
	v4l2_device_unregister(&enc->v4l2);
	return ret;
}

static int enc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct device_node *np;
	struct cannon_enc *enc;

	struct resource *res;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") || !dev->pm_domain ||
	    !domain || !iommu_is_dma_domain(domain))
		return -ENODEV;
	enc = devm_kzalloc(dev, sizeof(*enc), GFP_KERNEL);
	if (!enc)
		return -ENOMEM;
	platform_set_drvdata(pdev, enc);
	enc->driver_name = "cannon-venc";
	enc->card_name = "Cannon H264/HEVC Encoder";
	enc->fourcc = V4L2_PIX_FMT_H264;
	np = of_parse_phandle(dev->of_node, "mediatek,larb", 0);
	if (!np)
		return -ENODEV;
	enc->larb = of_find_device_by_node(np);
	of_node_put(np);
	if (!enc->larb)
		return -EPROBE_DEFER;
	ret = devm_add_action_or_reset(dev, drop_larb, enc->larb);
	if (ret)
		return ret;
	if (!enc->larb->dev.driver || !enc->larb->dev.pm_domain)
		return -EPROBE_DEFER;
	res = platform_get_resource(enc->larb, IORESOURCE_MEM, 0);
	if (!res || res->start != 0x17010000 || resource_size(res) < SZ_4K)
		return -EINVAL;
	enc->smi = devm_ioremap(dev, res->start, SZ_4K);
	if (!enc->smi)
		return -ENOMEM;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res || res->start != 0x17020000 || resource_size(res) < SZ_8K)
		return -EINVAL;
	enc->regs = devm_ioremap_resource(dev, res);
	if (IS_ERR(enc->regs))
		return PTR_ERR(enc->regs);
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	return register_codec(dev, enc);
}

static void enc_remove(struct platform_device *pdev)
{
	struct cannon_enc *enc = platform_get_drvdata(pdev);

	video_unregister_device(&enc->node);
	if (!enc->decode)
		v4l2_ctrl_handler_free(&enc->controls);
	v4l2_m2m_release(enc->m2m);
	v4l2_device_unregister(&enc->v4l2);
}

static const struct of_device_id matches[] = { { .compatible =
							 "xiaomi,cannon-venc" },
					       {} };
static struct platform_driver cannon_driver = {
	.probe = enc_probe,
	.remove = enc_remove,
	.driver = {
		.name = "cannon-venc",
		.of_match_table = matches,
		.suppress_bind_attrs = true,
	},
};

/* Each decoder owns its V4L2 queues; all share one VDEC/MDP session. */
static const struct {
	u32 fourcc;
	const char *driver, *card;
	unsigned int mpeg;
} formats[] = {
	{ V4L2_PIX_FMT_H264, "cannon-vdec", "Cannon H264 Decoder" },
	{ V4L2_PIX_FMT_HEVC, "cannon-hevc", "Cannon HEVC Decoder" },
	{ V4L2_PIX_FMT_VP8, "cannon-vp8", "Cannon VP8 Decoder" },
	{ V4L2_PIX_FMT_VP9, "cannon-vp9", "Cannon VP9 Decoder" },
	{ V4L2_PIX_FMT_MPEG2, "cannon_mpeg2", "Cannon MPEG2 Decoder", 2 },
	{ V4L2_PIX_FMT_MPEG4, "cannon_mpeg4", "Cannon MPEG4 Decoder", 4 },
	{ V4L2_PIX_FMT_H263, "cannon_h263", "Cannon H263 Decoder", 263 },
};
static struct platform_device *decoders[ARRAY_SIZE(formats)];

static int dec_probe(struct platform_device *pdev)
{
	struct cannon_enc *enc;
	unsigned int i = pdev->id;

	if (i >= ARRAY_SIZE(formats))
		return -ENODEV;
	enc = devm_kzalloc(&pdev->dev, sizeof(*enc), GFP_KERNEL);
	if (!enc)
		return -ENOMEM;
	enc->decode = true;
	enc->fourcc = formats[i].fourcc;
	enc->card_name = formats[i].card;
	enc->driver_name = formats[i].driver;
	enc->mpeg = formats[i].mpeg;
	enc->vp8 = enc->fourcc == V4L2_PIX_FMT_VP8;
	enc->vp9 = enc->fourcc == V4L2_PIX_FMT_VP9;
	enc->hevc = enc->fourcc == V4L2_PIX_FMT_HEVC;
	platform_set_drvdata(pdev, enc);
	strscpy(enc->v4l2.name, enc->driver_name);
	return register_codec(&pdev->dev, enc);
}

static struct platform_driver dec_driver = {
	.probe = dec_probe, .remove = enc_remove,
	.driver = { .name = "cannon-vdec-m2m", .suppress_bind_attrs = true },
};

static void unregister_decoders(unsigned int count)
{
	while (count)
		platform_device_unregister(decoders[--count]);
	platform_driver_unregister(&dec_driver);
}

static int __init codec_init(void)
{
	unsigned int i;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	ret = cannon_vcu_register();
	if (ret)
		return ret;
	ret = platform_driver_register(&cannon_driver);
	if (ret)
		goto vcu;
	dec_ioctls = ioctls;
	dec_ioctls.vidioc_enum_frameintervals = NULL;
	dec_ioctls.vidioc_g_selection = dec_selection;
	dec_ioctls.vidioc_expbuf = dec_expbuf;
	dec_ioctls.vidioc_s_parm = NULL;
	dec_ioctls.vidioc_g_parm = NULL;
	dec_ioctls.vidioc_encoder_cmd = NULL;
	dec_ioctls.vidioc_try_encoder_cmd = NULL;
	dec_ioctls.vidioc_decoder_cmd = dec_cmd;
	dec_ioctls.vidioc_try_decoder_cmd = v4l2_m2m_ioctl_try_decoder_cmd;
	ret = platform_driver_register(&dec_driver);
	if (ret)
		goto encoder;
	for (i = 0; i < ARRAY_SIZE(formats); i++) {
		decoders[i] = platform_device_register_simple(dec_driver.driver.name, i, NULL, 0);
		if (IS_ERR(decoders[i])) {
			ret = PTR_ERR(decoders[i]);
			goto fail;
		}
		if (!device_is_bound(&decoders[i]->dev)) {
			ret = -ENODEV;
			i++;
			goto fail;
		}
	}
	ret = cannon_image_register();
	if (ret)
		goto fail;
	return 0;
fail:
	unregister_decoders(i);
encoder:
	platform_driver_unregister(&cannon_driver);
vcu:
	cannon_vcu_unregister();
	return ret;
}

static void __exit codec_exit(void)
{
	cannon_image_unregister();
	unregister_decoders(ARRAY_SIZE(formats));
	platform_driver_unregister(&cannon_driver);
	cannon_vcu_unregister();
}
module_init(codec_init);
module_exit(codec_exit);
MODULE_DEVICE_TABLE(of, matches);
MODULE_DESCRIPTION("Cannon V4L2 video encoders and decoders");
MODULE_LICENSE("GPL");
