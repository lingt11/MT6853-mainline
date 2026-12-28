/* SPDX-License-Identifier: GPL-2.0-only */
/* VDEC and VENC share firmware setup but own separate DMA banks. A file may
 * acquire it in S_FMT or REQBUFS and release it from another task.
 * Never hold a task-owned mutex across those calls.
 */
static DEFINE_MUTEX(session_lock);
static const struct cannon_codec_ops *owner;
static bool quarantined;

/* A blocking one-byte read grants exactly one daemon lifetime. POLLHUP
 * tells the supervisor to reap vpud before closing its control file.
 * No user-supplied addresses, firmware parameters or module commands.
 */
static int fw_open(struct inode *inode, struct file *file)
{
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	guard(mutex)(&pool_mutex);
	if (fw_online)
		return -EBUSY;
	WRITE_ONCE(fw_online, true);
	wake_up_all(&fw_wait);
	return 0;
}

static ssize_t fw_read(struct file *file, char __user *dst, size_t count, loff_t *pos)
{
	int ret;

	if (file->private_data == &fw_running)
		return -EBUSY;
	if (!count)
		return 0;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	for (;;) {
		ret = wait_event_interruptible(fw_wait,
				READ_ONCE(fw_pending) && !READ_ONCE(fw_running) &&
				!READ_ONCE(fw_done));
		if (ret)
			return ret;
		mutex_lock(&pool_mutex);
		if (fw_pending && !fw_running && !fw_done)
			break;
		mutex_unlock(&pool_mutex);
	}
	file->private_data = &fw_running;
	WRITE_ONCE(fw_running, true);
	mutex_unlock(&pool_mutex);
	return put_user(decode ? 'D' : 'E', dst) ? -EFAULT : 1;
}

static __poll_t fw_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &fw_wait, wait);
	if (file->private_data != &fw_running)
		return READ_ONCE(fw_pending) && !READ_ONCE(fw_running) &&
		       !READ_ONCE(fw_done) ? EPOLLIN : 0;
	return !READ_ONCE(fw_pending) || READ_ONCE(cancelled) ||
	       (!decode && READ_ONCE(captured)) ? EPOLLHUP : 0;
}

static int fw_release(struct inode *inode, struct file *file)
{
	guard(mutex)(&pool_mutex);
	WRITE_ONCE(fw_online, false);
	if (file->private_data == &fw_running) {
		if (decode && fw_pending)
			cancel_decode();
		WRITE_ONCE(fw_pending, false);
		WRITE_ONCE(fw_done, true);
		WRITE_ONCE(fw_running, false);
		check_last_user();
		wake_up_all(&fw_wait);
	}
	return 0;
}

static const struct file_operations fw_ops = {
	.owner = THIS_MODULE, .open = fw_open, .read = fw_read,
	.poll = fw_poll, .release = fw_release,
};
static struct miscdevice supervisor = {
	.minor = MISC_DYNAMIC_MINOR, .name = "cannon-vpud", .fops = &fw_ops, .mode = 0600,
};

int cannon_vcu_register(void)
{
	int ret = misc_register(&vcu);

	if (!ret) {
		ret = misc_register(&supervisor);
		if (ret)
			misc_deregister(&vcu);
	}
	return ret;
}

void cannon_vcu_unregister(void)
{
	cancel_work_sync(&drain_work);
	misc_deregister(&supervisor);
	misc_deregister(&vcu);
}

/* Reset per-stream state only after DMA drain and the last daemon mmap.
 * The clocks, wait queues, mutexes and immutable templates outlive a job.
 */
static void reset_stream(void)
{
	fw_done = false;
	width = 320;
	height = 240;
	dec_stride = 320;
	rate = 1000000;
	y_alloc = uv_alloc = SZ_128K;
	bs_alloc = SZ_1M;
	pool_limit = SZ_32M;
	dec_y = 320 * 256;
	dec_block = mv_size = SZ_64K;
	dec_bank = SZ_256K;
	stock_clock = uhd_clock = dec_suspended = false;
	required_uv = DEC_OPP1_MIN_UV;
	requested_hz = DEC_OPP1_HZ;
	vcore_uv = dec_rate = 0;
	dec_larb = NULL;
	dec_smi = dec_misc = mv_reg = mc_regs = NULL;
	mv_cpu = NULL;
	mv_dma = active_mv = 0;
	mapped = false;
	dec_stream_ready = selected = cancelled = setup_valid = false;
	activated = submitted = delivered = completed = mv_ok = 0;
	daemon_base = vsi_offset = 0;
	dec_alloc_us = dec_start_ns = dec_elapsed_us = wait_us = 0;
	dec_len = second_ref_ok = third_ref_ok = b_second_ok = 0;
	claimed = NULL;
	frame_bs = frame_y = frame_uv = bs_in = raw_out = NULL;
	prepared = (struct cannon_workspace){};
	dpb = (struct ip_order){ .future = 1 };
	after = (struct ip_order){};
	job = (struct cannon_picture){};
	ip_cfg = (struct ip_config){};
	ip_param_len = 0;
	memset(ip_params, 0, sizeof(ip_params));
	configured = captured = parsed = ready = answered = closed = 0;
	atomic_set(&sent[0], 0);
	atomic_set(&sent[1], 0);
	instance[0] = instance[1] = 0;
	mdp_frames = mdp_fallbacks = 0;
	mdp_us = mdp_map_us = 0;
	hevc_started = hevc_selected = hevc_fault = false;
	vp8_started = vp8_selected = vp8_fault = vp8_valid = false;
	vp9_started = vp9_selected = vp9_fault = false;
	mpg_started = mpg_selected = mpg_fault = mpg_valid = false;
	mpg_last = mpg_rate = 0;
	memset(vp8_ref, 0, sizeof(vp8_ref));
	memset(vp8_lf, 0, sizeof(vp8_lf));
	memset(&vp8_ctx, 0, sizeof(vp8_ctx));
	memset(vp9_map, 0, sizeof(vp9_map));
}

