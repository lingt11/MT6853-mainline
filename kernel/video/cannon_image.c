// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/platform_device.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-vmalloc.h>
#include "image.h"

struct image_node {
	struct video_device video;
	struct v4l2_device v4l2;
	struct v4l2_m2m_dev *m2m;
	struct mutex lock;
	bool jpeg;
};
static struct image_node nodes[2];
struct image_ctx {
	struct v4l2_fh fh;
	struct v4l2_ctrl_handler hdl;
	struct v4l2_ctrl *ctrl;
	struct work_struct work;
	struct image_node *node;
	struct transform t;
	u32 seq;
};
static struct image_ctx *ctx(void *priv)
{
	return container_of(priv, struct image_ctx, fh);
}
static bool is_jpeg(struct image_ctx *c, u32 type)
{
	return c->node->jpeg && !V4L2_TYPE_IS_OUTPUT(type);
}
static struct v4l2_pix_format *pix(struct image_ctx *c, u32 type)
{
	return V4L2_TYPE_IS_OUTPUT(type) ? &c->t.src : &c->t.dst;
}
static int query(struct file *f, void *priv, struct v4l2_capability *cap)
{
	struct image_node *n = video_drvdata(f);
	strscpy(cap->driver, n->jpeg ? "cannon-jpeg" : "cannon-mdp");
	strscpy(cap->card, n->video.name);
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s",
		 cap->driver);
	return 0;
}
static int enum_fmt(struct file *f, void *p, struct v4l2_fmtdesc *d)
{
	if (is_jpeg(ctx(file_to_v4l2_fh(f)), d->type)) {
		if (d->index)
			return -EINVAL;
		d->pixelformat = V4L2_PIX_FMT_JPEG;
		d->flags = V4L2_FMT_FLAG_COMPRESSED;
	} else {
		if (d->index > 1)
			return -EINVAL;
		d->pixelformat = d->index ? V4L2_PIX_FMT_NV21 :
					    V4L2_PIX_FMT_NV12;
	}
	return 0;
}

#define IMAGE_MIN_SIDE 64U
#define IMAGE_MAX_SIDE 4096U
#define IMAGE_MAX_ROWS 3072U
#define IMAGE_SRC_ALIGN 16U

/* ENUM_FRAMESIZES has neither a queue direction nor a pixel budget.
 * Report the common input/output rectangle. TRY_FMT additionally accepts
 * tall frames within the area limit and finer MDP output alignment.
 */
static int image_sizes(struct file *f, void *priv, struct v4l2_frmsizeenum *s)
{
	struct image_node *n = video_drvdata(f);

	if (s->index || (s->pixel_format != V4L2_PIX_FMT_NV12 &&
			 s->pixel_format != V4L2_PIX_FMT_NV21 &&
			 !(n->jpeg && s->pixel_format == V4L2_PIX_FMT_JPEG)))
		return -EINVAL;
	s->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	s->stepwise = (struct v4l2_frmsize_stepwise) {
		.min_width = IMAGE_MIN_SIDE, .max_width = IMAGE_MAX_SIDE,
		.step_width = IMAGE_SRC_ALIGN,
		.min_height = IMAGE_MIN_SIDE, .max_height = IMAGE_MAX_ROWS,
		.step_height = 2,
	};
	return 0;
}

