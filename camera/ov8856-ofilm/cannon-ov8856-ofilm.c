// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fixed-preview sensor subdevice for the verified 24 MHz Cannon OFILM
 * module. This driver does not own the SENINF receiver or CAMSV DMA.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/regulator/consumer.h>

#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#include "mode.h"

#define OFILM_CODE MEDIA_BUS_FMT_SBGGR10_1X10
#define OFILM_PIXEL_RATE 144000000
#define OFILM_LINK_FREQ 360000000LL
#define OFILM_MODE_SELECT 0x0100
#define OFILM_SOFT_RESET 0x0103
#define OFILM_CHIP_ID_HIGH 0x300b

static const struct {
	const char *name;
	int uv;
} supplies[] = {
	{ "dovdd", 1800000 },
	{ "avdd", 2804000 },
	{ "dvdd", 1200000 },
};

struct ofilm {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *exposure, *gain;
	struct v4l2_mbus_config_mipi_csi2 csi2;
	struct device_node *peer;
	struct device_node *peer_parent;
	struct i2c_client *client;
	struct mutex lock;
	struct regulator *rails[ARRAY_SIZE(supplies)];
	struct gpio_desc *reset;
	struct clk *xclk;
	unsigned long rail_mask;
	bool clock_on;
	bool rate_locked;
	bool reset_owned;
	bool streaming, bars;
	bool suspended;
	bool removing;
};

static inline struct ofilm *to_ofilm(struct v4l2_subdev *sd)
{
	return container_of(sd, struct ofilm, sd);
}

static int ofilm_write(void *ctx, unsigned short addr, unsigned char value)
{
	struct ofilm *s = ctx;
	u8 command[] = { addr >> 8, addr & 0xff, value };
	int ret = i2c_master_send(s->client, command, sizeof(command));

	if (ret != sizeof(command))
		return ret < 0 ? ret : -EIO;
	/* Allow the first write, software reset, to settle before standby. */
	if (addr == OFILM_SOFT_RESET && value == 1)
		usleep_range(2000, 3000);
	return 0;
}

static int ofilm_read(struct ofilm *s, u16 addr, u8 *data, u16 len)
{
	/* Cannon's FIFO adapter supports a single returned byte per transfer. */
	u8 command[2];
	struct i2c_msg msg[] = {
		{ .addr = s->client->addr, .len = sizeof(command), .buf = command },
		{ .addr = s->client->addr, .flags = I2C_M_RD, .len = 1 },
	};
	int ret;

	if (!len || len - 1 > 0xffff - addr)
		return -EINVAL;
	while (len--) {
		command[0] = addr >> 8;
		command[1] = addr & 255;
		msg[1].buf = data++;
		ret = i2c_transfer(s->client->adapter, msg, ARRAY_SIZE(msg));
		if (ret != ARRAY_SIZE(msg))
			return ret < 0 ? ret : -EIO;
		addr++;
	}
	return 0;
}

static int ofilm_normal_orientation(struct ofilm *s)
{
	/* Vendor IMAGE_NORMAL read/modify/write, before stream-on. */
	static const struct { u16 addr; u8 keep, set; } normal[] = {
		{ 0x3820, 0xb9, 0x00 },
		{ 0x3821, 0xf9, 0x46 },
		{ 0x502e, 0xfc, 0x03 },
		{ 0x5001, 0xfb, 0x00 },
		{ 0x5004, 0xfb, 0x04 },
		{ 0x376b, 0xc0, 0x30 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(normal); i++) {
		u8 value;
		int ret = ofilm_read(s, normal[i].addr, &value, 1);

		if (ret)
			return ret;
		ret = ofilm_write(s, normal[i].addr,
				  (value & normal[i].keep) | normal[i].set);
		if (ret)
			return ret;
	}
	return 0;
}

static int ofilm_pattern(struct ofilm *s)
{
	static const struct cannon_ov8856_reg regs[] = {
		{ 0x5000, 0x57 }, { 0x5001, 0x02 }, { 0x5e00, 0x80 },
	};
	unsigned int i;
	int ret;
	u8 val;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = ofilm_write(s, regs[i].addr, regs[i].value);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = ofilm_read(s, regs[i].addr, &val, 1);
		if (ret || val != regs[i].value)
			return ret ?: -EIO;
	}
	return 0;
}

static int ofilm_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct ofilm *s = container_of(ctrl->handler, struct ofilm, ctrls);

	if (s->removing || s->streaming)
		return -EBUSY;
	if (ctrl->id == V4L2_CID_TEST_PATTERN)
		s->bars = !!ctrl->val;
	return 0;
}

