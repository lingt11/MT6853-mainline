/* SPDX-License-Identifier: GPL-2.0-only */
#define HD_BYTES (1600U * 720)
#define HD_SLOTS 16
static DEFINE_MUTEX(reader_lock);
static DECLARE_WAIT_QUEUE_HEAD(hd_wait);
static struct file *reader;
static struct cannon_node *source;
static u8 *ring;
static unsigned int produced, consumed;
static bool cancelled, finished;
static int hd_error;

static int queue_hd(const u8 *src, u32 pitch, u32 bytes, u32 rows)
{
	u32 index = produced;
	u8 *dst = ring + (index % HD_SLOTS) * HD_BYTES;

	if (READ_ONCE(cancelled))
		return -ECANCELED;
	if (index - smp_load_acquire(&consumed) >= HD_SLOTS)
		return -ENOBUFS;
	if (pitch != 1600 || bytes != 1600 || rows != 720)
		return -EINVAL;
	cannon_pack10(dst, src, HD_BYTES / 5);
	smp_store_release(&produced, index + 1);
	wake_up_interruptible(&hd_wait);
	return 0;
}

/* Sample green sites after the DMA copy. At 4896 clocks per line,
 * prefer multiples of 10 ms under 50 Hz lighting, up to 30 ms.
 */
static int meter_hd(struct i2c_adapter *ad, u16 addr, u32 frame)
{
	const u8 *p = ring + ((frame - 1) % HD_SLOTS) * HD_BYTES;
	u32 sum = 0, clipped = 0, mean, goal, lines, gain;
	int ret = 0;

	if ((frame - 1) % 6)
		return 0;
	for (u32 y = 0; y < 720; y += 12)
		for (u32 x = 0; x < 1600; x += 20) {
			const u8 *q = p + y * 1600 + x;
			u32 v = (q[0] << 2) | (q[4] & 3);

			sum += v;
			clipped += v > 985;
		}
	mean = sum / 4800;
	if (mean >= 235 && mean <= 330 && clipped < 96)
		return 0;
	goal = line_count * gain_code * 210 / max(8, (int)mean - 64);
	if (clipped >= 96)
		goal = min(goal, line_count * gain_code * 3 / 4);
	goal = clamp(goal, 4U * 32, 2940U * 512);
	lines = min(goal / 32, 2940U);
	if (lines >= 980)
		lines = lines / 980 * 980;
	gain = clamp(DIV_ROUND_CLOSEST(goal, lines), 32U, 512U);
	if (lines == line_count && gain == gain_code)
		return 0;
	if (lines != line_count)
		ret = send_reg(ad, addr, 0x0202, lines, false);
	if (!ret && gain != gain_code)
		ret = send_reg(ad, addr, 0x0204, gain, false);
	if (ret || get_id(ad, addr, 0x0202) != lines || get_id(ad, addr, 0x0204) != gain)
		return -EIO;
	line_count = lines;
	gain_code = gain;
	return 0;
}

static void hd_worker(struct work_struct *work)
{
	struct cannon_node *n = source;

	mutex_lock(&camera_lock);
	if (scene) {
		line_count = v4l2_ctrl_g_ctrl(n->exposure);
		gain_code = v4l2_ctrl_g_ctrl(n->gain);
	}
	hd_error = n->pdev && !quarantined ? take_frame(&n->pdev->dev) : -ENODEV;
	if (scene)
		dev_info(&n->pdev->dev, "HD end exposure=%u gain=%u\n", line_count, gain_code);
	mutex_unlock(&camera_lock);
	smp_store_release(&finished, true);
	wake_up_interruptible(&hd_wait);
}
static DECLARE_WORK(record_work, hd_worker);

static ssize_t read_hd(struct file *file, char __user *data)
{
	struct cannon_node *n = video_drvdata(file);
	ssize_t ret;

	if (mutex_lock_interruptible(&reader_lock))
		return -ERESTARTSYS;
	ret = -ENODEV;
	if (!n->pdev)
		goto out;
	if (!reader) {
		ring = vzalloc(HD_BYTES * HD_SLOTS);
		if (!ring) {
			ret = -ENOMEM;
			goto out;
		}
		reader = file;
		source = n;
		produced = consumed = 0;
		cancelled = finished = false;
		queue_work(system_highpri_wq, &record_work);
	}
	ret = -EBUSY;
	if (reader != file)
		goto out;
	ret = wait_event_interruptible(hd_wait, smp_load_acquire(&finished) ||
				       smp_load_acquire(&produced) != consumed);
	if (ret)
		goto out;
	if (smp_load_acquire(&produced) == consumed) {
		ret = hd_error;
		goto out;
	}
	ret = -EFAULT;
	if (!copy_to_user(data, ring + (consumed % HD_SLOTS) * HD_BYTES, HD_BYTES)) {
		smp_store_release(&consumed, consumed + 1);
		ret = HD_BYTES;
	}
out:
	mutex_unlock(&reader_lock);
	return ret;
}

static void end_hd(void)
{
	WRITE_ONCE(cancelled, true);
	flush_work(&record_work);
	vfree(ring);
	ring = NULL;
	reader = NULL;
	source = NULL;
}

static void shutdown_hd(struct cannon_node *n)
{
	mutex_lock(&reader_lock);
	if (n == source)
		end_hd();
	if (hd_frames)
		n->pdev = NULL;
	mutex_unlock(&reader_lock);
}

static int close_hd(struct file *file)
{
	mutex_lock(&reader_lock);
	if (reader == file)
		end_hd();
	mutex_unlock(&reader_lock);
	return v4l2_fh_release(file);
}
