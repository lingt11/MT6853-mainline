// SPDX-License-Identifier: GPL-2.0-only
#define STILL_BIT BIT(3)

static unsigned int motion_bit(const struct iio_chan_spec *chan)
{
	switch (chan->channel2) {
	case IIO_MOD_X: return BIT(0);
	case IIO_MOD_Y: return BIT(1);
	case IIO_MOD_Z: return BIT(2);
	case IIO_MOD_X_AND_Y_AND_Z: return STILL_BIT;
	default: return 0;
	}
}

/* Without a routed IRQ, a short status pulse may be missed. Qualify
 * successive sample deltas over the configured period as a fallback.
 */
static void motion_sample(struct bmi270_data *d, unsigned int status, s64 ts)
{
	struct iio_dev *indio = dev_get_drvdata(d->dev);
	__le16 sample[3];
	unsigned int peak[2] = {};
	s64 now = ktime_get_ns();
	int i;

	if (regmap_bulk_read(d->regmap, BMI270_ACCEL_X_REG, sample, sizeof(sample))) {
		d->motion_valid = false;
		return;
	}
	for (i = 0; i < 3; i++) {
		s16 v = le16_to_cpu(sample[i]);
		unsigned int delta = abs((int)v - d->motion_prev[i]);

		d->motion_prev[i] = v;
		if (d->motion_mask & BIT(i))
			peak[0] = max(peak[0], delta);
		peak[1] = max(peak[1], delta);
	}
	for (i = 0; i < 2; i++) {
		bool hit = status & (i ? BMI270_INT_STATUS_0_NOMOTION_MSK :
					 BMI270_INT_STATUS_0_MOTION_MSK);
		bool moving = peak[i] > d->motion_threshold[i];
		u64 event;

		if (!(d->motion_mask & (i ? STILL_BIT : BMI270_MOTION_XYZ_MSK)))
			continue;
		if (!hit && (!d->motion_valid || (i ? moving : !moving))) {
			d->motion_since[i] = 0;
			d->motion_sent[i] = false;
			continue;
		}
		if (!d->motion_since[i])
			d->motion_since[i] = now;
		if (d->motion_sent[i] || (!hit &&
		    now - d->motion_since[i] < d->motion_period[i]))
			continue;
		d->motion_sent[i] = true;
		event = IIO_MOD_EVENT_CODE(IIO_ACCEL, 0,
				(i ? IIO_MOD_X_AND_Y_AND_Z : IIO_MOD_X_OR_Y_OR_Z),
				(i ? IIO_EV_TYPE_ROC : IIO_EV_TYPE_MAG_ADAPTIVE),
				IIO_EV_DIR_RISING);
		iio_push_event(indio, event, ts);
	}
	d->motion_valid = true;
}

static void motion_poll(struct work_struct *work)
{
	struct bmi270_data *d = container_of(to_delayed_work(work),
					     struct bmi270_data, motion_work);
	struct iio_dev *indio = dev_get_drvdata(d->dev);
	unsigned int status;
	s64 ts;

	guard(mutex)(&d->mutex);
	if (!d->motion_mask)
		return;
	if (!regmap_read(d->regmap, BMI270_INT_STATUS_0_REG, &status)) {
		ts = iio_get_time_ns(indio);
		motion_sample(d, status, ts);
	} else {
		d->motion_valid = false;
	}
	queue_delayed_work(system_freezable_wq, &d->motion_work, msecs_to_jiffies(20));
}

static int motion_set(struct bmi270_data *d, const struct iio_chan_spec *chan,
		      bool enable)
{
	unsigned int bit = motion_bit(chan), next, axes, status;
	bool still = bit == STILL_BIT;
	int first = still ? BMI270_NOMO1_REG : BMI270_ANYMO1_REG;
	int second = still ? BMI270_NOMO2_REG : BMI270_ANYMO2_REG;
	u16 orig;
	int ret;

	guard(mutex)(&d->mutex);
	if (!bit || d->events_stopped)
		return -EINVAL;
	next = enable ? d->motion_mask | bit : d->motion_mask & ~bit;
	if (next == d->motion_mask)
		return 0;
	if (!d->motion_mask) {
		ret = regmap_read(d->regmap, BMI270_INT_STATUS_0_REG, &status);
		if (ret)
			return ret;
	}
	axes = still ? (enable ? 7 : 0) : next & BMI270_MOTION_XYZ_MSK;
	ret = bmi270_read_feature_reg(d, first, &orig);
	if (ret)
		return ret;
	if (enable) {
		int scale, uscale;
		u16 threshold;
		u64 raw;

		ret = bmi270_get_scale(d, IIO_ACCEL, &scale, &uscale);
		if (ret)
			return ret;
		ret = bmi270_read_feature_reg(d, second, &threshold);
		if (ret)
			return ret;
		raw = FIELD_GET(BMI270_FEAT_MOTION_THRESHOLD_MSK, threshold);
		d->motion_threshold[still] = DIV_ROUND_CLOSEST_ULL(
			raw * BMI270_G_MICRO_M_S_2, BMI270_MOTION_THRES_FULL_SCALE * uscale);
		d->motion_period[still] = FIELD_GET(BMI270_FEAT_MOTION_DURATION_MSK,
						   orig) * (NSEC_PER_SEC / BMI270_MOTION_DURAT_SCALE);
	}
	ret = bmi270_write_feature_reg(d, first,
			(orig & ~BMI270_FEAT_MOTION_XYZ_EN_MSK) |
			FIELD_PREP(BMI270_FEAT_MOTION_XYZ_EN_MSK, axes));
	if (ret)
		return ret;
	ret = bmi270_update_feature_reg(d, second, BMI270_FEAT_MOTION_ENABLE_MSK,
					axes ? BMI270_FEAT_MOTION_ENABLE_MSK : 0);
	if (ret) {
		bmi270_write_feature_reg(d, first, orig);
		return ret;
	}
	d->motion_valid = false;
	d->motion_mask = next;
	if (next)
		queue_delayed_work(system_freezable_wq, &d->motion_work, 0);
	else
		cancel_delayed_work(&d->motion_work);
	return 0;
}