static const struct v4l2_ctrl_ops ofilm_ctrl_ops = {
	.s_ctrl = ofilm_set_ctrl,
};

/* Caller holds lock. Keep ownership of any rail whose disable fails. */
static int ofilm_power_off(struct ofilm *s)
{
	int i, ret = 0;

	if (s->clock_on) {
		clk_disable_unprepare(s->xclk);
		s->clock_on = false;
	}
	if (s->reset_owned) {
		ret = gpiod_set_value_cansleep(s->reset, 1);
		if (ret)
			goto out_rate;
		s->reset_owned = false;
		usleep_range(10000, 11000);
	}
	for (i = ARRAY_SIZE(supplies) - 1; i >= 0; i--) {
		if (!(s->rail_mask & BIT(i)))
			continue;
		ret = regulator_disable(s->rails[i]);
		if (ret)
			break;	/* Keep lower rails on until the upper one is off. */
		s->rail_mask &= ~BIT(i);
		usleep_range(1000, 1500);
	}
out_rate:
	if (s->rate_locked) {
		clk_rate_exclusive_put(s->xclk);
		s->rate_locked = false;
	}
	return ret;
}

static int ofilm_power_on(struct ofilm *s)
{
	unsigned int i;
	int ret;

	if (s->rail_mask || s->reset_owned)
		return -EBUSY;
	ret = clk_rate_exclusive_get(s->xclk);
	if (ret)
		return ret;
	s->rate_locked = true;
	if (clk_get_rate(s->xclk) != CANNON_OV8856_XCLK)
		return -EINVAL;

	ret = gpiod_direction_output(s->reset, 1);
	if (ret)
		return ret;
	s->reset_owned = true;
	usleep_range(10000, 11000);
	for (i = 0; i < ARRAY_SIZE(supplies); i++) {
		ret = regulator_set_voltage(s->rails[i], supplies[i].uv,
					    supplies[i].uv);
		if (ret)
			return ret;
		ret = regulator_enable(s->rails[i]);
		if (ret)
			return ret;
		s->rail_mask |= BIT(i);
		ret = regulator_get_voltage(s->rails[i]);
		if (ret != supplies[i].uv)
			return ret < 0 ? ret : -EINVAL;
		usleep_range(1000, 1500);
	}
	ret = gpiod_set_value_cansleep(s->reset, 0);
	if (ret)
		return ret;
	usleep_range(10000, 11000);
	ret = clk_prepare_enable(s->xclk);
	if (ret)
		return ret;
	s->clock_on = true;
	usleep_range(1000, 1500);
	return 0;
}

static int ofilm_validate_pipeline(struct ofilm *s)
{
	struct media_pipeline *pipeline;
	struct media_pad *remote;
	struct v4l2_subdev *receiver;

	/* The receiver starts the MC pipeline before invoking s_stream. */
	pipeline = media_pad_pipeline(&s->pad);
	if (!pipeline)
		return -ENOLINK;
	remote = media_pad_remote_pad_unique(&s->pad);
	if (IS_ERR(remote))
		return PTR_ERR(remote);
	if (media_pad_pipeline(remote) != pipeline ||
	    !(remote->flags & MEDIA_PAD_FL_SINK) ||
	    !is_media_entity_v4l2_subdev(remote->entity) ||
	    !remote->entity->ops || !remote->entity->ops->get_fwnode_pad)
		return -ENOLINK;
	receiver = media_entity_to_v4l2_subdev(remote->entity);
	if (!receiver->dev || receiver->dev->of_node != s->peer_parent ||
	    media_entity_get_fwnode_pad(remote->entity, of_fwnode_handle(s->peer),
					MEDIA_PAD_FL_SINK) != remote->index)
		return -ENOLINK;
	return 0;
}

