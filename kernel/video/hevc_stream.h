/* SPDX-License-Identifier: GPL-2.0-only */
/* Trusted HEVC Annex B, one complete picture per V4L2 output buffer.
 * An IDR size change requires CAPTURE renegotiation. No AVC broker.
 */
/* The frontend may prepare the next picture while NV12 conversion runs.
 * Wait for the reader before reusing its slot or changing geometry. */
static DECLARE_WAIT_QUEUE_HEAD(hevc_readers);
static unsigned long hevc_converting;
static struct cannon_slice hevc_prev;
static bool hevc_selected, hevc_fault, hevc_started;

static void hevc_finish(void)
{
	hevc_selected = false;
	hevc_prev = (struct cannon_slice){};
}

static int hevc_format(unsigned int *w, unsigned int *h, unsigned int *limit)
{
	if (!hevc_stream || hevc_fault)
		return -ENODEV;
	*w = hevc_selected ? width : 320;
	*h = hevc_selected ? height : 240;
	*limit = HEVC_FIFO;
	return !hevc_selected;
}

static int hevc_select(unsigned int w, unsigned int h)
{
	if (!hevc_stream || hevc_selected || w < 320 || w > 3840 || w % 64 ||
	    h < 240 || h > 2160 || h % 8)
		return -EINVAL;
	width = dec_stride = w;
	height = h;
	hevc_selected = true;
	return 0;
}

static int hevc_submit(const u8 *src, unsigned int len, bool restart,
		       struct cannon_picture *pic)
{
	struct cannon_hevc_au au = { .size = len };
	const u8 *snapshot;
	struct cannon_slice slice = {};
	int ret;

	if (!hevc_selected || hevc_fault || !len || len > HEVC_FIFO - 640)
		return -EINVAL;
	/* Validate an immutable snapshot, including when the input is mmap'ed. */
	snapshot = kvmemdup(src, len, GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	au.data = snapshot;
	/* MPEG-TS commonly prepends a seven-byte access unit delimiter. */
	if (len >= 7 && !memcmp(snapshot, "\0\0\0\1\x46\1", 6) &&
	    (snapshot[6] & 31) == 16) {
		au.data += 7;
		au.size -= 7;
	}
	if (restart)
		hevc_prev = (struct cannon_slice){};
	ret = parse_hevc_au(&au, &slice, &hevc_prev);
	if (ret)
		goto out;
	if (!wait_event_timeout(hevc_readers,
				slice.poc ? !test_bit(slice.slot, &hevc_converting) :
					    !READ_ONCE(hevc_converting), HZ)) {
		ret = -ETIMEDOUT;
		goto fault;
	}
	if (READ_ONCE(mdp_wedged)) {
		ret = -EIO;
		goto fault;
	}
	if (slice.w != width || slice.h != height) {
		if (slice.poc || slice.w < 320 || slice.h < 240) {
			ret = -EINVAL;
			goto out;
		}
		width = dec_stride = slice.w;
		height = slice.h;
		hevc_prev = (struct cannon_slice){};
		ret = -EPIPE;
		goto out;
	}
	if (read_core_uv() < DEC_OPP1_MIN_UV) {
		ret = -EAGAIN;
		goto out;
	}
	if (hevc_started || (hevc_fast && width * height > 1920U * 1080)) {
		ret = dec_rearm_mode(true);
		if (ret)
			goto fault;
	}
	hevc_started = true;
	ret = hevc_read_au(&au, &hevc_prev, &slice);
	if (ret)
		goto fault;
	if (hevc_guard_changed()) {
		ret = -EOVERFLOW;
		goto fault;
	}
	pic->kind = slice.is_b ? CANNON_B : slice.poc ? CANNON_P : CANNON_IDR;
	pic->delay = slice.is_b ? 0 : slice.pending;
	pic->release = slice.is_b && !slice.pending;
	pic->slot = slice.slot;
	pic->drain_bank = false;
	set_bit(slice.slot, &hevc_converting);
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	ret = width * height * 3 / 2;
	goto out;
fault:
	hevc_fault = true;
out:
	kvfree(snapshot);
	return ret;
}

/* Split at MM21 tile-row boundaries. Keep each 16-byte load contiguous
 * and constant-sized, including at the right edge (width is CTU aligned).
 * Capture stays owned until every strip is complete.
 */
struct hevc_strip {
	struct work_struct work;
	const u8 *bank;
	u8 *dst;
	u32 first, last;
};

static void hevc_unpack(struct work_struct *work)
{
	struct hevc_strip *strip = container_of(work, struct hevc_strip, work);
	u32 w = width, rows = height, y, x, r;
	const u8 *uv = strip->bank + w * ALIGN(rows, 64);

	for (y = strip->first; y < strip->last; y += 32) {
		u32 lines = min(32U, rows - y);
		const u8 *src = strip->bank + y * w;
		u8 *dst = strip->dst + y * w;

		for (x = 0; x < w; x += 16, src += 512)
			for (r = 0; r < lines; r++)
				memcpy(dst + r * w + x, src + r * 16, 16);
		src = uv + y / 2 * w;
		dst = strip->dst + (rows + y / 2) * w;
		for (x = 0; x < w; x += 16, src += 256)
			for (r = 0; r < lines / 2; r++)
				memcpy(dst + r * w + x, src + r * 16, 16);
	}
}

static void hevc_copy(unsigned int slot, u8 *dst)
{
	struct hevc_strip strip[4];
	u32 tiles = DIV_ROUND_UP(height, 32);
	u32 count = width >= 960 ? ARRAY_SIZE(strip) : 1;
	u32 i;

	if (WARN_ON_ONCE(slot >= 5 || hevc_pic_offset(slot) > HEVC_END - hevc_bank_size()))
		goto done;
	dma_rmb();
	if (mdp_unpack(mv_dma + hevc_pic_offset(slot), hevc_bank_size(), width,
		       width * ALIGN(height, 64), dst) || READ_ONCE(mdp_wedged))
		goto done;
	mdp_fallbacks++;
	for (i = 0; i < count; i++) {
		strip[i].bank = mv_cpu + hevc_pic_offset(slot);
		strip[i].dst = dst;
		strip[i].first = (tiles * i / count) * 32;
		strip[i].last = (tiles * (i + 1) / count) * 32;
		INIT_WORK_ONSTACK(&strip[i].work, hevc_unpack);
		if (i + 1 < count)
			queue_work(system_unbound_wq, &strip[i].work);
		else
			hevc_unpack(&strip[i].work);
	}
	for (i = 0; i < count; i++) {
		if (i + 1 < count)
			flush_work(&strip[i].work);
		destroy_work_on_stack(&strip[i].work);
	}
done:
	clear_bit_unlock(slot, &hevc_converting);
	wake_up_all(&hevc_readers);
}

const struct cannon_codec_ops cannon_hevc_v1 = {
	.finish = hevc_finish,
	.select_size = hevc_select,
	.format = hevc_format,
	.submit = hevc_submit,
	.copy = hevc_copy,
};
EXPORT_SYMBOL_GPL(cannon_hevc_v1);
