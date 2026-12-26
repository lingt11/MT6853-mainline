/* SPDX-License-Identifier: GPL-2.0-only */
/* One bounded producer. Never let vpud reference a V4L2 userspace buffer. */
#include "vdec_queue.h"
static unsigned int submitted;
static bool cancelled;
static DEFINE_MUTEX(submit_lock);
static int activated;
static bool lazy_decode, negotiate, selected;
/* Only the privileged launcher itself may enroll before dropping
 * privileges and execing the private decoder. Hold a PID object so
 * neither a fork nor later reuse of the numeric PID grants access.
 */
static struct pid *decoder_client;

/* The desktop broker grants one UID a single fixed-format session.
 * The independent, bounded service still uses PID enrollment. */
static unsigned int native_uid, native_width, native_height;
module_param(native_uid, uint, 0400);
module_param(native_width, uint, 0400);
module_param(native_height, uint, 0400);
module_param(cancelled, bool, 0400);

static void cancel_decode(void)
{
	WRITE_ONCE(cancelled, true);
	wake_up_all(&queue);
}

static int enroll_decoder(const char *val, const struct kernel_param *kp)
{
	if (!capable(CAP_SYS_ADMIN) || !sysfs_streq(val, "self"))
		return -EPERM;
	guard(mutex)(&submit_lock);
	if (native_uid || !negotiate || !lazy_decode || !m2m_decode || frames != 300 ||
	    selected || decoder_client)
		return -EBUSY;
	decoder_client = get_task_pid(current, PIDTYPE_TGID);
	return 0;
}

static const struct kernel_param_ops enroll_ops = {
	.set = enroll_decoder,
};
module_param_cb(decoder_client, &enroll_ops, NULL, 0200);

static bool client_closed;
module_param(client_closed, bool, 0400);

/* The initial capability probe has not committed an OUTPUT format.
 * Only a configured, explicitly bounded job owns the service lifetime.
 */
static void finish_decode(void)
{
	if (m2m_decode && (native_uid || (frames && selected)))
		WRITE_ONCE(client_closed, true);
}
module_param(negotiate, bool, 0400);
module_param(selected, bool, 0400);

/* Fix geometry exactly once per VCU session, before either queue
 * can allocate buffers. TRY_FMT never reaches this function.
 */
static int select_size(unsigned int w, unsigned int h)
{
	int ret;

	guard(mutex)(&submit_lock);
	if (!negotiate || selected || activated)
		return -EBUSY;
	if (native_uid && (w != native_width || h != native_height))
		return -EPERM;
	if (!cannon_size_ok(w, h) || (!native_uid && !cannon_preset(w, h)) ||
	    (uhd_clock && w * h <= 1920U * 1080))
		return -EINVAL;
	height = h;
	if (cannon_preset(w, h)) {
		ret = select_profile();
		if (ret)
			return ret;
	} else {
		width = w;
	}
	select_decode_profile();
	selected = true;
	return 0;
}
module_param(lazy_decode, bool, 0400);
module_param(activated, int, 0400);

/* Called under submit_lock, after the first accepted slice header.
 * Never retry in a partially initialized DMA pool.
 */
static int activate_decoder(void)
{
	int ret;

	if (!lazy_decode || activated > 0)
		return 0;
	if (activated < 0)
		return activated;
	if (stock_clock)
		vcore_uv = read_core_uv();
	ret = dec_setup();
	if (!ret)
		ret = reserve_decode_banks();
	if (!ret && mdp)
		mdp_open();
	smp_store_release(&activated, ret ?: 1);
	return ret;
}

static bool access_unit_ready(void)
{
	return !m2m_decode ||
	       (!READ_ONCE(cancelled) &&
		smp_load_acquire(&submitted) > READ_ONCE(delivered));
}

int cannon_vdec_format(unsigned int *w, unsigned int *h, unsigned int *limit)
{
	guard(mutex)(&submit_lock);
	if (native_uid) {
		if (!uid_eq(current_euid(), KUIDT_INIT(native_uid)) ||
		    !negotiate || !lazy_decode || !inter || !frames)
			return -EPERM;
	} else if (!capable(CAP_SYS_ADMIN)) {
		struct pid *caller = get_task_pid(current, PIDTYPE_TGID);
		bool allowed = caller && caller == decoder_client &&
			       task_no_new_privs(current) &&
			       !uid_eq(current_euid(), GLOBAL_ROOT_UID);

		put_pid(caller);
		if (!allowed)
			return -EPERM;
	}
	if (!m2m_decode || !live || READ_ONCE(client_closed) || READ_ONCE(cancelled))
		return -ENODEV;
	*w = width;
	*h = height;
	*limit = dec_block;
	return negotiate && !selected;
}

