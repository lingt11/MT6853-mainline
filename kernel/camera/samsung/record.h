/* SPDX-License-Identifier: GPL-2.0-only */
#define HD_BYTES (source->pix.width * source->pix.height * 5U / 4)
struct hd_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head link;
};

#include "yuyv.h"
#include "cam2-raw.h"
#include "../isp/dip-camera.h"
static const struct cannon_dip_ops *isp_ops;
static DEFINE_MUTEX(stream_lock);
static struct cannon_node *source;
static struct hd_buffer *pending;
static u8 *scratch, *incoming;
static const u8 *meter_base;
static typeof(&cannon_camera_window) process_slot;
static unsigned long camsv_staged_frames;
module_param(camsv_staged_frames, ulong, 0444);
static u32 publish_seq;
static u64 publish_stamp;
static int publish_status;
static bool cancelled;
#include "autofocus.h"
#include "meter.h"

static struct hd_buffer *next_buffer(struct cannon_node *n)
{
	struct hd_buffer *b;

	spin_lock(&n->qlock);
	b = list_first_entry_or_null(&n->queued, struct hd_buffer, link);
	if (b)
		list_del(&b->link);
	spin_unlock(&n->qlock);
	return b;
}

static int queue_hd(const u8 *src, u32 pitch, u32 bytes, u32 rows)
{
	if (READ_ONCE(cancelled))
		return -ECANCELED;
	if (source->wide) {
		if (pitch != 2048 || bytes != (source->macro ? 2000 : 2040) ||
		    rows != (source->macro ? 1200 : 1224))
			return -EINVAL;
		for (unsigned int y = 0; y < 360; y++) {
			unsigned int sy = source->macro ? 151 + 2 * ((y * 5 + 2) / 4) :
				153 + 2 * ((y * 51 + 25) / 40);

			memcpy(scratch + y * 4096, src + sy * 2048, 4096);
		}
		return 0;
	}
	if (ultra_hd) {
		/* Center the UHD crop on an even Bayer row and RAW10 group. */
		if (pitch != 5056 || bytes != 5000 || rows != 3000)
			return -EINVAL;
		for (u32 y = 0; y < 2160; y++)
			memcpy(incoming + y * 4800, src + (source->crop.top + y) * pitch + source->crop.left * 5 / 4, 4800);
		return 0;
	}
	if (pitch != (full_hd ? 2400 : 1600) || bytes != pitch || rows != source->pix.height)
		return -EINVAL;
	/* No user-visible data until the capture path checks the next SOF. */
	memcpy(scratch, src, HD_BYTES);
	return 0;
}

