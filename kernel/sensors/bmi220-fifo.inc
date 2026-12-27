/* SPDX-License-Identifier: GPL-2.0-only */
/* Cannon routes motion interrupts to the SCP. Drain headerless FIFO frames
 * only while the AP has an active IIO buffer.
 */
#include <linux/iio/kfifo_buf.h>
#define FIFO_BYTES 0x24
#define FIFO_PORT 0x26
#define FIFO_CONFIG1 0x49
#define FIFO_ACCEL BIT(6)
#define FIFO_GYRO BIT(7)
#define ACC_AXES GENMASK(BMI270_SCAN_ACCEL_Z, BMI270_SCAN_ACCEL_X)
#define GYR_AXES GENMASK(BMI270_SCAN_GYRO_Z, BMI270_SCAN_GYRO_X)

/* IIO picks the first superset, then demultiplexes individual axes. */
static const unsigned long fifo_masks[] = {
	ACC_AXES, GYR_AXES, ACC_AXES | GYR_AXES, 0
};

static int fifo_flush(struct bmi270_data *d)
{
	int ret = regmap_write(d->regmap, 0x7e, 0xb0);

	usleep_range(2000, 2500);
	return ret;
}

static int gyro_set(struct bmi270_data *d, bool on)
{
	int ret = regmap_update_bits(d->regmap, BMI270_PWR_CTRL_REG,
				     BMI270_PWR_CTRL_GYR_EN_MSK,
				     on ? BMI270_PWR_CTRL_GYR_EN_MSK : 0);

	if (!ret && on)
		msleep(85);
	return ret;
}

static void fifo_drain(struct work_struct *work)
{
	struct bmi270_data *d = container_of(to_delayed_work(work),
					    struct bmi270_data, drain);
	struct iio_dev *indio = dev_get_drvdata(d->dev);
	__le16 raw[6], length;
	s64 now, ts;
	unsigned int bytes = *indio->active_scan_mask == (ACC_AXES | GYR_AXES) ?
			     sizeof(raw) : sizeof(raw) / 2;
	unsigned int n;

	guard(mutex)(&d->mutex);
	if (regmap_bulk_read(d->regmap, FIFO_BYTES, &length, sizeof(length)))
		goto again;
	now = iio_get_time_ns(indio);
	n = (le16_to_cpu(length) & 0x3fff) / bytes;
	if (n * bytes > 960)
		goto discard;
	while (n) {
		if (regmap_noinc_read(d->regmap, FIFO_PORT, raw, bytes))
			goto discard;
		if (bytes == sizeof(raw)) {
			/* Hardware pairs are gyro first, IIO pairs accel first. */
			memcpy(d->buffer.channels, raw + 3, 6);
			memcpy(d->buffer.channels + 3, raw, 6);
		} else {
			memcpy(d->buffer.channels, raw, bytes);
		}
		ts = now - (s64)--n * d->period_ns;
		ts = max(ts, d->last_ns + 1);
		d->last_ns = ts;
		iio_push_to_buffers_with_ts(indio, &d->buffer, sizeof(d->buffer), ts);
	}
	goto again;
discard:
	fifo_flush(d);
again:
	schedule_delayed_work(&d->drain, d->interval);
}

static int fifo_start(struct iio_dev *indio)
{
	struct bmi270_data *d = iio_priv(indio);
	bool accel = *indio->active_scan_mask & ACC_AXES;
	bool gyro = *indio->active_scan_mask & GYR_AXES;
	unsigned int rate = 0, reg, config = 0;
	int ret;

	guard(mutex)(&d->mutex);
	if (accel) {
		ret = regmap_read(d->regmap, BMI270_ACC_CONF_REG, &reg);
		if (ret)
			return ret;
		rate = FIELD_GET(BMI270_ACC_CONF_ODR_MSK, reg);
		if (!rate || rate > 12)
			return -EINVAL;
		config |= FIFO_ACCEL;
	}
	if (gyro) {
		ret = regmap_read(d->regmap, BMI270_GYR_CONF_REG, &reg);
		if (ret)
			return ret;
		reg = FIELD_GET(BMI270_GYR_CONF_ODR_MSK, reg);
		if (reg < 6 || reg > 13 || (accel && reg != rate))
			return -EINVAL;
		rate = reg;
		config |= FIFO_GYRO;
	}
	if (!rate)
		return -EINVAL;
	/* ODR code 1 is 0.78125 Hz, each successive code doubles it. */
	d->period_ns = 1280000000U >> (rate - 1);
	d->interval = msecs_to_jiffies(min_t(u64, 80,
				(u64)d->period_ns * 16 / NSEC_PER_MSEC));
	d->last_ns = 0;
	memset(&d->buffer, 0, sizeof(d->buffer));
	ret = gyro_set(d, gyro);
	if (!ret)
		ret = regmap_write(d->regmap, FIFO_CONFIG1, config);
	if (!ret)
		ret = fifo_flush(d);
	if (ret) {
		regmap_write(d->regmap, FIFO_CONFIG1, BIT(4));
		gyro_set(d, false);
		return ret;
	}
	schedule_delayed_work(&d->drain, d->interval);
	return 0;
}

static int fifo_stop(struct iio_dev *indio)
{
	struct bmi270_data *d = iio_priv(indio);
	int ret;

	cancel_delayed_work_sync(&d->drain);
	guard(mutex)(&d->mutex);
	ret = regmap_write(d->regmap, FIFO_CONFIG1, BIT(4));
	return gyro_set(d, false) ?: ret;
}

static const struct iio_buffer_setup_ops fifo_ops = {
	.postenable = fifo_start,
	.predisable = fifo_stop,
};