static int try_fmt(struct file *f, void *p, struct v4l2_format *fmt)
{
	struct image_ctx *c = ctx(file_to_v4l2_fh(f));
	struct v4l2_pix_format *a = &fmt->fmt.pix;
	bool jpg = is_jpeg(c, fmt->type);
	u32 w = clamp_t(u32, a->width, IMAGE_MIN_SIDE, IMAGE_MAX_SIDE) &
		(V4L2_TYPE_IS_OUTPUT(fmt->type) ? ~(IMAGE_SRC_ALIGN - 1) : ~1U),
	    h = clamp_t(u32, a->height, IMAGE_MIN_SIDE, IMAGE_MAX_SIDE) & ~1U;
	if (jpg) {
		w = c->t.src.width;
		h = c->t.src.height;
	}
	if (w * h > IMAGE_MAX_SIDE * IMAGE_MAX_ROWS)
		return -EINVAL;
	*a = (struct v4l2_pix_format){
		.width = w,
		.height = h,
		.field = V4L2_FIELD_NONE,
		.pixelformat = jpg ? V4L2_PIX_FMT_JPEG :
			       a->pixelformat == V4L2_PIX_FMT_NV21 ?
				     V4L2_PIX_FMT_NV21 :
				     V4L2_PIX_FMT_NV12,
		.bytesperline = jpg ? 0 : w,
		.sizeimage = jpg ? w * h * 2 + SZ_64K : w * h * 3 / 2,
		.colorspace = V4L2_COLORSPACE_JPEG
	};
	return 0;
}
static int get_fmt(struct file *f, void *p, struct v4l2_format *fmt)
{
	fmt->fmt.pix = *pix(ctx(file_to_v4l2_fh(f)), fmt->type);
	return 0;
}
static bool busy(struct image_ctx *c)
{
	return vb2_is_busy(v4l2_m2m_get_src_vq(c->fh.m2m_ctx)) ||
	       vb2_is_busy(v4l2_m2m_get_dst_vq(c->fh.m2m_ctx));
}
static int set_fmt(struct file *f, void *p, struct v4l2_format *fmt)
{
	struct image_ctx *c = ctx(file_to_v4l2_fh(f));
	if (busy(c))
		return -EBUSY;
	if (try_fmt(f, p, fmt))
		return -EINVAL;
	*pix(c, fmt->type) = fmt->fmt.pix;
	if (V4L2_TYPE_IS_OUTPUT(fmt->type)) {
		struct v4l2_format out = *fmt;
		c->t.crop = (struct v4l2_rect){ 0, 0, c->t.src.width,
						c->t.src.height };
		out.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		try_fmt(f, p, &out);
		c->t.dst = out.fmt.pix;
	}
	return 0;
}
static int get_selection(struct file *f, void *p, struct v4l2_selection *s)
{
	struct image_ctx *c = ctx(file_to_v4l2_fh(f));
	s->flags = 0;
	if (s->type == V4L2_BUF_TYPE_VIDEO_CAPTURE && !c->node->jpeg) {
		switch (s->target) {
		case V4L2_SEL_TGT_COMPOSE:
		case V4L2_SEL_TGT_COMPOSE_DEFAULT:
		case V4L2_SEL_TGT_COMPOSE_BOUNDS:
		case V4L2_SEL_TGT_COMPOSE_PADDED:
			s->r = (struct v4l2_rect) {
				.width = c->t.dst.width, .height = c->t.dst.height,
			};
			return 0;
		default:
			return -EINVAL;
		}
	}
	if (s->type != V4L2_BUF_TYPE_VIDEO_OUTPUT)
		return -EINVAL;
	if (s->target == V4L2_SEL_TGT_CROP)
		s->r = c->t.crop;
	else if (s->target == V4L2_SEL_TGT_CROP_DEFAULT ||
		 s->target == V4L2_SEL_TGT_CROP_BOUNDS)
		s->r = (struct v4l2_rect){ 0, 0, c->t.src.width,
					   c->t.src.height };
	else
		return -EINVAL;
	return 0;
}
static int set_selection(struct file *f, void *p, struct v4l2_selection *s)
{
	struct image_ctx *c = ctx(file_to_v4l2_fh(f));
	struct v4l2_rect r = s->r;
	if (busy(c))
		return -EBUSY;
	if (s->type != V4L2_BUF_TYPE_VIDEO_OUTPUT || c->node->jpeg ||
	    s->target != V4L2_SEL_TGT_CROP || r.left < 0 || r.top < 0 ||
	    r.width < 64 || r.height < 64 || r.width > c->t.src.width ||
	    r.height > c->t.src.height || r.left > c->t.src.width - r.width ||
	    r.top > c->t.src.height - r.height || ((r.left | r.width) & 15) ||
	    ((r.top | r.height) & 1))
		return -EINVAL;
	c->t.crop = r;
	return 0;
}
static const struct v4l2_ioctl_ops io = {
	.vidioc_querycap = query,
	.vidioc_enum_framesizes = image_sizes,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
	.vidioc_enum_fmt_vid_cap = enum_fmt,
	.vidioc_enum_fmt_vid_out = enum_fmt,
	.vidioc_try_fmt_vid_cap = try_fmt,
	.vidioc_try_fmt_vid_out = try_fmt,
	.vidioc_s_fmt_vid_cap = set_fmt,
	.vidioc_s_fmt_vid_out = set_fmt,
	.vidioc_g_fmt_vid_cap = get_fmt,
	.vidioc_g_fmt_vid_out = get_fmt,
	.vidioc_g_selection = get_selection,
	.vidioc_s_selection = set_selection,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
};
static int setup(struct vb2_queue *q, unsigned *count, unsigned *planes,
		 unsigned sizes[], struct device *devs[])
{
	struct image_ctx *c = vb2_get_drv_priv(q);
	u32 bytes = pix(c, q->type)->sizeimage;
	if (*planes && (*planes != 1 || sizes[0] < bytes))
		return -EINVAL;
	*count = min(*count, min(8U, (unsigned)(SZ_64M / bytes)));
	*planes = 1;
	sizes[0] = bytes + (V4L2_TYPE_IS_OUTPUT(q->type) ? 0 : SZ_64K);
	return 0;
}
static int prepare(struct vb2_buffer *b)
{
	struct image_ctx *c = vb2_get_drv_priv(b->vb2_queue);
	u32 bytes = pix(c, b->type)->sizeimage;
	if (vb2_plane_size(b, 0) < bytes ||
	    (V4L2_TYPE_IS_OUTPUT(b->type) &&
	     vb2_get_plane_payload(b, 0) < bytes))
		return -EINVAL;
	to_vb2_v4l2_buffer(b)->field = V4L2_FIELD_NONE;
	return 0;
}
static void enqueue(struct vb2_buffer *b)
{
	struct image_ctx *c = vb2_get_drv_priv(b->vb2_queue);
	v4l2_m2m_buf_queue(c->fh.m2m_ctx, to_vb2_v4l2_buffer(b));
}
static void stop(struct vb2_queue *q)
{
	struct image_ctx *c = vb2_get_drv_priv(q);
	struct vb2_v4l2_buffer *b;
	while ((b = V4L2_TYPE_IS_OUTPUT(q->type) ?
			    v4l2_m2m_src_buf_remove(c->fh.m2m_ctx) :
			    v4l2_m2m_dst_buf_remove(c->fh.m2m_ctx)))
		v4l2_m2m_buf_done(b, VB2_BUF_STATE_ERROR);
}
static const struct vb2_ops qops = { .queue_setup = setup,
				     .buf_prepare = prepare,
				     .buf_queue = enqueue,
				     .stop_streaming = stop };