static int vld_open(unsigned int bytes)
{
	int ret;

	vcore_uv = read_core_uv();
	if (vcore_uv < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	ret = pool_open();
	if (ret)
		return ret;
	mv_size = bytes;
	ret = dec_setup();
	if (!ret && mdp)
		mdp_open();
	return ret;
}

static int firmware_open(unsigned int w, unsigned int h)
{
	long done;
	int ret;

	shared = vmalloc_user(SHARED_SIZE);
	shadow = vmalloc_user(decode ? SZ_256K : 3 * PAGE_SIZE);
	if (!shared || !shadow)
		return -ENOMEM;
	ret = pool_open();
	if (ret)
		return ret;
	if (decode) {
		native_width = w;
		native_height = h;
		stock_clock = uhd_clock = w * h > 1920U * 1080;
		input_frames = vzalloc(SZ_1M);
		/* First accepted access unit wakes vpud, not format discovery. */
		return input_frames ? 0 : -ENOMEM;
	}
	height = h;
	ret = select_profile();
	if (ret || width != w)
		return -EINVAL;
	ret = start_firmware();
	if (ret)
		return ret;
	done = wait_event_killable_timeout(fw_wait, READ_ONCE(fw_done) &&
					   !READ_ONCE(users), msecs_to_jiffies(8000));
	if (done <= 0)
		return done ?: -ETIMEDOUT;
	return setup_valid && configured == 1 ? 0 : -EIO;
}

extern void cannon_ddr_codec(bool encode, u32 width, u32 height);
extern int cannon_ddr_video(bool active);
static int (*ddr_vote)(bool);

static bool finish_session(void)
{
	lockdep_assert_held(&session_lock);
	if (quarantined || hevc_converting || vp8_converting || vp9_converting ||
	    mpg_converting)
		return false;
	scoped_guard(mutex, &mdp_engine) {
		if (mdp_wedged || quarantined)
			return false;
		mdp_report();
	}
	if (!dec_shutdown())
		return false;
	pool_close();
	vfree(input_frames);
	vfree(shadow);
	vfree(shared);
	input_frames = shared = shadow = NULL;
	owner = NULL;
	if (ddr_vote) {
		ddr_vote(false);
		symbol_put(cannon_ddr_video);
		ddr_vote = NULL;
	}
	return true;
}

static void finish_late_release(struct work_struct *work)
{
	mutex_lock(&session_lock);
	mutex_lock(&pool_mutex);
	if (WARN_ON(!drain_pending || fw_pending || fw_running || users)) {
		mutex_unlock(&pool_mutex);
		mutex_unlock(&session_lock);
		return;
	}
	WRITE_ONCE(drain_pending, false);
	mutex_unlock(&pool_mutex);
	if (!finish_session()) {
		quarantined = true;
		pr_err("cannon-video: DMA not idle after delayed close, retaining mappings\n");
		mutex_unlock(&session_lock);
		return;
	}
	WRITE_ONCE(late_releases, late_releases + 1);
	mutex_unlock(&session_lock);
	module_put(THIS_MODULE);
}

static void release_session(void)
{
	lockdep_assert_held(&session_lock);
	mutex_lock(&pool_mutex);
	WRITE_ONCE(fw_pending, false);
	mutex_unlock(&pool_mutex);
	wake_up_all(&fw_wait);
	if (!wait_event_timeout(fw_wait, !READ_ONCE(fw_running) &&
				!READ_ONCE(users), msecs_to_jiffies(4000))) {
		/* Recheck under the same lock as the final two file releases.
		 * Keep the old session pinned until both have closed. Never
		 * retry a hardware quarantine or reset shared DMA here.
		 */
		scoped_guard(mutex, &pool_mutex) {
			if (fw_running || users) {
				__module_get(THIS_MODULE);
				WRITE_ONCE(drain_pending, true);
				pr_warn("cannon-video: waiting for last firmware mapping\n");
				return;
			}
		}
	}
	if (finish_session())
		return;
	quarantined = true;
	__module_get(THIS_MODULE);
	pr_err("cannon-video: retaining unsafe DMA mappings until reboot\n");
}

/* After the setup daemon exits, VENC only needs the register template
 * copied by the frontend and its DMA slots. Transfer the allocation records
 * and device reference intact before reusing firmware state for decoding.
 * The shared AVC ops pointer alone cannot identify which fd is closing.
 */
static struct {
	struct device *dev;
	struct slot bank[ARRAY_SIZE(slots)];
	unsigned int count;
	bool ready;
} venc_dma;

#include "venc_cache.h"

void cannon_venc_ready(void)
{
	guard(mutex)(&session_lock);
	if (!venc_dma.dev)
		save_venc_template();
	venc_dma.ready = true;
}

static int separate_venc(void)
{
	lockdep_assert_held(&session_lock);
	if (!venc_dma.ready || venc_dma.dev || !pool_dev || !used)
		return -EBUSY;
	{
		guard(mutex)(&pool_mutex);
		if (!claimed || users || fw_running || fw_pending)
			return -EBUSY;
		venc_dma.dev = pool_dev;
		venc_dma.count = used;
		memcpy(venc_dma.bank, slots, sizeof(slots));
		memset(slots, 0, sizeof(slots));
		pool_dev = NULL;
		used = total = 0;
	}
	release_session();
	return quarantined ? -EIO : drain_pending ? -EBUSY : 0;
}

const struct cannon_codec_ops *cannon_session_begin(u32 format, bool encode,
						 unsigned int w, unsigned int h)
{
	int ret;

	if (!mutex_trylock(&session_lock))
		return ERR_PTR(-EBUSY);
	if (drain_pending) {
		ret = -EBUSY;
		goto out;
	}
	if (!encode && owner && configure && !quarantined) {
		ret = separate_venc();
		if (ret)
			goto out;
	}
	if (encode && owner && !configure && !quarantined) {
		ret = independent_open(format == V4L2_PIX_FMT_HEVC, w, h);
		mutex_unlock(&session_lock);
		return ret ? ERR_PTR(ret) : &independent_ops;
	}
	if (owner || quarantined || (encode && venc_dma.dev)) {
		ret = quarantined ? -EIO : -EBUSY;
		goto out;
	}
	if (encode && (!cannon_preset(w, h) ||
	    (format != V4L2_PIX_FMT_H264 && format != V4L2_PIX_FMT_HEVC))) {
		ret = -EINVAL;
		goto out;
	}
	if (!encode)
		prime_venc(w, h);
	if (quarantined || drain_pending) {
		ret = quarantined ? -EIO : -EBUSY;
		goto out;
	}
	cannon_ddr_codec(encode, w, h);
	ddr_vote = symbol_get(cannon_ddr_video);
	if (ddr_vote) {
		ret = ddr_vote(true);
		if (ret) {
			symbol_put(cannon_ddr_video);
			ddr_vote = NULL;
			goto out;
		}
	}
	reset_stream();
	hevc_encode = encode && format == V4L2_PIX_FMT_HEVC;
	hevc_stream = !encode && format == V4L2_PIX_FMT_HEVC;
	vp8_stream = format == V4L2_PIX_FMT_VP8;
	vp9_stream = format == V4L2_PIX_FMT_VP9;
	mpeg_stream = format == V4L2_PIX_FMT_MPEG2 ? 2 :
		      format == V4L2_PIX_FMT_MPEG4 ? 4 :
		      format == V4L2_PIX_FMT_H263 ? 263 : 0;
	decode = !encode && format == V4L2_PIX_FMT_H264;
	live = m2m_decode = inter = lazy_decode = negotiate = decode;
	frames = decode ? 432000 : 0;
	init_h264 = trace_frame = encode || decode;
	configure = encode;
	if (encode || decode) {
		owner = hevc_encode ? &cannon_henc_v1 : &cannon_codec_v6;
		ret = firmware_open(w, h);
	} else if (hevc_stream) {
		owner = &cannon_hevc_v1;
		ret = vld_open(HEVC_POOL);
	} else if (vp8_stream) {
		owner = &cannon_vp8_v1;
		ret = vld_open(VP8_POOL);
	} else if (vp9_stream) {
		owner = &cannon_vp9_v2;
		ret = vld_open(VP9_POOL);
	} else if (mpeg_stream) {
		owner = &cannon_mpeg_v1;
		ret = vld_open(MPG_POOL);
	} else {
		ret = -EINVAL;
	}
	if (ret)
		release_session();
out:
	mutex_unlock(&session_lock);
	return ret ? ERR_PTR(ret) : owner;
}

void cannon_session_end(const struct cannon_codec_ops *ops, bool encode)
{
	guard(mutex)(&session_lock);
	if (quarantined)
		return;
	if (encode) {
		venc_dma.ready = false;
		if (venc_dma.dev) {
			free_venc_bank();
			return;
		}
	}
	if (drain_pending)
		return;
	if (WARN_ON(!owner || ops != owner || configure != encode))
		return;
	if (!configure && ops->finish)
		ops->finish();
	release_session();
}
