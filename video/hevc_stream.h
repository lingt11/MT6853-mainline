/* SPDX-License-Identifier: GPL-2.0-only */
/* Trusted HEVC Annex B, one complete picture per V4L2 output buffer.
 * An IDR size change requires CAPTURE renegotiation. No AVC broker.
 */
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
	*limit = SZ_64K;
	return !hevc_selected;
}

static int hevc_select(unsigned int w, unsigned int h)
{
	if (!hevc_stream || hevc_selected || w < 320 || w > 1280 || w % 64 ||
	    h < 240 || h > 720 || h % 16)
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

	if (!hevc_selected || hevc_fault || !len || len > SZ_64K - 640)
		return -EINVAL;
	/* Validate an immutable snapshot, including when the input is mmap'ed. */
	snapshot = kmemdup(src, len, GFP_KERNEL);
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
	if (hevc_started) {
		ret = dec_rearm();
		if (ret)
			goto fault;
	}
	hevc_started = true;
	ret = hevc_read_au(&au, &hevc_prev);
	if (ret)
		goto fault;
	if (memchr_inv(mv_cpu + SZ_1M + 3 * HEVC_BANK, 0, SZ_512K) ||
	    memchr_inv(mv_cpu + SZ_64K, 0, SZ_256K - SZ_64K)) {
		ret = -EOVERFLOW;
		goto fault;
	}
	pic->kind = slice.poc ? CANNON_P : CANNON_IDR;
	pic->slot = slice.poc % 3;
	pic->drain_bank = true;
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	ret = width * height * 3 / 2;
	goto out;
fault:
	hevc_fault = true;
out:
	kfree(snapshot);
	return ret;
}

static void hevc_copy(unsigned int slot, u8 *dst)
{
	const u8 *bank = mv_cpu + hevc_pic_offset(slot);

	dma_rmb();
	linearize_plane(dst, bank, height, 32);
	linearize_plane(dst + width * height, bank + width * ALIGN(height, 64),
			height / 2, 16);
}

const struct cannon_codec_ops cannon_hevc_v1 = {
	.finish = hevc_finish,
	.select_size = hevc_select,
	.format = hevc_format,
	.submit = hevc_submit,
	.copy = hevc_copy,
};
EXPORT_SYMBOL_GPL(cannon_hevc_v1);