static int ofilm_start(struct ofilm *s)
{
	u8 id[2], mode;
	unsigned int chip;
	int ret;

	ret = ofilm_validate_pipeline(s);
	if (ret)
		return ret;

	ret = ofilm_power_off(s);
	if (ret)
		return ret;
	ret = ofilm_power_on(s);
	if (ret)
		return ret;
	ret = ofilm_read(s, OFILM_CHIP_ID_HIGH, id, sizeof(id));
	if (ret)
		return ret;
	chip = id[0] << 8 | id[1];
	if (chip != CANNON_OV8856_CHIP_ID)
		return -ENODEV;
	/*
	 * Board integration verifies exclusive sensor ownership. Also refuse
	 * table replay if observed mode is not standby.
	 */
	ret = ofilm_read(s, OFILM_MODE_SELECT, &mode, 1);
	if (ret)
		return ret;
	if (mode != 0)
		return -EBUSY;

	ret = cannon_ov8856_program_standby(s, clk_get_rate(s->xclk),
					   s->csi2.num_data_lanes, chip,
					   s->client->addr, 1, ofilm_write);
	if (ret)
		return ret;
	ret = ofilm_normal_orientation(s);
	if (ret)
		return ret;
	ret = ofilm_exposure(s, s->exposure->cur.val, s->gain->cur.val, ofilm_write);
	if (ret)
		return ret;
	if (s->bars) {
		ret = ofilm_pattern(s);
		if (ret)
			return ret;
	}
	return ofilm_write(s, OFILM_MODE_SELECT, 1);
}

static int ofilm_stop(struct ofilm *s)
{
	int ret = 0, power_ret;

	if (s->streaming)
		ret = ofilm_write(s, OFILM_MODE_SELECT, 0);
	s->streaming = false;
	power_ret = ofilm_power_off(s);
	if (ret)
		dev_warn(&s->client->dev, "I2C standby failed: %d\n", ret);
	if (power_ret)
		dev_err(&s->client->dev, "power-off incomplete: %d\n", power_ret);
	/* Confirmed hardware reset/off also satisfies the stop contract. */
	return power_ret;
}

static int ofilm_s_stream(struct v4l2_subdev *sd, int on)
{
	struct ofilm *s = to_ofilm(sd);
	int ret = 0, power_ret;

	mutex_lock(&s->lock);
	if (!on) {
		ret = ofilm_stop(s);
	} else if (s->removing) {
		ret = -ENODEV;
	} else if (s->suspended) {
		ret = -EBUSY;
	} else if (!s->streaming) {
		ret = ofilm_start(s);
		if (!ret) {
			s->streaming = true;
		} else {
			power_ret = ofilm_power_off(s);
			if (power_ret)
				dev_err(&s->client->dev,
					"start failed (%d); power-off incomplete (%d)\n",
					ret, power_ret);
		}
	}
	mutex_unlock(&s->lock);
	return ret;
}

static int ofilm_enum_code(struct v4l2_subdev *sd,
			   struct v4l2_subdev_state *state,
			   struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->pad || code->index)
		return -EINVAL;
	code->code = OFILM_CODE;
	return 0;
}

static int ofilm_enum_size(struct v4l2_subdev *sd,
			   struct v4l2_subdev_state *state,
			   struct v4l2_subdev_frame_size_enum *size)
{
	if (size->pad || size->index || size->code != OFILM_CODE)
		return -EINVAL;
	size->min_width = size->max_width = CANNON_OV8856_WIDTH;
	size->min_height = size->max_height = CANNON_OV8856_HEIGHT;
	return 0;
}

static int ofilm_get_fmt(struct v4l2_subdev *sd,
			 struct v4l2_subdev_state *state,
			 struct v4l2_subdev_format *format)
{
	if (format->pad)
		return -EINVAL;
	format->format = (struct v4l2_mbus_framefmt) {
		.width = CANNON_OV8856_WIDTH,
		.height = CANNON_OV8856_HEIGHT,
		.code = OFILM_CODE,
		.field = V4L2_FIELD_NONE,
		.colorspace = V4L2_COLORSPACE_RAW,
	};
	return 0;
}

static int ofilm_set_fmt(struct v4l2_subdev *sd,
			 const struct v4l2_subdev_client_info *ci,
			 struct v4l2_subdev_state *state,
			 struct v4l2_subdev_format *format)
{
	return ofilm_get_fmt(sd, state, format);
}

static int ofilm_get_bus(struct v4l2_subdev *sd, unsigned int pad,
			 struct v4l2_mbus_config *config)
{
	if (pad)
		return -EINVAL;
	config->type = V4L2_MBUS_CSI2_DPHY;
	config->bus.mipi_csi2 = to_ofilm(sd)->csi2;
	return 0;
}

static const struct v4l2_subdev_video_ops ofilm_video_ops = {
	.s_stream = ofilm_s_stream,
};

static const struct v4l2_subdev_pad_ops ofilm_pad_ops = {
	.enum_mbus_code = ofilm_enum_code,
	.enum_frame_size = ofilm_enum_size,
	.get_fmt = ofilm_get_fmt,
	.set_fmt = ofilm_set_fmt,
	.get_mbus_config = ofilm_get_bus,
};

