/* SPDX-License-Identifier: GPL-2.0-only */
static void mpg_finish(void)
{
	mpg_selected = mpg_valid = false;
}

static int mpg_format(unsigned int *w, unsigned int *h, unsigned int *limit)
{
	if (!mpeg_stream || mpg_fault)
		return -ENODEV;
	*w = mpg_selected ? width : mpeg_stream == 263 ? 176 : 320;
	*h = mpg_selected ? height : mpeg_stream == 263 ? 144 : 240;
	*limit = MPG_FIFO;
	return !mpg_selected;
}

static int mpg_select(unsigned int w, unsigned int h)
{
	if (mpg_selected || !mpeg_size_ok(mpeg_stream, w, h))
		return -EINVAL;
	width = dec_stride = w;
	height = h;
	dec_y = w * ALIGN(h, 32);
	mpg_selected = true;
	return 0;
}

static int mpg_submit(const u8 *src, unsigned int len, bool restart,
		      struct cannon_picture *pic)
{
	struct mpg_frame f = {};
	u8 *snapshot;
	int ret;

	if (!mpg_selected || mpg_fault || len < 12 || len > MPG_FIFO - 1024)
		return -EINVAL;
	snapshot = kvmemdup(src, len, GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	if (restart)
		mpg_valid = false;
	ret = mpeg_stream == 2 ? mpg2_header(snapshot, len, &f) :
				mpg4_header(snapshot, len, &f);
	if (ret || (f.pred && !mpg_valid)) {
		ret = ret ?: -EINVAL;
		goto out;
	}
	f.slot = f.pred ? !mpg_last : 0;
	if (!wait_event_timeout(mpg_wait, !test_bit(f.slot, &mpg_converting), HZ)) {
		ret = -ETIMEDOUT;
		goto out;
	}
	if (READ_ONCE(mdp_wedged)) {
		ret = -EIO;
		goto fault;
	}
	if (read_core_uv() < DEC_OPP1_MIN_UV) {
		ret = -EAGAIN;
		goto out;
	}
	if (mpg_started) {
		ret = dec_rearm();
		if (ret)
			goto fault;
	}
	mpg_started = true;
	ret = mpg_decode(snapshot, len, &f);
	if (ret)
		goto fault;
	mpg_last = f.slot;
	mpg_rate = f.rate;
	mpg_valid = true;
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	*pic = (struct cannon_picture) {
		.kind = f.pred ? CANNON_P : CANNON_IDR,
		.slot = f.slot,
	};
	set_bit(f.slot, &mpg_converting);
	ret = width * height * 3 / 2;
	goto out;
fault:
	mpg_fault = true;
out:
	if (ret < 0)
		mpg_valid = false;
	kvfree(snapshot);
	return ret;
}

static void mpg_copy(unsigned int slot, u8 *dst)
{
	const u8 *bank = mv_cpu + MPG_OUT(slot);

	dma_rmb();
	if (!mdp_unpack(mv_dma + MPG_OUT(slot), SZ_4M, width, dec_y, dst) &&
	    !READ_ONCE(mdp_wedged)) {
		mdp_fallbacks++;
		linearize_plane(dst, bank, height, 32);
		linearize_plane(dst + width * height, bank + dec_y, height / 2, 16);
	}
	clear_bit_unlock(slot, &mpg_converting);
	wake_up_all(&mpg_wait);
}

const struct cannon_codec_ops cannon_mpeg_v1 = {
	.finish = mpg_finish,
	.select_size = mpg_select,
	.format = mpg_format,
	.submit = mpg_submit,
	.copy = mpg_copy,
};
EXPORT_SYMBOL_GPL(cannon_mpeg_v1);