static int convert_hd(u32 frame, u64 stamp, struct device *owner, struct cam_shot *slot)
{
	struct hd_buffer *b = next_buffer(source);
	struct vb2_buffer *vb;
	u8 *dst;

	if (!b)
		return standard ? 0 : -ENOBUFS;
	pending = b;
	vb = &b->vb.vb2_buf;
	dst = vb2_plane_vaddr(vb, 0);
	if (!dst)
		return -EFAULT;
	if (slot) {
		int ret = process_slot(owner, slot->dma + SHOT_PAD, slot->capacity, vb,
				       source->wide ? (source->macro ? 1600 : 1632) : source->pix.width,
				       (frame - 1) % 6 ? NULL : bins, source->crop.left, source->crop.top);

		if (!ret)
			goto ready;
		if (ret == -EHWPOISON || ret == -EOVERFLOW)
			return ret;
		/* The lease remains valid for the entire fallback conversion. */
		if (!scratch)
			scratch = vzalloc(source->wide ? 720U * 2048 : HD_BYTES);
		if (!scratch)
			return -ENOMEM;
		if (source->wide) {
			ret = queue_hd(meter_base, 2048, source->macro ? 2000 : 2040,
				       source->macro ? 1200 : 1224);
			if (ret)
				return ret;
		} else if (!ultra_hd)
			memcpy(scratch, meter_base, HD_BYTES);
		else
			for (u32 y = 0; y < 2160; y++)
				memcpy(scratch + y * 4800, meter_base + y * 5056, 4800);
		camsv_staged_frames++;
	}
	if (standard) {
		/* Wait for the SOF check before doing any resampling. */
		if (source->wide)
			cam2_compact(scratch, source->macro);
		if (ultra_hd && isp_ops && source->pix.pixelformat == V4L2_PIX_FMT_NV12) {
			int ret = isp_ops->nv12(scratch, HD_BYTES, vb);

			if (ret == -EHWPOISON || ret == -EOVERFLOW)
				return ret;
			if (!ret)
				goto ready;
		}
		if (!isp_ops || isp_ops->convert(scratch, HD_BYTES, dst,
						 vb2_plane_size(vb, 0)))
			make_yuv(dst, scratch, source->wide || source->rear,
				 source->pix.pixelformat == V4L2_PIX_FMT_NV12);
	} else
		cannon_pack10(dst, scratch, HD_BYTES / 5);
ready:
	if (source->pix.pixelformat == V4L2_PIX_FMT_NV12)
		shade_luma(dst, source->pix.width, source->pix.height,
			   slot && READ_ONCE(auto_gamma) ? tone_strength : 0,
			   source->crop.left, source->crop.top);
	vb2_set_plane_payload(vb, 0, source->pix.sizeimage);
	vb->timestamp = stamp;
	b->vb.sequence = frame - 1;
	b->vb.field = V4L2_FIELD_NONE;
	if (frame == hd_frames) {
		b->vb.flags |= V4L2_BUF_FLAG_LAST;
	} else {
		pending = NULL;
		vb2_buffer_done(vb, VB2_BUF_STATE_DONE);
	}
	return 0;
}

/* One private RAW10 frame can be processed while the capture worker
 * copies the next completed CAMSV slot. Metering only reads scratch.
 * Never swap the two copies while DIP or the software path owns one.
 */
static void convert_uhd(struct work_struct *work)
{
	publish_status = convert_hd(publish_seq, publish_stamp, NULL, NULL);
}
static DECLARE_WORK(convert_work, convert_uhd);

static int publish_hd(u32 frame, u64 stamp)
{
	if (!ultra_hd)
		return convert_hd(frame, stamp, NULL, NULL);
	flush_work(&convert_work);
	if (publish_status)
		return publish_status;
	swap(scratch, incoming);
	publish_seq = frame;
	publish_stamp = stamp;
	if (cpu_online(6))
		queue_work_on(6, system_highpri_wq, &convert_work);
	else
		queue_work(system_highpri_wq, &convert_work);
	return 0;
}

/* IRQ rotation excludes this slot until both DIP and metering return. */
static int consume_camsv(struct device *owner, struct cam_shot *slot,
		       struct i2c_adapter *ad, u16 addr, u32 frame, u64 stamp)
{
	int ret;

	if (READ_ONCE(cancelled))
		return -ECANCELED;
	memset(bins, 0, sizeof(bins));
	meter_base = slot->buf + SHOT_PAD + (ultra_hd ? source->crop.top * 5056 + source->crop.left * 5 / 4 : 0);
	ret = convert_hd(frame, stamp, owner, slot);
	if (!ret && scene)
		ret = meter_hd(ad, addr, frame);
	meter_base = NULL;
	return ret;
}

/* Sample green sites from the leased crop or packed staging buffer. For both line times,
 * prefer multiples of 10 ms under 50 Hz lighting, up to 30 ms.
 */
