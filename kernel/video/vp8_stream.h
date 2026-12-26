/* SPDX-License-Identifier: GPL-2.0-only */
static bool vp8_selected, vp8_fault, vp8_started, vp8_valid;
static DECLARE_WAIT_QUEUE_HEAD(vp8_readers);
static unsigned long vp8_converting;

static void vp8_finish(void)
{
	vp8_selected = vp8_valid = false;
}

static int vp8_format(unsigned int *w, unsigned int *h, unsigned int *limit)
{
	if (!vp8_stream || vp8_fault)
		return -ENODEV;
	*w = vp8_selected ? width : 320;
	*h = vp8_selected ? height : 240;
	*limit = VP8_FIFO;
	return !vp8_selected;
}

static int vp8_select(unsigned int w, unsigned int h)
{
	if (!vp8_stream || vp8_selected || !vp8_size_ok(w, h))
		return -EINVAL;
	width = w;
	dec_stride = ALIGN(w, 16);
	height = h;
	vp8_selected = true;
	return 0;
}

static void vp8_advance(const struct vp8_pic *f)
{
	/* VP8 copies alternate first and refreshes LAST last. */
	if (f->copy_alt)
		vp8_ref[2] = vp8_ref[f->copy_alt - 1];
	if (f->copy_gold)
		vp8_ref[1] = vp8_ref[f->copy_gold == 1 ? 0 : 2];
	if (f->golden)
		vp8_ref[1] = f->slot;
	if (f->alt)
		vp8_ref[2] = f->slot;
	if (f->last)
		vp8_ref[0] = f->slot;
	memcpy(vp8_lf, f->lf, sizeof(vp8_lf));
	vp8_valid = true;
}

static int vp8_submit(const u8 *src, unsigned int len, bool restart,
		      struct cannon_picture *pic)
{
	struct vp8_pic f = {};
	u8 *snapshot;
	int ret;

	if (!vp8_selected || vp8_fault || !len || len > VP8_FIFO - 1024)
		return -EINVAL;
	snapshot = kvmemdup(src, len, GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	if (restart)
		vp8_valid = false;
	ret = vp8_header(snapshot, len, &f);
	if (ret)
		goto out;
	if (f.inter) {
		if (!vp8_valid) {
			ret = -EINVAL;
			goto out;
		}
		f.slot = ffz(BIT(vp8_ref[0]) | BIT(vp8_ref[1]) | BIT(vp8_ref[2]));
	}
	if (!wait_event_timeout(vp8_readers, f.inter ? !test_bit(f.slot, &vp8_converting) :
				!READ_ONCE(vp8_converting), HZ)) {
		ret = -ETIMEDOUT;
		goto fault;
	}
	if (READ_ONCE(mdp_wedged)) {
		ret = -EIO;
		goto fault;
	}
	if (f.w != width || f.h != height) {
		width = f.w;
		dec_stride = ALIGN(f.w, 16);
		height = f.h;
		vp8_valid = false;
		ret = -EPIPE;
		goto out;
	}
	if (read_core_uv() < DEC_OPP1_MIN_UV) {
		ret = -EAGAIN;
		goto out;
	}
	if (vp8_started) {
		ret = dec_rearm();
		if (ret)
			goto fault;
	}
	vp8_started = true;
	ret = vp8_decode(snapshot, len, &f);
	if (ret)
		goto fault;
	vp8_advance(&f);
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	if (f.show) {
		*pic = (struct cannon_picture) {
			.kind = f.inter ? CANNON_P : CANNON_IDR,
			.slot = f.slot,
		};
		set_bit(f.slot, &vp8_converting);
		ret = width * height * 3 / 2;
	}
	goto out;
fault:
	vp8_fault = true;
out:
	kvfree(snapshot);
	return ret;
}

static void vp8_copy(unsigned int slot, u8 *dst)
{
	u32 plane = dec_stride * ALIGN(height, 32);
	const u8 *bank = mv_cpu + VP8_PIC(slot);

	dma_rmb();
	if (!mdp_unpack(mv_dma + VP8_PIC(slot), VP8_BANK, dec_stride, plane, dst) &&
	    !READ_ONCE(mdp_wedged)) {
		mdp_fallbacks++;
		linearize_plane(dst, bank, height, 32);
		linearize_plane(dst + width * height, bank + plane, height / 2, 16);
	}
	clear_bit_unlock(slot, &vp8_converting);
	wake_up_all(&vp8_readers);
}

const struct cannon_codec_ops cannon_vp8_v1 = {
	.finish = vp8_finish,
	.select_size = vp8_select,
	.format = vp8_format,
	.submit = vp8_submit,
	.copy = vp8_copy,
};
EXPORT_SYMBOL_GPL(cannon_vp8_v1);
