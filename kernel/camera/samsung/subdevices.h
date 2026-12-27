/* SPDX-License-Identifier: GPL-2.0-only */
/* The video queue owns format negotiation. Report its current pipeline
 * and share the original controls without a second register writer.
 */
static bool sensor_control(const struct v4l2_ctrl *c)
{
	switch (c->id) {
	case V4L2_CID_CAMERA_ORIENTATION:
	case V4L2_CID_EXPOSURE:
	case V4L2_CID_EXPOSURE_AUTO:
	case V4L2_CID_ANALOGUE_GAIN:
		return true;
	default:
		return false;
	}
}

static bool isp_control(const struct v4l2_ctrl *c)
{
	return c->id == V4L2_CID_AUTO_WHITE_BALANCE ||
	       c->id == V4L2_CID_RED_BALANCE || c->id == V4L2_CID_BLUE_BALANCE;
}

static struct v4l2_rect sensor_area(struct cannon_node *n)
{
	struct v4l2_rect r = { .width = n->pix.width, .height = n->pix.height };

	if (n->wide) {
		r.width = n->macro ? 1600 : 1632;
		r.height = n->macro ? 1200 : 1224;
	} else if (r.width == 3840) {
		r.width = 4000;
		r.height = 3000;
	}
	return r;
}

static int pipeline_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			   struct v4l2_subdev_format *fmt)
{
	struct cannon_node *n = v4l2_get_subdevdata(sd);
	struct v4l2_mbus_framefmt *f = &fmt->format;
	struct v4l2_rect r;

	if (fmt->pad >= sd->entity.num_pads || fmt->stream)
		return -EINVAL;
	guard(mutex)(&n->queue_lock);
	r = sensor_area(n);
	*f = (struct v4l2_mbus_framefmt) {
		.width = r.width, .height = r.height,
		.code = n->wide ? MEDIA_BUS_FMT_SBGGR10_1X10 :
			n->rear ? MEDIA_BUS_FMT_SGRBG10_1X10 : MEDIA_BUS_FMT_SGBRG10_1X10,
		.field = V4L2_FIELD_NONE, .colorspace = V4L2_COLORSPACE_RAW,
	};
	if (sd == &n->isp && fmt->pad == 1) {
		f->width = n->pix.width;
		f->height = n->pix.height;
		f->code = n->pix.pixelformat == V4L2_PIX_FMT_NV12 ?
			  MEDIA_BUS_FMT_UYYVYY8_0_5X24 : MEDIA_BUS_FMT_YUYV8_1X16;
		f->colorspace = n->pix.colorspace;
		f->ycbcr_enc = n->pix.ycbcr_enc;
		f->quantization = n->pix.quantization;
		f->xfer_func = n->pix.xfer_func;
	}
	return 0;
}

static int pipeline_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			 struct v4l2_subdev_mbus_code_enum *code)
{
	struct v4l2_subdev_format f = { .pad = code->pad, .stream = code->stream };
	int ret;

	if (code->index)
		return -EINVAL;
	ret = pipeline_format(sd, state, &f);
	if (!ret)
		code->code = f.format.code;
	return ret;
}

static int pipeline_selection(struct v4l2_subdev *sd,
			      const struct v4l2_subdev_client_info *client,
			      struct v4l2_subdev_state *state,
			      struct v4l2_subdev_selection *sel)
{
	struct cannon_node *n = v4l2_get_subdevdata(sd);

	if (sel->pad || sel->stream)
		return -EINVAL;
	guard(mutex)(&n->queue_lock);
	sel->r = sensor_area(n);
	switch (sel->target) {
	case V4L2_SEL_TGT_CROP_BOUNDS:
		return 0;
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_CROP_DEFAULT:
		if (sd == &n->sensor)
			return 0;
		if (n->wide) {
			sel->r.top = n->macro ? 151 : 153;
			sel->r.height = n->macro ? 900 : 918;
		} else if (standard) {
			sel->r = n->crop;
			if (sel->target == V4L2_SEL_TGT_CROP_DEFAULT && sel->r.width == 3840) {
				sel->r.left = 80;
				sel->r.top = 420;
			}
		}
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct v4l2_subdev_core_ops pipeline_core = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};
static const struct v4l2_subdev_pad_ops pipeline_pads = {
	.get_fmt = pipeline_format,
	.enum_mbus_code = pipeline_code,
	.get_selection = pipeline_selection,
};
static const struct v4l2_subdev_ops pipeline_ops = {
	.core = &pipeline_core, .pad = &pipeline_pads,
};

static int pipeline_register(struct cannon_node *n, struct v4l2_subdev *sd,
			     const char *name, struct media_pad *pads, bool isp)
{
	struct v4l2_ctrl_handler *h = isp ? &n->isp_ctrls : &n->sensor_ctrls;
	int ret;

	v4l2_subdev_init(sd, &pipeline_ops);
	sd->flags = V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	strscpy(sd->name, name, sizeof(sd->name));
	v4l2_set_subdevdata(sd, n);
	sd->entity.function = isp ? MEDIA_ENT_F_PROC_VIDEO_ISP : MEDIA_ENT_F_CAM_SENSOR;
	ret = v4l2_ctrl_handler_init(h, 4);
	if (ret)
		return ret;
	ret = v4l2_ctrl_add_handler(h, &n->ctrls, isp ? isp_control : sensor_control, false);
	if (ret)
		return ret;
	sd->ctrl_handler = h;
	ret = media_entity_pads_init(&sd->entity, isp ? 2 : 1, pads);
	if (ret)
		return ret;
	return v4l2_device_register_subdev(&n->v4l, sd);
}
