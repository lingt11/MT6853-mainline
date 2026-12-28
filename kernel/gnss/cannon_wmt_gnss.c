// SPDX-License-Identifier: GPL-2.0
/*
 * Experimental MediaTek CONSYS 6853 WMT/STP GNSS transport for cannon.
 * WMT owns all pin, clock, power and shared-radio sequencing.
 */
#include <linux/capability.h>
#include <linux/gnss.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/suspend.h>
#include <linux/workqueue.h>

#include "osal_typedef.h"
#include "stp_exp.h"
#include "wmt_exp.h"
#include "cannon_wmt_gnss_board.h"

#define CANNON_GNSS_POLL_MS	25
#define CANNON_GNSS_CHUNK	1024U

static bool allow_power = true;
module_param(allow_power, bool, 0400);
MODULE_PARM_DESC(allow_power, "Allow privileged GNSS open on a matched board; 0 disables the device");

static struct gnss_device *gnss;
static struct delayed_work rx_work;
static bool rx_running;
static DEFINE_MUTEX(power_lock);
static bool powered;
static bool suspend_pending;
static char registered_node[32];
module_param_string(registered_node, registered_node, sizeof(registered_node), 0444);
MODULE_PARM_DESC(registered_node, "Exact registered GNSS device name");

static u8 rx_buf[CANNON_GNSS_CHUNK];

/* STP silently discards traffic for unregistered tasks. Its callback table
 * has no synchronized unregister operation. Keep this transport resident
 * until reboot, leaving power and FIFO draining tied to the file lifetime.
 */
static void cannon_gnss_event(void)
{
	if (READ_ONCE(rx_running))
		mod_delayed_work(system_freezable_wq, &rx_work, 0);
}

static void cannon_gnss_rx(struct work_struct *work)
{
	unsigned int chunk;
	int ret;

	if (!READ_ONCE(rx_running))
		return;

	/*
	 * Only this worker produces into the FIFO and close cancels it
	 * before the core resets the FIFO. The reader can only free space.
	 * The timer also retries when the reader frees FIFO space.
	 */
	chunk = min(kfifo_avail(&gnss->read_fifo), CANNON_GNSS_CHUNK);
	if (chunk && mtk_wcn_stp_is_ready()) {
		ret = mtk_wcn_stp_receive_data(rx_buf, chunk, GPS_TASK_INDX);
		if (ret > 0 && ret <= chunk)
			gnss_insert_raw(gnss, rx_buf, ret);
		else if (ret < 0 || ret > chunk)
			pr_warn_ratelimited("cannon GNSS: STP receive returned %d\n", ret);
	}

	if (READ_ONCE(rx_running))
		queue_delayed_work(system_freezable_wq, &rx_work,
				   msecs_to_jiffies(CANNON_GNSS_POLL_MS));
}

static void cannon_gnss_off(void)
{
	lockdep_assert_held(&power_lock);
	if (mtk_wcn_wmt_func_off(WMTDRV_TYPE_GPS) == MTK_WCN_BOOL_TRUE)
		powered = false;
	else
		pr_warn("cannon GNSS: WMT power-off failed\n");
}

static int cannon_gnss_open(struct gnss_device *gdev)
{
	int ret;

	if (!allow_power || !capable(CAP_SYS_RAWIO))
		return -EPERM;

	mutex_lock(&power_lock);
	if (suspend_pending) {
		ret = -EBUSY;
		goto unlock;
	}

	ret = cannon_gnss_board_ready();
	if (ret)
		goto unlock;

	/* Recover from an earlier off failure before another power-on. */
	if (powered) {
		cannon_gnss_off();
		if (powered) {
			ret = -EIO;
			goto unlock;
		}
	}

	if (!mtk_wcn_stp_is_ready() ||
	    mtk_wcn_stp_register_event_cb(GPS_TASK_INDX, cannon_gnss_event)) {
		ret = -EAGAIN;
		goto unlock;
	}
	if (mtk_wcn_wmt_func_on(WMTDRV_TYPE_GPS) != MTK_WCN_BOOL_TRUE) {
		ret = -ENODEV;
		goto unlock;
	}

	powered = true;
	if (!mtk_wcn_stp_is_ready()) {
		cannon_gnss_off();
		ret = -EIO;
		goto unlock;
	}

	WRITE_ONCE(rx_running, true);
	queue_delayed_work(system_freezable_wq, &rx_work, 0);
unlock:
	mutex_unlock(&power_lock);
	return ret;
}

static void cannon_gnss_close(struct gnss_device *gdev)
{
	WRITE_ONCE(rx_running, false);
	cancel_delayed_work_sync(&rx_work);
	mutex_lock(&power_lock);
	if (powered)
		cannon_gnss_off();
	mutex_unlock(&power_lock);
}

static int cannon_gnss_pm(struct notifier_block *nb, unsigned long event, void *unused)
{
	int ret = NOTIFY_OK;

	mutex_lock(&power_lock);
	switch (event) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		/* No validated WMT resume/recovery while this client owns GPS. */
		if (powered)
			ret = notifier_from_errno(-EBUSY);
		else
			suspend_pending = true;
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
	case PM_POST_RESTORE:
		suspend_pending = false;
		break;
	default:
		ret = NOTIFY_DONE;
		break;
	}
	mutex_unlock(&power_lock);
	return ret;
}

static struct notifier_block cannon_gnss_pm_notifier = {
	.notifier_call = cannon_gnss_pm,
};

static int cannon_gnss_write(struct gnss_device *gdev, const unsigned char *buf,
			     size_t count)
{
	int ret;

	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (!mtk_wcn_stp_is_ready())
		return -EIO;

	/* STP accepts a whole payload or reports zero when its window is full. */
	ret = mtk_wcn_stp_send_data((u8 *)buf, min_t(size_t, count, CANNON_GNSS_CHUNK),
				   GPS_TASK_INDX);
	if (!ret)
		return -EAGAIN; /* GNSS core must never see zero progress. */
	if (ret > 0 && ret > min_t(size_t, count, CANNON_GNSS_CHUNK))
		return -EIO;
	return ret;
}

static const struct gnss_operations cannon_gnss_ops = {
	.open = cannon_gnss_open,
	.close = cannon_gnss_close,
	.write_raw = cannon_gnss_write,
};

static int __init cannon_gnss_init(void)
{
	int ret;

	if (!allow_power)
		return -EPERM;
	ret = cannon_gnss_board_ready();
	if (ret) {
		pr_err("cannon GNSS: verified CONSYS LNA states unavailable: %d\n", ret);
		return ret;
	}

	gnss = gnss_allocate_device(NULL);
	if (!gnss)
		return -ENOMEM;

	INIT_DELAYED_WORK(&rx_work, cannon_gnss_rx);
	gnss->type = GNSS_TYPE_MTK;
	gnss->ops = &cannon_gnss_ops;

	ret = register_pm_notifier(&cannon_gnss_pm_notifier);
	if (ret)
		goto put_device;
	ret = gnss_register_device(gnss);
	if (!ret) {
		strscpy(registered_node, dev_name(&gnss->dev),
			sizeof(registered_node));
		return 0;
	}
	unregister_pm_notifier(&cannon_gnss_pm_notifier);
put_device:
	gnss_put_device(gnss);
	return ret;
}

module_init(cannon_gnss_init);

MODULE_DESCRIPTION("Experimental cannon WMT/STP GNSS transport");
MODULE_LICENSE("GPL");