static int meter_hd(struct i2c_adapter *ad, u16 addr, u32 frame)
{
	const u8 *p = meter_base ?: scratch;
	const bool aux = source->wide && meter_base;
	const bool rear = source->rear || source->wide;
	const u32 pitch = aux ? 2048 : meter_base && ultra_hd ? 5056 : source->pix.width * 5 / 4;
	const u32 width = aux ? (source->macro ? 1600 : 1632) : source->pix.width;
	u32 r = 0, g = 0, b = 0, valid = 0, luma, highlights;
	const u32 step = ultra_hd ? 959 : source->rear ? (full_hd ? 1919 : 1959) : 980;
	u32 sum = 0, clipped = 0, mean, goal, lines, gain;
	u16 histogram[64] = {};
	int ret = 0;

	if (!scene || !source->ae)
		return 0;
	if (source->rear && !source->wide) {
		ret = lens_meter(ad, frame);
		if (ret)
			return ret;
	}
	if ((frame - 1) % 6 && v4l2_ctrl_g_ctrl(source->ae) != V4L2_EXPOSURE_MANUAL)
		return 0;
	if ((frame - 1) % 6)
		goto manual;
	if (!p)
		return 0;
	if (aux)
		p += (source->macro ? 151 : 153) * pitch;
	/* Centre 80x60 samples on complete Bayer cells, including 918-line crops. */
	for (u32 y = 0; y < 60; y++) {
		const u8 *row = p + ((2 * y + 1) * (width * 9 / 16) / 240) * 2 * pitch;

		for (u32 x = 0; x < 80; x++) {
			u32 cell = (2 * x + 1) * width / 320;
			u32 a = cam2_pair(row, cell), d = cam2_pair(row + pitch, cell);
			u32 v = ((a & 1023) + (d >> 10)) / 2;
			u32 rv = rear ? a >> 10 : d & 1023;
			u32 bv = rear ? d & 1023 : a >> 10;

			histogram[v >> 4]++;
			sum += v;
			clipped += v > 985;
			if (min3(rv, bv, v) > 80 && max3(rv, bv, v) < 960 &&
			    max3(rv, bv, v) - 64 < 3 * (min3(rv, bv, v) - 64)) {
				r += rv - 64;
				g += v - 64;
				b += bv - 64;
				valid++;
			}
		}
	}
	balance(r, g, b, valid);
manual:
	if (v4l2_ctrl_g_ctrl(source->ae) == V4L2_EXPOSURE_MANUAL) {
		update_tone(false, 0, 0);
		lines = v4l2_ctrl_g_ctrl(source->exposure);
		gain = v4l2_ctrl_g_ctrl(source->gain);
		goto apply;
	}
	mean = sum / 4800;
	if (hw_meter(&luma, &highlights)) {
		update_tone(true, luma, highlights);
		if (luma > 210 || highlights >= 96)
			clipped = max(clipped, 96U);
	} else {
		update_tone(false, 0, 0);
	}
	if (source->wide) {
		u32 base = source->macro ? 64 : 128;
		u32 max_lines = source->macro ? 1446 : OFILM_EXP_MAX;
		u32 max_gain = source->macro ? 512 : 1920;
		u32 old = line_count * gain_code;

		if (mean >= 240 && mean <= 310 && clipped < 96)
			return 0;
		goal = clamp(old * 210 / max(8, (int)mean - 64), old / 2, old * 2);
		if (clipped >= 96)
			goal = min(goal, old * 3 / 4);
		lines = clamp(goal / base, source->macro ? 4U : 6U, max_lines);
		gain = clamp(DIV_ROUND_CLOSEST(goal, lines), base, max_gain);
		if (!source->macro)
			gain &= ~1U;
		goto apply;
	}
	if (source->rear) {
		/* Protect the brightest 2% without chasing isolated hot pixels. */
		u32 total = 0, old = line_count * gain_code;
		int bin = 63;

		while (bin && (total += histogram[bin]) < 96)
			bin--;
		goal = min(old * 210 / max(8, (int)mean - 64),
			   old * 700 / max(8, bin * 16 + 8 - 64));
		if (clipped >= 96)
			goal = min(goal, old * 2 / 3);
		if (abs((int)goal - (int)old) < old / 10)
			return 0;
		goal = min(goal, old * 2);
	} else {
		if (mean >= 235 && mean <= 330 && clipped < 96)
			return 0;
		goal = line_count * gain_code * 210 / max(8, (int)mean - 64);
		if (clipped >= 96)
			goal = min(goal, line_count * gain_code * 3 / 4);
	}
	goal = clamp(goal, 4U * 32, (3U * step) * 512);
	lines = min(goal / 32, (3U * step));
	if (lines >= step)
		lines = lines / step * step;
	gain = clamp(DIV_ROUND_CLOSEST(goal, lines), 32U, 512U);
apply:
	if (ultra_hd)
		lines = min(lines, 3182U);
	else if (full_hd && source->rear)
		lines = min(lines, 6380U);
	if (lines == line_count && gain == gain_code)
		return 0;
	if (source->wide) {
		ret = cam2_exposure(ad, lines, gain);
		if (ret)
			return ret;
		goto applied;
	}
	if (lines != line_count)
		ret = send_reg(ad, addr, 0x0202, lines, false);
	if (!ret && gain != gain_code)
		ret = send_reg(ad, addr, 0x0204, gain, false);
	if (ret || get_id(ad, addr, 0x0202) != lines || get_id(ad, addr, 0x0204) != gain)
		return -EIO;
applied:
	exposure_updates++;
	line_count = lines;
	gain_code = gain;
	return 0;
}

