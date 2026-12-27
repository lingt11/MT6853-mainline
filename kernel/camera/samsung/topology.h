/* SPDX-License-Identifier: GPL-2.0-only */
/* Each endpoint is a fixed logical route. CAMSV hardware is shared and
 * selected at stream start. Expose no writable links or fictitious subdevs.
 */
static int cannon_graph_init(struct cannon_node *n)
{
	struct media_device *m = &n->media;
	int ret;

	strscpy(m->model, n->vdev.name, sizeof(m->model));
	n->v4l.mdev = m;

	n->sensor.name = n->macro ? "HI259" : n->wide ? "OV8856" :
			 n->rear ? "GM1ST" : "3L6";
	n->sensor.function = MEDIA_ENT_F_CAM_SENSOR;
	n->receiver.name = "Cannon SENINF / CAMSV";
	n->receiver.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	n->sensor_pad.flags = MEDIA_PAD_FL_SOURCE;
	n->rx_pads[0].flags = MEDIA_PAD_FL_SINK;
	n->rx_pads[1].flags = MEDIA_PAD_FL_SOURCE;
	n->capture_pad.flags = MEDIA_PAD_FL_SINK;
	ret = media_entity_pads_init(&n->sensor, 1, &n->sensor_pad);
	if (!ret)
		ret = media_entity_pads_init(&n->receiver, 2, n->rx_pads);
	if (!ret)
		ret = media_entity_pads_init(&n->vdev.entity, 1, &n->capture_pad);
	if (!ret)
		ret = media_device_register_entity(m, &n->sensor);
	if (!ret)
		ret = media_device_register_entity(m, &n->receiver);
	return ret;
}

static int cannon_graph_publish(struct cannon_node *n)
{
	const u32 flags = MEDIA_LNK_FL_IMMUTABLE | MEDIA_LNK_FL_ENABLED;
	int ret;

	ret = media_create_pad_link(&n->sensor, 0, &n->receiver, 0, flags);
	if (!ret)
		ret = media_create_pad_link(&n->receiver, 1, &n->vdev.entity, 0, flags);
	if (!ret)
		ret = media_device_register(&n->media);
	return ret;
}

static void cannon_graph_cleanup(struct cannon_node *n)
{
	/* Also handles partially constructed graphs before /dev/mediaN exists. */
	media_device_unregister_entity(&n->receiver);
	media_device_unregister_entity(&n->sensor);
	media_entity_cleanup(&n->vdev.entity);
	media_entity_cleanup(&n->receiver);
	media_entity_cleanup(&n->sensor);
	media_device_cleanup(&n->media);
}
