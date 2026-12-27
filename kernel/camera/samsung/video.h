/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/vmalloc.h>
#include <media/videobuf2-vmalloc.h>
#include <media/videobuf2-v4l2.h>
#include <media/media-device.h>
#include <media/v4l2-subdev.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-fh.h>
#include <media/v4l2-event.h>
#include "../rx/session.h"

struct cannon_node {
	struct v4l2_device v4l;
	struct media_device media;
	struct media_entity receiver;
	struct v4l2_subdev sensor, isp;
	struct v4l2_ctrl_handler sensor_ctrls, isp_ctrls;
	struct media_pad isp_pads[2];
	struct media_pad sensor_pad, rx_pads[2], capture_pad;
	struct video_device vdev;
	struct platform_device *pdev;
	struct v4l2_pix_format pix;
	struct v4l2_rect crop;
	struct v4l2_ctrl *flash_mode;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *exposure, *gain, *ae, *af, *focus, *awb, *red, *blue;
	struct vb2_queue queue;
	struct mutex queue_lock, read_lock;
	struct list_head queued;
	spinlock_t qlock;
	struct v4l2_ioctl_ops ioctl;
	bool rear, wide, macro;
	u32 reads;
};
#include "subdevices.h"
#include "topology.h"
#include "selection.h"
static DEFINE_MUTEX(camera_lock);

static int cannon_query(struct file *file, void *priv, struct v4l2_capability *cap)
{
	struct cannon_node *n = video_drvdata(file);

	strscpy(cap->driver, "cannon-samsung", sizeof(cap->driver));
	strscpy(cap->card, n->vdev.name, sizeof(cap->card));
	strscpy(cap->bus_info, n->media.bus_info, sizeof(cap->bus_info));
	return 0;
}

static bool supported_pix(struct cannon_node *n, u32 fmt)
{
	if (!standard)
		return fmt == n->pix.pixelformat;
	return fmt == V4L2_PIX_FMT_YUYV || fmt == V4L2_PIX_FMT_NV12;
}

static int cannon_enum(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	struct cannon_node *n = video_drvdata(file);

	if (f->index >= (standard ? 2 : 1))
		return -EINVAL;
	f->pixelformat = !standard ? n->pix.pixelformat :
			 f->index ? V4L2_PIX_FMT_NV12 : V4L2_PIX_FMT_YUYV;
	return 0;
}

static int cannon_try_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct cannon_node *n = video_drvdata(file);
	bool nv12 = f->fmt.pix.pixelformat == V4L2_PIX_FMT_NV12;
	bool uhd = n->rear && !n->wide && f->fmt.pix.width >= 3840 && f->fmt.pix.height >= 2160;
	bool fhd = !n->wide && f->fmt.pix.width >= 1920 && f->fmt.pix.height >= 1080;
	u32 w = uhd ? 3840 : fhd ? 1920 : 1280;
	u32 h = uhd ? 2160 : fhd ? 1080 : 720;

	f->fmt.pix = n->pix;
	if (standard) {
		f->fmt.pix.pixelformat = nv12 ? V4L2_PIX_FMT_NV12 : V4L2_PIX_FMT_YUYV;
		f->fmt.pix.width = w;
		f->fmt.pix.height = h;
		f->fmt.pix.bytesperline = nv12 ? w : 2 * w;
		f->fmt.pix.sizeimage = nv12 ? w * h * 3 / 2 : 2 * w * h;
	}
	return 0;
}

static int cannon_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct cannon_node *n = video_drvdata(file);

	f->fmt.pix = n->pix;
	return 0;
}

static int cannon_set_fmt(struct file *file, void *priv, struct v4l2_format *f)
{
	struct cannon_node *n = video_drvdata(file);

	if (n->vdev.queue && vb2_is_busy(n->vdev.queue))
		return -EBUSY;
	if (!standard)
		return cannon_fmt(file, priv, f);
	/* read_hd takes read_lock before vb2 takes queue_lock. Never wait
	 * in reverse order, including before the first read allocates buffers.
	 */
	if (!mutex_trylock(&n->read_lock))
		return -EBUSY;
	cannon_try_fmt(file, priv, f);
	if (n->rear && !n->wide)
		v4l2_ctrl_modify_range(n->exposure, 4,
				       f->fmt.pix.width == 3840 ? 3182 : f->fmt.pix.width == 1920 ? 6380 : 6513,
				       1, f->fmt.pix.width == 3840 ? 2877 : 5877);
	n->pix = f->fmt.pix;
	n->crop = crop_default(n);
	mutex_unlock(&n->read_lock);
	return 0;
}