static void linearize_plane(u8 *dst, const u8 *src, unsigned int rows,
			    unsigned int tile)
{
	unsigned int x, y, r;

	/* Read MT21 in memory order. Skip right and bottom padding. */
	for (y = 0; y < rows; y += tile) {
		unsigned int lines = min(tile, rows - y);

		for (x = 0; x < dec_stride; x += 16) {
			if (x < width) {
				unsigned int bytes = min(16U, width - x);

				for (r = 0; r < lines; r++)
					memcpy(dst + (y + r) * width + x,
					       src + r * 16, bytes);
			}
			src += tile * 16;
		}
	}
}

int cannon_vdec_submit(const u8 *access_unit, unsigned int len, bool restart,
		       struct cannon_picture *pic)
{
	static const u8 aud[] = { 0, 0, 0, 1, 9, 0x10 };
	unsigned int n;
	long done;
	int ret;

	guard(mutex)(&submit_lock);
	if (!m2m_decode || (negotiate && !selected) || READ_ONCE(cancelled) ||
	    READ_ONCE(mdp_wedged))
		return -EIO;
	n = READ_ONCE(delivered);
	if (n >= decode_limit())
		return -ENOSPC;
	*pic = (struct cannon_picture){ .slot = n % ARRAY_SIZE(copies) };
	if (inter) {
		int bytes;

		/* A new stream must never inherit a previous client's DPB. */
		if (restart)
			dpb = (struct ip_order){ .future = dpb.future };
		bytes = stage_ip(input_frames + 4, access_unit, len, pic);

		if (bytes < 0) {
			if (native_uid)
				cancel_decode();
			dpb = (struct ip_order){ .future = dpb.future };
			return bytes;
		}
		len = bytes;
		job = *pic;
	} else {
		unsigned int hdr = prepared.header_size;

		if (len >= sizeof(aud) &&
		    !memcmp(access_unit, aud, sizeof(aud))) {
			len -= sizeof(aud);
			access_unit += sizeof(aud);
		}
		if (!len || len > dec_block - 256)
			return -EINVAL;
		/* h264_mp4toannexb can use a three-byte IDR start code
		 * after the parameter sets. Normalize that boundary only.
		 * validate_idr still checks the exact SPS/PPS and slice.
		 */
		if (len > hdr + 4 &&
		    get_unaligned_be32(access_unit + hdr) == 0x00000165) {
			if (len == dec_block - 256)
				return -EINVAL;
			memcpy(input_frames + 4, access_unit, hdr);
			input_frames[4 + hdr] = 0;
			memcpy(input_frames + 5 + hdr, access_unit + hdr,
			       len - hdr);
			len++;
		} else {
			memcpy(input_frames + 4, access_unit, len);
		}
		if (validate_idr(input_frames + 4, len))
			return -EINVAL;
	}
	ret = activate_decoder();
	if (ret) {
		cancel_decode();
		return ret;
	}
	put_unaligned_le32(len, input_frames);
	smp_store_release(&submitted, n + 1);
	wake_up_interruptible(&queue);
	done = wait_event_timeout(queue,
				  smp_load_acquire(&delivered) == n + 1 ||
					  READ_ONCE(cancelled),
				  msecs_to_jiffies(2000));
	if (!done || READ_ONCE(cancelled)) {
		cancel_decode();
		return done ? -EIO : -ETIMEDOUT;
	}

	if (inter)
		dpb = after;
	return width * height * 3 / 2;
}

/* The frontend keeps at most one copy pending across a submit. Even
 * while it is running, the hardware can only write the following bank.
 */
void cannon_vdec_copy(unsigned int slot, u8 *nv12)
{
	const u8 *bank;

	if (WARN_ON_ONCE(!m2m_decode || !raw_out || slot >= ARRAY_SIZE(copies) ||
			 (slot + 1) * dec_bank > raw_out->bytes || MT21_FRAME > dec_bank))
		return;
	bank = raw_out->cpu + slot * dec_bank;
	dma_rmb();
	if (mdp_unpack(raw_out->addr + slot * dec_bank, dec_bank, dec_stride, dec_y, nv12))
		return;
	if (READ_ONCE(mdp_wedged)) {
		cancel_decode();
		return;
	}
	mdp_fallbacks++;
	linearize_plane(nv12, bank, height, 32);
	linearize_plane(nv12 + width * height, bank + dec_y, height / 2, 16);
}

const struct cannon_codec_ops cannon_codec_v6 = {
	.finish = finish_decode,
	.select_size = select_size,
	.claim = cannon_venc_claim,
	.format = cannon_vdec_format,
	.submit = cannon_vdec_submit,
	.copy = cannon_vdec_copy,
};
EXPORT_SYMBOL_GPL(cannon_codec_v6);