static const struct v4l2_subdev_ops ofilm_ops = {
	.video = &ofilm_video_ops,
	.pad = &ofilm_pad_ops,
};

static const struct media_entity_operations ofilm_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static void ofilm_put_graph(void *data)
{
	struct ofilm *s = data;

	of_node_put(s->peer_parent);
	of_node_put(s->peer);
}

static int ofilm_parse_graph(struct device *dev, struct ofilm *s)
{
	struct v4l2_fwnode_endpoint cfg = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct device_node *ep, *peer, *back, *parent;
	u32 clk_lane, data_lanes[CANNON_OV8856_LANES];
	int ret = -EINVAL;

	/* No fallback to implicit default lanes, peer, or link frequencies. */
	if (of_graph_get_endpoint_count(dev->of_node) != 1)
		return ret;
	ep = of_graph_get_next_endpoint(dev->of_node, NULL);
	if (!ep)
		return ret;
	peer = of_graph_get_remote_endpoint(ep);
	if (!peer)
		goto put_ep;
	back = of_graph_get_remote_endpoint(peer);
	parent = of_graph_get_port_parent(peer);
	if (back != ep || !parent || !of_device_is_available(parent))
		goto put_peer;
	if (of_property_count_u32_elems(ep, "clock-lanes") != 1 ||
	    of_property_read_u32(ep, "clock-lanes", &clk_lane) ||
	    of_property_count_u32_elems(ep, "data-lanes") != ARRAY_SIZE(data_lanes) ||
	    of_property_read_u32_array(ep, "data-lanes", data_lanes,
				       ARRAY_SIZE(data_lanes)) ||
	    clk_lane == data_lanes[0] || clk_lane == data_lanes[1] ||
	    data_lanes[0] == data_lanes[1])
		goto put_peer;

	ret = v4l2_fwnode_endpoint_alloc_parse(of_fwnode_handle(ep), &cfg);
	if (ret)
		goto put_peer;
	if (cfg.bus.mipi_csi2.num_data_lanes != CANNON_OV8856_LANES ||
	    cfg.bus.mipi_csi2.clock_lane != clk_lane ||
	    cfg.bus.mipi_csi2.data_lanes[0] != data_lanes[0] ||
	    cfg.bus.mipi_csi2.data_lanes[1] != data_lanes[1] ||
	    cfg.nr_of_link_frequencies != 1 ||
	    cfg.link_frequencies[0] != OFILM_LINK_FREQ) {
		ret = -EINVAL;
	} else {
		s->csi2 = cfg.bus.mipi_csi2;
		s->peer = of_node_get(peer);
		s->peer_parent = of_node_get(parent);
		ret = devm_add_action_or_reset(dev, ofilm_put_graph, s);
	}
	v4l2_fwnode_endpoint_free(&cfg);
put_peer:
	of_node_put(parent);
	of_node_put(back);
	of_node_put(peer);
put_ep:
	of_node_put(ep);
	return ret;
}

