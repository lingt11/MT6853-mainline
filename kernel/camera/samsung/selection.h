/* SPDX-License-Identifier: GPL-2.0-only */
extern int cannon_flash_once(void);

static int flash_control(struct v4l2_ctrl *ctrl)
{
	struct cannon_node *n = container_of(ctrl->handler, struct cannon_node, ctrls);
	typeof(&cannon_flash_once) pulse;
	int ret;

	if (ctrl->id != V4L2_CID_FLASH_STROBE)
		return -EINVAL;
	if (n->flash_mode->cur.val != V4L2_FLASH_LED_MODE_FLASH)
		return -EBUSY;
	pulse = symbol_get(cannon_flash_once);
	if (!pulse)
		return -ENODEV;
	ret = pulse();
	symbol_put(cannon_flash_once);
	return ret;
}

static const struct v4l2_ctrl_ops flash_ops = { .s_ctrl = flash_control };

static struct v4l2_rect crop_default(struct cannon_node *n)
{
	struct v4l2_rect r = { .width = n->pix.width, .height = n->pix.height };

	if (standard && n->rear && r.width == 3840) {
		r.left = 80;
		r.top = 420;
	}
	return r;
}

static int cannon_get_selection(struct file *file, void *priv, struct v4l2_selection *s)
{
	struct cannon_node *n = video_drvdata(file);

	if (s->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || !standard)
		return -EINVAL;
	switch (s->target) {
	case V4L2_SEL_TGT_CROP_BOUNDS:
		s->r = crop_default(n);
		if (s->r.width == 3840)
			s->r = (struct v4l2_rect){ .width = 4000, .height = 3000 };
		break;
	case V4L2_SEL_TGT_CROP_DEFAULT:
		s->r = crop_default(n);
		break;
	case V4L2_SEL_TGT_CROP:
		s->r = n->crop;
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static int cannon_set_selection(struct file *file, void *priv, struct v4l2_selection *s)
{
	struct cannon_node *n = video_drvdata(file);
	struct v4l2_rect r = crop_default(n);

	if (!standard || s->type != V4L2_BUF_TYPE_VIDEO_CAPTURE ||
	    s->target != V4L2_SEL_TGT_CROP ||
	    (s->flags & ~(V4L2_SEL_FLAG_GE | V4L2_SEL_FLAG_LE)))
		return -EINVAL;
	if (((s->flags & V4L2_SEL_FLAG_GE) &&
	     (r.width < s->r.width || r.height < s->r.height)) ||
	    ((s->flags & V4L2_SEL_FLAG_LE) &&
	     (r.width > s->r.width || r.height > s->r.height)))
		return -ERANGE;
	if (vb2_is_busy(&n->queue) || !mutex_trylock(&n->read_lock))
		return -EBUSY;
	if (r.width == 3840) {
		/* Complete RAW10 groups, even Bayer rows. */
		r.left = clamp(s->r.left, 0, 160) & ~15;
		r.top = clamp(s->r.top, 0, 840) & ~1;
	}
	s->r = n->crop = r;
	mutex_unlock(&n->read_lock);
	return 0;
}
