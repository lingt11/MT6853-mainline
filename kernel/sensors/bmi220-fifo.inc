/* SPDX-License-Identifier: GPL-2.0-only */
/* Cannon routes motion interrupts to the SCP. Drain complete headerless
 * gyro + accel pairs only while the AP has an active IIO buffer.
 */
#include <linux/iio/kfifo_buf.h>
#define FIFO_BYTES 0x24
#define FIFO_PORT 0x26
#define FIFO_CONFIG1 0x49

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
	unsigned int n;

	guard(mutex)(&d->mutex);
	if (regmap_bulk_read(d->regmap, FIFO_BYTES, &length, sizeof(length)))
		goto again;
	now = iio_get_time_ns(indio);
	n = (le16_to_cpu(length) & 0x3fff) / sizeof(raw);
	if (n > 80)
		goto discard;
	while (n) {
		if (regmap_noinc_read(d->regmap, FIFO_PORT, raw, sizeof(raw)))
			goto discard;
		memcpy(d->buffer.channels, raw + 3, 6);
		memcpy(d->buffer.channels + 3, raw, 6);
		ts = now - (s64)--n * d->period_ns;
		ts = max(ts, d->last_ns + 1);
		d->last_ns = ts;
		iio_push_to_buffers_with_timestamp(indio, &d->buffer, ts);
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
	unsigned int a, g;
	int ret;

	guard(mutex)(&d->mutex);
	ret = regmap_read(d->regmap, BMI270_ACC_CONF_REG, &a);
	if (ret)
		return ret;
	ret = regmap_read(d->regmap, BMI270_GYR_CONF_REG, &g);
	if (ret)
		return ret;
	a &= 15;
	if (a != (g & 15) || a < 6 || a > 12)
		return -EINVAL;
	d->period_ns = 40000000U >> (a - 6);
	d->interval = msecs_to_jiffies(min(80U, d->period_ns * 16 / 1000000));
	d->last_ns = 0;
	ret = gyro_set(d, true);
	if (!ret)
		ret = regmap_write(d->regmap, FIFO_CONFIG1, BIT(7) | BIT(6));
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