static void release_isp(void)
{
	if (ultra_hd)
		symbol_put(cannon_dip_uhd);
	else
		symbol_put(cannon_dip_hd);
	isp_ops = NULL;
}

static void hd_worker(struct work_struct *work)
{
	struct cannon_node *n = source;
	int ret;

	mutex_lock(&camera_lock);
	active_mesh = NULL;
	tone_strength = 0;
	red_q8 = blue_q8 = 256;
	memset(bins, 0, sizeof(bins));
	ultra_hd = standard && n->rear && !n->wide && n->pix.width == 3840;
	full_hd = standard && !n->wide && n->pix.width == 1920;
	if (scene) {
		line_count = v4l2_ctrl_g_ctrl(n->exposure);
		if (ultra_hd)
			line_count = min_t(u32, line_count, 3182);
		else if (full_hd && n->rear)
			line_count = min_t(u32, line_count, 6380);
		gain_code = v4l2_ctrl_g_ctrl(n->gain);
	}
	if (n->pdev && !quarantined && standard &&
	    (n->pix.pixelformat == V4L2_PIX_FMT_NV12 ||
	     n->pix.pixelformat == V4L2_PIX_FMT_YUYV)) {
		isp_ops = ultra_hd ? symbol_get(cannon_dip_uhd) : symbol_get(cannon_dip_hd);
		if (isp_ops && isp_ops->begin(n->wide || n->rear,
					      n->pix.pixelformat == V4L2_PIX_FMT_NV12)) {
			release_isp();
		}
	}
	if (isp_ops && n->pix.pixelformat == V4L2_PIX_FMT_NV12)
		process_slot = symbol_get(cannon_camera_window);
	direct_camsv = !!process_slot;
	if (!direct_camsv && !scratch) {
		scratch = vzalloc(source->wide ? 720U * 2048 : HD_BYTES);
		if (ultra_hd)
			incoming = vzalloc(HD_BYTES);
	}
	if (!direct_camsv && (!scratch || (ultra_hd && !incoming)))
		ret = -ENOMEM;
	else
		ret = n->pdev && !quarantined ? take_frame(&n->pdev->dev) : -ENODEV;
	if (direct_camsv) {
		symbol_put(cannon_camera_window);
		process_slot = NULL;
		direct_camsv = false;
	} else if (ultra_hd) {
		flush_work(&convert_work);
		ret = ret ?: publish_status;
	}
	if (isp_ops) {
		isp_ops->end();
		release_isp();
	}
	if (n->pdev)
		dev_info(&n->pdev->dev, "HD end exposure=%u gain=%u\n", line_count, gain_code);
	ultra_hd = full_hd = false;
	mutex_unlock(&camera_lock);
	if (pending) {
		vb2_buffer_done(&pending->vb.vb2_buf,
				ret ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
		pending = NULL;
	}
	if (ret && !READ_ONCE(cancelled))
		vb2_queue_error(&n->queue);
}
static DECLARE_WORK(record_work, hd_worker);

static int hd_setup(struct vb2_queue *q, unsigned int *nb, unsigned int *np,
		    unsigned int sizes[], struct device *alloc_devs[])
{
	struct cannon_node *n = vb2_get_drv_priv(q);

	if (*np && (*np != 1 || sizes[0] < n->pix.sizeimage))
		return -EINVAL;
	sizes[0] = *np ? sizes[0] : n->pix.sizeimage;
	*np = 1;
	/* Keep visible NV12 layout and bytesused. Export enough backing
	 * storage for VENC to fetch the last chroma CTU safely. */
	if (n->pix.pixelformat == V4L2_PIX_FMT_NV12)
		sizes[0] = max(sizes[0], n->pix.sizeimage + n->pix.width *
			       (ALIGN(n->pix.height, 32) - n->pix.height) / 2);
	if (n->pix.pixelformat == V4L2_PIX_FMT_NV12)
		sizes[0] = max_t(u32, sizes[0], n->pix.sizeimage + SZ_64K);
	return 0;
}

static void hd_enqueue(struct vb2_buffer *vb)
{
	struct cannon_node *n = vb2_get_drv_priv(vb->vb2_queue);
	struct hd_buffer *b = container_of(to_vb2_v4l2_buffer(vb), struct hd_buffer, vb);

	b->vb.flags &= ~V4L2_BUF_FLAG_LAST;
	spin_lock(&n->qlock);
	list_add_tail(&b->link, &n->queued);
	spin_unlock(&n->qlock);
}

static void hd_return(struct cannon_node *n, enum vb2_buffer_state state)
{
	struct hd_buffer *b;

	while ((b = next_buffer(n)))
		vb2_buffer_done(&b->vb.vb2_buf, state);
}

static int hd_start(struct vb2_queue *q, unsigned int count)
{
	struct cannon_node *n = vb2_get_drv_priv(q);

	mutex_lock(&stream_lock);
	if (source) {
		mutex_unlock(&stream_lock);
		hd_return(n, VB2_BUF_STATE_QUEUED);
		return -EBUSY;
	}
	publish_status = 0;
	source = n;
	if (standard)
		init_curve();
	mutex_unlock(&stream_lock);
	n->reads = 0;
	cancelled = false;
	if (n->pix.width == 3840 && cpu_online(7))
		queue_work_on(7, system_highpri_wq, &record_work);
	else if ((n->wide || n->pix.width >= 1920) && cpu_online(6))
		queue_work_on(6, system_highpri_wq, &record_work);
	else
		queue_work(system_highpri_wq, &record_work);
	return 0;
}

static void hd_stop(struct vb2_queue *q)
{
	struct cannon_node *n = vb2_get_drv_priv(q);

	mutex_lock(&stream_lock);
	if (source != n) {
		mutex_unlock(&stream_lock);
		hd_return(n, VB2_BUF_STATE_ERROR);
		return;
	}
	WRITE_ONCE(cancelled, true);
	flush_work(&record_work);
	hd_return(n, VB2_BUF_STATE_ERROR);
	vfree(scratch);
	vfree(incoming);
	scratch = incoming = NULL;
	source = NULL;
	mutex_unlock(&stream_lock);
}

static const struct vb2_ops hd_ops = {
	.queue_setup = hd_setup,
	.buf_queue = hd_enqueue,
	.start_streaming = hd_start,
	.stop_streaming = hd_stop,
};

static ssize_t read_hd(struct file *file, char __user *data, size_t len, loff_t *pos)
{
	struct cannon_node *n = video_drvdata(file);
	ssize_t ret;

	if (!len)
		return 0;
	if (mutex_lock_interruptible(&n->read_lock))
		return -ERESTARTSYS;
	if (len < n->pix.sizeimage)
		ret = -EMSGSIZE;
	else if (n->queue.owner == file->private_data && n->reads == hd_frames)
		ret = 0;
	else
		ret = vb2_fop_read(file, data, n->pix.sizeimage, pos);
	if (ret == n->pix.sizeimage)
		n->reads++;
	mutex_unlock(&n->read_lock);
	return ret;
}

static const struct v4l2_file_operations hd_fops = {
	.owner = THIS_MODULE, .open = v4l2_fh_open, .release = vb2_fop_release,
	.read = read_hd, .mmap = vb2_fop_mmap, .poll = vb2_fop_poll,
	.unlocked_ioctl = video_ioctl2,
};

static int hd_interval(struct file *file, void *priv, struct v4l2_frmivalenum *v)
{
	struct cannon_node *n = video_drvdata(file);

	if (v->index || !((v->width == 1280 && v->height == 720) ||
			 (!n->wide && standard && v->width == 1920 && v->height == 1080) ||
			 (!n->wide && n->rear && standard && v->width == 3840 && v->height == 2160)) ||
	    !supported_pix(n, v->pixel_format))
		return -EINVAL;
	v->type = V4L2_FRMIVAL_TYPE_DISCRETE;
	v->discrete = (struct v4l2_fract){1, 30};
	return 0;
}

static int hd_parm(struct file *file, void *priv, struct v4l2_streamparm *p)
{
	p->parm.capture = (struct v4l2_captureparm) {
		.capability = V4L2_CAP_TIMEPERFRAME,
		.timeperframe = {1, 30},
	};
	return 0;
}

static int hd_init(struct cannon_node *n)
{
	mutex_init(&n->queue_lock);
	mutex_init(&n->read_lock);
	spin_lock_init(&n->qlock);
	INIT_LIST_HEAD(&n->queued);
	n->queue = (struct vb2_queue) {
		.type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
		.io_modes = VB2_MMAP | VB2_READ,
		.drv_priv = n, .buf_struct_size = sizeof(struct hd_buffer),
		.ops = &hd_ops, .mem_ops = &vb2_vmalloc_memops,
		.timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_SOE,
		.lock = &n->queue_lock, .dev = &n->pdev->dev,
		.max_num_buffers = 32, .min_queued_buffers = 1, .min_reqbufs_allocation = 8,
	};
	n->ioctl = cannon_ioctl;
	n->ioctl.vidioc_enum_frameintervals = hd_interval;
	n->ioctl.vidioc_g_parm = hd_parm;
	n->ioctl.vidioc_s_parm = hd_parm;
	n->ioctl.vidioc_reqbufs = vb2_ioctl_reqbufs;
	n->ioctl.vidioc_create_bufs = vb2_ioctl_create_bufs;
	n->ioctl.vidioc_prepare_buf = vb2_ioctl_prepare_buf;
	n->ioctl.vidioc_remove_bufs = vb2_ioctl_remove_bufs;
	n->ioctl.vidioc_querybuf = vb2_ioctl_querybuf;
	n->ioctl.vidioc_expbuf = vb2_ioctl_expbuf;
	n->ioctl.vidioc_qbuf = vb2_ioctl_qbuf;
	n->ioctl.vidioc_dqbuf = vb2_ioctl_dqbuf;
	n->ioctl.vidioc_streamon = vb2_ioctl_streamon;
	n->ioctl.vidioc_streamoff = vb2_ioctl_streamoff;
	n->vdev.ioctl_ops = &n->ioctl;
	n->vdev.device_caps |= V4L2_CAP_STREAMING;
	n->vdev.queue = &n->queue;
	n->vdev.fops = &hd_fops;
	n->vdev.lock = &n->queue_lock;
	return vb2_queue_init(&n->queue);
}
