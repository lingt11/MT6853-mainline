// SPDX-License-Identifier: GPL-2.0-only
/* Receive-only interface. No raw register access, transmit or vendor ioctls. */
#include <linux/module.h>
#include <linux/of.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-fh.h>
#undef isspace
#include "fm_main.h"

unsigned int g_dbg_level = 0xfffffff5;
static struct fm *radio;
static struct v4l2_device v4l;
static struct video_device node;
static DEFINE_MUTEX(lock);
static struct file *owner;
static unsigned int freq = 8750;
#define CAPS (V4L2_CAP_RADIO | V4L2_CAP_TUNER)
static int query(struct file *f, void *p, struct v4l2_capability *c)
{
	strscpy(c->driver, "cannon-fm");
	strscpy(c->card, "Cannon FM");
	strscpy(c->bus_info, "platform:cannon-fm");
	return 0;
}
static int tuner(struct file *f, void *p, struct v4l2_tuner *t)
{
	int db;
	if (t->index)
		return -EINVAL;
	strscpy(t->name, "FM");
	t->type = V4L2_TUNER_RADIO;
	t->capability = V4L2_TUNER_CAP_LOW;
	t->rangelow = 8750 * 160;
	t->rangehigh = 10800 * 160;
	if (owner && !fm_getrssi(radio, &db))
		t->signal = clamp(db + 110, 0, 80) * 65535 / 80;
	return 0;
}
static int get_freq(struct file *f, void *p, struct v4l2_frequency *v)
{
	if (v->tuner)
		return -EINVAL;
	v->type = V4L2_TUNER_RADIO;
	v->frequency = freq * 160;
	return 0;
}
/* WMT can dispatch callbacks after close. Keep code resident once connected. */
static int prepare_receiver(void)
{
	static bool attempted;

	if (radio)
		return 0;
	if (attempted)
		return -ENODEV;
	attempted = true;
	__module_get(THIS_MODULE);
	if (fm_env_setup())
		return -EIO;
	radio = fm_dev_init(0);
	if (IS_ERR_OR_NULL(radio)) {
		radio = NULL;
		return -ENOMEM;
	}
	return 0;
}

static int set_freq(struct file *f, void *p, const struct v4l2_frequency *v)
{
	struct fm_tune_parm arg = { .band = FM_BAND_UE, .space = FM_SPACE_100K };
	if (v->tuner || v->type != V4L2_TUNER_RADIO ||
	    v->frequency < 8750 * 160 || v->frequency > 10800 * 160)
		return -EINVAL;
	if (owner && owner != f)
		return -EBUSY;
	arg.freq = DIV_ROUND_CLOSEST(v->frequency, 1600) * 10;
	if (!owner) {
		if (prepare_receiver() || fm_open(radio))
			return -EIO;
		if (fm_powerup(radio, &arg))
			goto off;
	}
	if (fm_tune(radio, &arg) || arg.err)
		goto off;
	freq = arg.freq;
	owner = f;
	return 0;
off:
	fm_powerdown(radio, 0);
	fm_close(radio);
	owner = NULL;
	return -EIO;
}
static int release_radio(struct file *f)
{
	mutex_lock(&lock);
	if (owner == f) {
		fm_powerdown(radio, 0);
		fm_close(radio);
		owner = NULL;
	}
	mutex_unlock(&lock);
	return v4l2_fh_release(f);
}
static const struct v4l2_ioctl_ops ops = {
	.vidioc_querycap = query, .vidioc_g_tuner = tuner,
	.vidioc_g_frequency = get_freq, .vidioc_s_frequency = set_freq,
};
static const struct v4l2_file_operations fops = {
	.owner = THIS_MODULE, .open = v4l2_fh_open, .release = release_radio,
	.unlocked_ioctl = video_ioctl2,
};
static int __init radio_start(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon"))
		return -ENODEV;
	strscpy(v4l.name, "cannon-fm");
	ret = v4l2_device_register(NULL, &v4l);
	if (ret)
		return ret;
	strscpy(node.name, "Cannon FM");
	node.fops = &fops;
	node.ioctl_ops = &ops;
	node.v4l2_dev = &v4l;
	node.device_caps = CAPS;
	node.release = video_device_release_empty;
	node.lock = &lock;
	ret = video_register_device(&node, VFL_TYPE_RADIO, -1);
	if (!ret)
		return 0;
	v4l2_device_unregister(&v4l);
	return ret;
}
static void __exit radio_stop(void)
{
	video_unregister_device(&node);
	v4l2_device_unregister(&v4l);
}
module_init(radio_start);
module_exit(radio_stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon WMT FM receive-only V4L2 tuner");