static int cannon_size(struct file *file, void *priv, struct v4l2_frmsizeenum *s)
{
	struct cannon_node *n = video_drvdata(file);

	if (s->index > (standard && !n->wide ? (n->rear ? 2 : 1) : 0) || !supported_pix(n, s->pixel_format))
		return -EINVAL;
	s->type = V4L2_FRMSIZE_TYPE_DISCRETE;
	s->discrete.width = !standard ? n->pix.width : s->index == 2 ? 3840 : s->index ? 1920 : 1280;
	s->discrete.height = !standard ? n->pix.height : s->index == 2 ? 2160 : s->index ? 1080 : 720;
	return 0;
}

/* Each video node has one fixed sensor. Switching cameras means opening
 * another node, never changing the active CAMSV route while streaming.
 */
static int cannon_enum_input(struct file *file, void *priv, struct v4l2_input *in)
{
	struct cannon_node *n = video_drvdata(file);

	if (in->index)
		return -EINVAL;
	in->type = V4L2_INPUT_TYPE_CAMERA;
	strscpy(in->name, n->vdev.name, sizeof(in->name));
	return 0;
}

static int cannon_get_input(struct file *file, void *priv, unsigned int *index)
{
	*index = 0;
	return 0;
}

static int cannon_set_input(struct file *file, void *priv, unsigned int index)
{
	return index ? -EINVAL : 0;
}

static const struct v4l2_ioctl_ops cannon_ioctl = {
	.vidioc_g_selection = cannon_get_selection,
	.vidioc_s_selection = cannon_set_selection,
	.vidioc_enum_input = cannon_enum_input,
	.vidioc_g_input = cannon_get_input,
	.vidioc_s_input = cannon_set_input,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
	.vidioc_querycap = cannon_query,
	.vidioc_enum_fmt_vid_cap = cannon_enum,
	.vidioc_enum_framesizes = cannon_size,
	.vidioc_g_fmt_vid_cap = cannon_fmt,
	.vidioc_s_fmt_vid_cap = cannon_set_fmt,
	.vidioc_try_fmt_vid_cap = cannon_try_fmt,
};

/* Caller holds camera_lock. Keep the module pinned on unconfirmed DMA drain. */
static int take_frame(struct device *dev)
{
	void *group;
	int ret;

	ret = cannon_session_power(true);
	if (ret)
		return ret;
	ret = cannon_session_map(true);
	if (ret)
		goto off;
	group = devres_open_group(dev, NULL, GFP_KERNEL);
	if (group) {
		if (is_macro(dev)) {
			ret = acquire_macro(to_platform_device(dev));
		} else if (of_device_is_compatible(dev->of_node, "xiaomi,cannon-wide-id")) {
			exposure = line_count;
			gain = gain_code;
			ret = acquire_ov(to_platform_device(dev));
		} else {
			ret = acquire_cam(to_platform_device(dev));
		}
		devres_release_group(dev, group);
	} else {
		ret = -ENOMEM;
	}
	if (quarantined)
		return -EIO;
	cannon_session_map(false);
off:
	cannon_session_power(false);
	return ret;
}

#include "record.h"

static ssize_t cannon_read(struct file *file, char __user *data, size_t len, loff_t *pos)
{
	struct cannon_node *n = video_drvdata(file);
	size_t size = n->pix.sizeimage;
	u8 *buf;
	int ret;

	if (!len)
		return 0;
	if (len < size)
		return -EMSGSIZE;
	if (file->f_flags & O_NONBLOCK)
		return -EAGAIN;
	if (mutex_lock_interruptible(&camera_lock))
		return -ERESTARTSYS;
	if (!n->pdev || quarantined) {
		mutex_unlock(&camera_lock);
		return -ENODEV;
	}
	buf = vzalloc(size);
	if (!buf) {
		mutex_unlock(&camera_lock);
		return -ENOMEM;
	}
	if (scene) {
		line_count = v4l2_ctrl_g_ctrl(n->exposure);
		gain_code = v4l2_ctrl_g_ctrl(n->gain);
	}
	frame_out = buf;
	frame_len = size;
	ret = take_frame(&n->pdev->dev);
	frame_out = NULL;
	frame_len = 0;
	mutex_unlock(&camera_lock);
	if (!ret && copy_to_user(data, buf, size))
		ret = -EFAULT;
	vfree(buf);
	return ret ? ret : (ssize_t)size;
}

