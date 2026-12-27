// SPDX-License-Identifier: GPL-2.0-only
/* No AP interrupt line. Compare successive hardware counts, not samples
 * of acceleration. Account for the 16-bit wrap and coalesce crossings.
 */
static void step_poll(struct work_struct *work)
{
	struct bmi270_data *d = container_of(to_delayed_work(work),
					     struct bmi270_data, step_work);
	struct iio_dev *indio = dev_get_drvdata(d->dev);
	int count;

	guard(mutex)(&d->mutex);
	if (!d->step_events)
		return;
	if (bmi270_read_steps(d, &count) >= 0) {
		unsigned int delta = (u16)(count - d->step_last);

		d->step_last = count;
		d->step_pending += delta;
		if (d->step_pending >= d->step_interval) {
			d->step_pending %= d->step_interval;
			iio_push_event(indio, IIO_UNMOD_EVENT_CODE(IIO_STEPS, 0,
				       IIO_EV_TYPE_CHANGE, IIO_EV_DIR_NONE),
				       iio_get_time_ns(indio));
		}
	}
	queue_delayed_work(system_freezable_wq, &d->step_work, HZ);
}

static int step_events_set(struct bmi270_data *d, bool enable)
{
	int count, ret;

	lockdep_assert_held(&d->mutex);
	if (d->events_stopped)
		return -ENODEV;
	if (d->step_events == enable)
		return 0;
	if (enable) {
		if (!d->steps_enabled)
			return -EINVAL;
		ret = bmi270_read_steps(d, &count);
		if (ret < 0)
			return ret;
		d->step_last = count;
		d->step_pending = 0;
		d->step_events = true;
		queue_delayed_work(system_freezable_wq, &d->step_work, HZ);
	} else {
		d->step_events = false;
		cancel_delayed_work(&d->step_work);
	}
	return 0;
}

static void events_stop(void *ptr)
{
	struct bmi270_data *d = ptr;

	scoped_guard(mutex, &d->mutex) {
		d->events_stopped = true;
		if (d->motion_mask & BMI270_MOTION_XYZ_MSK)
			bmi270_update_feature_reg(d, BMI270_ANYMO2_REG,
						  BMI270_FEAT_MOTION_ENABLE_MSK, 0);
		if (d->motion_mask & BIT(3))
			bmi270_update_feature_reg(d, BMI270_NOMO2_REG,
						  BMI270_FEAT_MOTION_ENABLE_MSK, 0);
		d->motion_mask = 0;
		d->step_events = false;
	}
	cancel_delayed_work_sync(&d->step_work);
	cancel_delayed_work_sync(&d->motion_work);
}