static int ofilm_probe(struct i2c_client *client)
{
	static const char * const patterns[] = { "Disabled", "Color Bars" };
	static const s64 freqs[] = { OFILM_LINK_FREQ };
	struct device *dev = &client->dev;
	struct v4l2_ctrl *control;
	struct ofilm *s;
	const char *bayer;
	unsigned int i;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") || !dev->of_node ||
	    !of_device_is_available(dev->of_node) ||
	    client->flags & I2C_CLIENT_TEN ||
	    client->addr != CANNON_OV8856_I2C_ADDR ||
	    !i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -ENODEV;
	/* RAW_B + IMAGE_NORMAL is the stock candidate, not a SKU detector. */
	if (of_property_read_string(dev->of_node, "xiaomi,verified-bayer-order",
				    &bayer) || strcmp(bayer, "bggr"))
		return dev_err_probe(dev, -EINVAL, "verified BGGR declaration required\n");
	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->client = client;
	mutex_init(&s->lock);
	ret = ofilm_parse_graph(dev, s);
	if (ret)
		return dev_err_probe(dev, ret, "verified reciprocal CSI endpoint required\n");

	s->reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(s->reset))
		return dev_err_probe(dev, PTR_ERR(s->reset), "missing reset GPIO\n");
	if (!gpiod_is_active_low(s->reset))
		return dev_err_probe(dev, -EINVAL, "reset must be active-low\n");
	s->xclk = devm_clk_get(dev, "xclk");
	if (IS_ERR(s->xclk))
		return dev_err_probe(dev, PTR_ERR(s->xclk), "missing 24 MHz clock\n");

	for (i = 0; i < ARRAY_SIZE(supplies); i++) {
		struct device_node *supply;
		char property[24];

		snprintf(property, sizeof(property), "%s-supply", supplies[i].name);
		supply = of_parse_phandle(dev->of_node, property, 0);
		if (!supply)
			return dev_err_probe(dev, -EINVAL, "missing %s\n", property);
		of_node_put(supply);
		s->rails[i] = devm_regulator_get(dev, supplies[i].name);
		if (IS_ERR(s->rails[i]))
			return dev_err_probe(dev, PTR_ERR(s->rails[i]), "%s\n", property);
	}

	v4l2_i2c_subdev_init(&s->sd, client, &ofilm_ops);
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->sd.entity.ops = &ofilm_entity_ops;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		return ret;
	v4l2_ctrl_handler_init(&s->ctrls, 5);
	s->ctrls.lock = &s->lock;
	s->exposure = v4l2_ctrl_new_std(&s->ctrls, &ofilm_ctrl_ops, V4L2_CID_EXPOSURE,
				       6, OFILM_EXP_MAX, 1, OFILM_EXP_DEFAULT);
	s->gain = v4l2_ctrl_new_std(&s->ctrls, &ofilm_ctrl_ops, V4L2_CID_ANALOGUE_GAIN,
				   128, 1920, 2, OFILM_GAIN_DEFAULT);
	v4l2_ctrl_new_std_menu_items(&s->ctrls, &ofilm_ctrl_ops, V4L2_CID_TEST_PATTERN,
				     1, 0, 0, patterns);
	control = v4l2_ctrl_new_int_menu(&s->ctrls, NULL, V4L2_CID_LINK_FREQ,
					 0, 0, freqs);
	if (control)
		control->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	control = v4l2_ctrl_new_std(&s->ctrls, NULL, V4L2_CID_PIXEL_RATE,
				   OFILM_PIXEL_RATE, OFILM_PIXEL_RATE, 1,
				   OFILM_PIXEL_RATE);
	if (control)
		control->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	s->sd.ctrl_handler = &s->ctrls;
	ret = s->ctrls.error;
	if (!ret)
		ret = v4l2_async_register_subdev(&s->sd);
	if (ret) {
		v4l2_ctrl_handler_free(&s->ctrls);
		media_entity_cleanup(&s->sd.entity);
	}
	return ret;
}

static void ofilm_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct ofilm *s = to_ofilm(sd);

	mutex_lock(&s->lock);
	s->removing = true;
	mutex_unlock(&s->lock);
	/* The receiver's async unbind must quiesce all its subdev users. */
	v4l2_async_unregister_subdev(sd);
	mutex_lock(&s->lock);
	ofilm_stop(s);
	mutex_unlock(&s->lock);
	v4l2_ctrl_handler_free(&s->ctrls);
	media_entity_cleanup(&sd->entity);
}

static int ofilm_suspend(struct device *dev)
{
	struct ofilm *s = to_ofilm(dev_get_drvdata(dev));
	int ret = 0;

	mutex_lock(&s->lock);
	/* The receiver must stop its pipeline before system suspend. */
	if (s->streaming || s->rail_mask || s->reset_owned)
		ret = -EBUSY;
	else
		s->suspended = true;
	mutex_unlock(&s->lock);
	return ret;
}

static int ofilm_resume(struct device *dev)
{
	struct ofilm *s = to_ofilm(dev_get_drvdata(dev));

	mutex_lock(&s->lock);
	s->suspended = false;
	mutex_unlock(&s->lock);
	return 0;
}

static DEFINE_SIMPLE_DEV_PM_OPS(ofilm_pm, ofilm_suspend, ofilm_resume);

static const struct of_device_id ofilm_of_match[] = {
	{ .compatible = "xiaomi,cannon-ov8856-ofilm" },
	{ }
};
MODULE_DEVICE_TABLE(of, ofilm_of_match);

static struct i2c_driver ofilm_driver = {
	.driver = {
		.name = "cannon-ov8856-ofilm",
		.suppress_bind_attrs = true,
		.of_match_table = ofilm_of_match,
		.pm = pm_sleep_ptr(&ofilm_pm),
	},
	.probe = ofilm_probe,
	.remove = ofilm_remove,
};
module_i2c_driver(ofilm_driver);

MODULE_DESCRIPTION("Cannon OV8856 OFILM 24 MHz V4L2 sensor");
MODULE_LICENSE("GPL");