static int queues(void *priv, struct vb2_queue *src, struct vb2_queue *dst)
{
	struct image_ctx *c = priv;
	for (int i = 0; i < 2; i++) {
		struct vb2_queue *q = i ? dst : src;
		int ret;
		q->type = i ? V4L2_BUF_TYPE_VIDEO_CAPTURE :
			      V4L2_BUF_TYPE_VIDEO_OUTPUT;
		q->io_modes = VB2_MMAP | (i ? 0 : VB2_DMABUF);
		q->drv_priv = c;
		q->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
		q->ops = &qops;
		q->mem_ops = &vb2_vmalloc_memops;
		q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
		q->lock = &c->node->lock;
		ret = vb2_queue_init(q);
		if (ret)
			return ret;
	}
	return 0;
}
static void worker(struct work_struct *work)
{
	struct image_ctx *c = container_of(work, struct image_ctx, work);
	struct v4l2_m2m_ctx *m = c->fh.m2m_ctx;
	struct vb2_v4l2_buffer *src = v4l2_m2m_next_src_buf(m),
			       *dst = v4l2_m2m_next_dst_buf(m);
	struct transform t = c->t;
	int ret = -EINVAL;
	if (c->node->jpeg)
		t.quality = v4l2_ctrl_g_ctrl(c->ctrl);
	else
		t.rotate = v4l2_ctrl_g_ctrl(c->ctrl);

	ret = cannon_image_run(&t, &src->vb2_buf, &dst->vb2_buf);
	if (ret < 0)
		pr_warn_ratelimited("%s: job error %d\n", c->node->video.name,
				    ret);
	vb2_set_plane_payload(&dst->vb2_buf, 0, ret > 0 ? ret : 0);
	src->sequence = dst->sequence = c->seq++;
	v4l2_m2m_buf_copy_metadata(src, dst);
	v4l2_m2m_buf_done_and_job_finish(c->node->m2m, m,
					 ret > 0 ? VB2_BUF_STATE_DONE :
						   VB2_BUF_STATE_ERROR);
}
static void run(void *p)
{
	struct image_ctx *c = p;
	schedule_work(&c->work);
}
static const struct v4l2_m2m_ops ops = { .device_run = run };
static int image_open(struct file *f)
{
	struct image_node *n = video_drvdata(f);
	struct image_ctx *c;
	struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT,
				   .fmt.pix = { .width = 640, .height = 480 } };
	int ret;
	if (!cannon_image_allowed())
		return -EPERM;
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->node = n;
	INIT_WORK(&c->work, worker);
	v4l2_fh_init(&c->fh, &n->video);
	v4l2_ctrl_handler_init(&c->hdl, 1);
	c->ctrl = n->jpeg ? v4l2_ctrl_new_std(&c->hdl, NULL,
					      V4L2_CID_JPEG_COMPRESSION_QUALITY,
					      1, 100, 1, 90) :
			    v4l2_ctrl_new_std(&c->hdl, NULL, V4L2_CID_ROTATE, 0,
					      270, 90, 0);
	c->fh.ctrl_handler = &c->hdl;
	ret = c->hdl.error;
	if (ret)
		goto err;
	c->fh.m2m_ctx = v4l2_m2m_ctx_init(n->m2m, c, queues);
	if (IS_ERR(c->fh.m2m_ctx)) {
		ret = PTR_ERR(c->fh.m2m_ctx);
		goto err;
	}
	v4l2_fh_add(&c->fh, f);
	set_fmt(f, NULL, &fmt);
	return 0;