static const struct v4l2_file_operations cannon_fops = {
	.owner = THIS_MODULE,
	.open = v4l2_fh_open,
	.release = v4l2_fh_release,
	.read = cannon_read,
	.unlocked_ioctl = video_ioctl2,
};

static void release_node(struct v4l2_device *v)
{
	struct cannon_node *n = container_of(v, struct cannon_node, v4l);

	cannon_graph_cleanup(n);
	if (scene)
		v4l2_ctrl_handler_free(&n->ctrls);
	kfree(n);
}

static int probe_cam(struct platform_device *pdev)
{
	bool macro = is_macro(&pdev->dev);
	bool wide = macro || of_device_is_compatible(pdev->dev.of_node, "xiaomi,cannon-wide-id");
	bool main = of_device_is_compatible(pdev->dev.of_node, "xiaomi,cannon-main-id");
	struct cannon_node *n;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") || !scene || !video)
		return -EINVAL;
	if (wide && !standard)
		return -ENODEV;
	if (!standard && hd_frames && (!video || main != hd_main || hd_frames > 18000))
		return -ENODEV;
	n = kzalloc(sizeof(*n), GFP_KERNEL);
	if (!n)
		return -ENOMEM;
	n->pdev = pdev;
	n->rear = main;
	n->wide = wide;
	n->macro = macro;
	n->pix.width = hd_frames ? 1280 : main ? 4000 : 4208;
	n->pix.height = hd_frames ? 720 : main ? 3000 : 3120;
	n->pix.bytesperline = n->pix.width * 5 / 4;
	n->pix.sizeimage = n->pix.bytesperline * n->pix.height;
	n->pix.pixelformat = scene && !main ? V4L2_PIX_FMT_SGBRG10P : V4L2_PIX_FMT_SGRBG10P;
	n->pix.colorspace = V4L2_COLORSPACE_RAW;
	n->pix.field = V4L2_FIELD_NONE;
	if (standard) {
		n->pix.pixelformat = V4L2_PIX_FMT_YUYV;
		n->pix.bytesperline = 2560;
		n->pix.sizeimage = 2560 * 720;
		n->pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
		n->pix.ycbcr_enc = V4L2_YCBCR_ENC_601;
		n->pix.quantization = V4L2_QUANTIZATION_LIM_RANGE;
		n->pix.xfer_func = V4L2_XFER_FUNC_709;
	}
	n->crop = crop_default(n);
	n->v4l.release = release_node;
	ret = v4l2_device_register(&pdev->dev, &n->v4l);
	if (ret) {
		kfree(n);
		return ret;
	}
	n->media.dev = &pdev->dev;
	snprintf(n->media.bus_info, sizeof(n->media.bus_info), "platform:%s",
		 macro ? "cannon-macro" : wide ? "cannon-wide" : main ? "cannon-rear" : "cannon-front");
	media_device_init(&n->media);
	if (scene) {
		struct v4l2_ctrl *orientation;

		v4l2_ctrl_handler_init(&n->ctrls, 11);
		if (main && standard) {
			n->flash_mode = v4l2_ctrl_new_std_menu(&n->ctrls, NULL,
					V4L2_CID_FLASH_LED_MODE, V4L2_FLASH_LED_MODE_FLASH,
					0, V4L2_FLASH_LED_MODE_NONE);
			if (n->flash_mode)
				v4l2_ctrl_new_std(&n->ctrls, &flash_ops,
						  V4L2_CID_FLASH_STROBE, 0, 0, 0, 0);
		}
		orientation = v4l2_ctrl_new_std_menu(&n->ctrls, NULL,
				V4L2_CID_CAMERA_ORIENTATION,
				V4L2_CAMERA_ORIENTATION_EXTERNAL, 0,
				(main || wide) ? V4L2_CAMERA_ORIENTATION_BACK :
						 V4L2_CAMERA_ORIENTATION_FRONT);
		if (orientation)
			orientation->flags |= V4L2_CTRL_FLAG_READ_ONLY;
		if (standard && hd_frames) {
			n->awb = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_AUTO_WHITE_BALANCE, 0, 1, 1, 1);
			n->red = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_RED_BALANCE, 128, 512, 1, 256);
			n->blue = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_BLUE_BALANCE, 128, 512, 1, 256);
		}
		if (hd_frames && (!wide || standard))
			n->ae = v4l2_ctrl_new_std_menu(&n->ctrls, NULL, V4L2_CID_EXPOSURE_AUTO,
				V4L2_EXPOSURE_MANUAL, 0, auto_exposure ?
				V4L2_EXPOSURE_AUTO : V4L2_EXPOSURE_MANUAL);
		n->exposure = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_EXPOSURE,
					       macro ? 4 : wide ? 6 : 4, macro ? 1446 : wide ? OFILM_EXP_MAX : hd_frames ? (main ? 6513 : 3264) : main ? 3190 : 3256, 1, macro ? 1200 : wide ? OFILM_EXP_DEFAULT : hd_frames ? (main ? 5877 : 2940) : 1600);
		n->gain = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_ANALOGUE_GAIN,
					   macro ? 64 : wide ? 128 : 32, wide && !macro ? 1920 : 512, wide && !macro ? 2 : 1,
					   macro ? 192 : wide ? OFILM_GAIN_DEFAULT : hd_frames ? 256 : 96);
		if (main && hd_frames) {
			n->af = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_FOCUS_AUTO, 0, 1, 1, 1);
			n->focus = v4l2_ctrl_new_std(&n->ctrls, NULL, V4L2_CID_FOCUS_ABSOLUTE, 320, 800, 1, 448);
		}
		if (n->ctrls.error) {
			ret = n->ctrls.error;
			v4l2_device_unregister(&n->v4l);
			v4l2_device_put(&n->v4l);
			return ret;
		}
		n->vdev.ctrl_handler = &n->ctrls;
	}
	n->vdev.v4l2_dev = &n->v4l;
	n->vdev.fops = &cannon_fops;
	n->vdev.ioctl_ops = &cannon_ioctl;
	n->vdev.release = video_device_release_empty;
	n->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_READWRITE;
	n->vdev.vfl_dir = VFL_DIR_RX;
	snprintf(n->vdev.name, sizeof(n->vdev.name), "Cannon %s %s",
		 macro ? "HI259 Macro" : wide ? "OV8856 Wide" : main ? "GM1ST" : "3L6", "live");
	video_set_drvdata(&n->vdev, n);
	if (!hd_frames)
		mutex_init(&n->queue_lock);
	ret = cannon_graph_init(n);
	if (!ret && hd_frames)
		ret = hd_init(n);
	if (!ret) {
		ret = video_register_device(&n->vdev, VFL_TYPE_VIDEO, macro ? 5 : wide ? 4 : -1);
		if (ret && hd_frames)
			vb2_queue_release(&n->queue);
		if (!ret) {
			ret = cannon_graph_publish(n);
			if (ret) {
				if (hd_frames)
					vb2_video_unregister_device(&n->vdev);
				else
					video_unregister_device(&n->vdev);
			}
		}
	}
	if (ret) {
		v4l2_device_unregister(&n->v4l);
		v4l2_device_put(&n->v4l);
	}
	return ret;
}

static void remove_cam(struct platform_device *pdev)
{
	struct v4l2_device *v = platform_get_drvdata(pdev);
	struct cannon_node *n;

	if (!video || !v)
		return;
	n = container_of(v, struct cannon_node, v4l);
	if (hd_frames)
		vb2_video_unregister_device(&n->vdev);
	else
		video_unregister_device(&n->vdev);
	mutex_lock(&camera_lock);
	n->pdev = NULL;
	mutex_unlock(&camera_lock);
	media_device_unregister(&n->media);
	v4l2_device_unregister(v);
	v4l2_device_put(v);
}
