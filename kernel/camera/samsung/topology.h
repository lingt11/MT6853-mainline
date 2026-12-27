/* SPDX-License-Identifier: GPL-2.0-only */
/* Each endpoint is a fixed logical route. CAMSV hardware is shared and
 * selected at stream start. Keep pad links immutable.
 */
static int cannon_graph_init(struct cannon_node *n)
{
	struct media_device *m = &n->media;
	const char *name;
	int ret;

	strscpy(m->model, n->vdev.name, sizeof(m->model));
	n->v4l.mdev = m;

	name = n->macro ? "HI259" : n->wide ? "OV8856" :
			 n->rear ? "GM1ST" : "3L6";
	n->isp_pads[0].flags = MEDIA_PAD_FL_SINK;
	n->isp_pads[1].flags = MEDIA_PAD_FL_SOURCE;
	n->receiver.name = "Cannon SENINF / CAMSV";
	n->receiver.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	n->sensor_pad.flags = MEDIA_PAD_FL_SOURCE;
	n->rx_pads[0].flags = MEDIA_PAD_FL_SINK;
	n->rx_pads[1].flags = MEDIA_PAD_FL_SOURCE;
	n->capture_pad.flags = MEDIA_PAD_FL_SINK;
	ret = pipeline_register(n, &n->sensor, name, &n->sensor_pad, false);
	if (!ret)
		ret = media_entity_pads_init(&n->receiver, 2, n->rx_pads);
	if (!ret)
		ret = media_entity_pads_init(&n->vdev.entity, 1, &n->capture_pad);
	if (!ret && standard && hd_frames)
		ret = pipeline_register(n, &n->isp, "Cannon ISP", n->isp_pads, true);
	if (!ret)
		ret = media_device_register_entity(m, &n->receiver);
	return ret;
}

static int cannon_graph_publish(struct cannon_node *n)
{
	const u32 flags = MEDIA_LNK_FL_IMMUTABLE | MEDIA_LNK_FL_ENABLED;
	int ret;

	ret = media_create_pad_link(&n->sensor.entity, 0, &n->receiver, 0, flags);
	if (!ret && n->isp.v4l2_dev)
		ret = media_create_pad_link(&n->receiver, 1, &n->isp.entity, 0, flags);
	if (!ret)
		ret = media_create_pad_link(n->isp.v4l2_dev ? &n->isp.entity : &n->receiver,
					    1, &n->vdev.entity, 0, flags);
	if (!ret)
		ret = v4l2_device_register_ro_subdev_nodes(&n->v4l);
	if (!ret)
		ret = media_device_register(&n->media);
	return ret;
}

static void cannon_graph_cleanup(struct cannon_node *n)
{
	/* Also handles partially constructed graphs before /dev/mediaN exists. */
	media_device_unregister_entity(&n->receiver);
	v4l2_ctrl_handler_free(&n->sensor_ctrls);
	v4l2_ctrl_handler_free(&n->isp_ctrls);
	media_entity_cleanup(&n->vdev.entity);
	media_entity_cleanup(&n->receiver);
	media_entity_cleanup(&n->sensor.entity);
	media_entity_cleanup(&n->isp.entity);
	media_device_cleanup(&n->media);
}