err:
	v4l2_ctrl_handler_free(&c->hdl);
	v4l2_fh_exit(&c->fh);
	kfree(c);
	return ret;
}
static int image_close(struct file *f)
{
	struct image_ctx *c = ctx(f->private_data);
	v4l2_m2m_ctx_release(c->fh.m2m_ctx);
	flush_work(&c->work);
	v4l2_fh_del(&c->fh, f);
	v4l2_fh_exit(&c->fh);
	v4l2_ctrl_handler_free(&c->hdl);
	kfree(c);
	return 0;
}
static const struct v4l2_file_operations fops = { .owner = THIS_MODULE,
						  .open = image_open,
						  .release = image_close,
						  .unlocked_ioctl =
							  video_ioctl2,
						  .poll = v4l2_m2m_fop_poll,
						  .mmap = v4l2_m2m_fop_mmap };
static struct platform_device *pdev;
void cannon_image_unregister(void)
{
	for (int i = 1; i >= 0; i--) {
		struct image_node *n = &nodes[i];
		if (video_is_registered(&n->video))
			video_unregister_device(&n->video);
		if (!IS_ERR_OR_NULL(n->m2m))
			v4l2_m2m_release(n->m2m);
		if (n->v4l2.dev)
			v4l2_device_unregister(&n->v4l2);
	}
	platform_device_unregister(pdev);
}
int cannon_image_register(void)
{
	int ret;
	pdev = platform_device_register_simple("cannon-image", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	for (int i = 0; i < 2; i++) {
		struct image_node *n = &nodes[i];
		struct video_device *v = &n->video;
		n->jpeg = i;
		mutex_init(&n->lock);
		strscpy(n->v4l2.name, i ? "cannon-jpeg" : "cannon-mdp");
		ret = v4l2_device_register(&pdev->dev, &n->v4l2);
		if (ret)
			goto fail;
		n->m2m = v4l2_m2m_init(&ops);
		if (IS_ERR(n->m2m)) {
			ret = PTR_ERR(n->m2m);
			goto fail;
		}
		strscpy(v->name, i ? "Cannon JPEG Encoder" : "Cannon MDP");
		v->v4l2_dev = &n->v4l2;
		v->fops = &fops;
		v->ioctl_ops = &io;
		v->release = video_device_release_empty;
		v->lock = &n->lock;
		v->vfl_dir = VFL_DIR_M2M;
		v->device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
		video_set_drvdata(v, n);
		ret = video_register_device(v, VFL_TYPE_VIDEO, -1);
		if (ret)
			goto fail;
	}
	return 0;
fail:
	cannon_image_unregister();
	return ret;
}
