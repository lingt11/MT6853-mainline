// SPDX-License-Identifier: GPL-2.0-only
/* The Cannon sensor bus has no confirmed AP interrupt route. */
static bool stk_poll_active(struct stk3310_data *d)
{
	return !d->poll_stopped && (d->edge[0].enabled || d->edge[1].enabled);
}

static void stk_poll_events(struct work_struct *work)
{
	struct stk3310_data *d = container_of(to_delayed_work(work),
					     struct stk3310_data, poll);
	struct iio_dev *indio = i2c_get_clientdata(d->client);
	unsigned int i;

	guard(mutex)(&d->lock);
	if (!stk_poll_active(d))
		return;

	for (i = 0; i < ARRAY_SIZE(d->edge); i++) {
		const struct iio_chan_spec *ch = &indio->channels[i];
		struct stk_edge *e = &d->edge[i];
		enum iio_event_direction dir;
		__be16 raw;
		u16 value;

		if (!e->enabled || regmap_bulk_read(d->regmap, ch->address,
						    &raw, sizeof(raw)))
			continue;
		value = be16_to_cpu(raw);
		if (e->valid && e->last < e->high && value >= e->high)
			dir = IIO_EV_DIR_RISING;
		else if (e->valid && e->last > e->low && value <= e->low)
			dir = IIO_EV_DIR_FALLING;
		else
			dir = IIO_EV_DIR_NONE;
		e->last = value;
		e->valid = true;
		if (dir != IIO_EV_DIR_NONE && (e->enabled & BIT(dir)))
			iio_push_event(indio, IIO_UNMOD_EVENT_CODE(ch->type, 0,
				       IIO_EV_TYPE_THRESH, dir), iio_get_time_ns(indio));
	}
	queue_delayed_work(system_freezable_wq, &d->poll, msecs_to_jiffies(100));
}
