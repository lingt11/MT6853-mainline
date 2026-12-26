/* SPDX-License-Identifier: GPL-2.0-only */
static struct vp9_header vp9_prev;
static u8 vp9_map[8];
static bool vp9_selected, vp9_fault, vp9_started;
static DECLARE_WAIT_QUEUE_HEAD(vp9_readers);
static unsigned long vp9_converting;

static void vp9_finish(void)
{
	vp9_selected = false;
	vp9_prev = (struct vp9_header){};
}

static int vp9_format(unsigned int *w, unsigned int *h, unsigned int *limit)
{
	if (!vp9_stream || vp9_fault)
		return -ENODEV;
	*w = vp9_selected ? width : 320;
	*h = vp9_selected ? height : 240;
	*limit = VP9_FIFO;
	return !vp9_selected;
}

static int vp9_select(unsigned int w, unsigned int h)
{
	if (!vp9_stream || vp9_selected || w < 320 || w > VP9_MAX_W || w % 64 ||
	    h < 240 || h > VP9_MAX_H || h % 8)
		return -EINVAL;
	width = dec_stride = w;
	height = h;
	vp9_selected = true;
	return 0;
}

static int vp9_submit(const u8 *src, unsigned int len, bool restart,
		      struct cannon_picture *pic)
{
	struct vp9_header f = {};
	u8 *snapshot;
	int ret;

	if (!vp9_selected || vp9_fault || len < 8 || len > VP9_FIFO - 1024)
		return -EINVAL;
	snapshot = kvmemdup(src, len, GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	/* A superframe has a mirrored index marker. Do not feed an index or
	 * a second frame to the final tile as extra entropy-coded bytes. */
	if ((snapshot[len - 1] & 0xe0) == 0xc0) {
		u8 marker = snapshot[len - 1];
		u32 count = (marker & 7) + 1, bytes = ((marker >> 3) & 3) + 1;
		u32 index = 2 + count * bytes;

		if (index <= len && snapshot[len - index] == marker) {
			ret = -EOPNOTSUPP;
			goto out;
		}
	}
	if (restart)
		vp9_prev = (struct vp9_header){};
	ret = vp9_parse(snapshot, len, &f, &vp9_prev, vp9_map);
	if (ret)
		goto out;
	if (!wait_event_timeout(vp9_readers,
				f.inter ? !test_bit(f.slot, &vp9_converting) :
					  !READ_ONCE(vp9_converting), HZ)) {
		ret = -ETIMEDOUT;
		goto fault;
	}
	if (READ_ONCE(mdp_wedged)) {
		ret = -EIO;
		goto fault;
	}
	if (f.w != width || f.h != height) {
		width = dec_stride = f.w;
		height = f.h;
		vp9_prev = (struct vp9_header){};
		ret = -EPIPE;
		goto out;
	}
	if (read_core_uv() < DEC_OPP1_MIN_UV) {
		ret = -EAGAIN;
		goto out;
	}
	if (vp9_started) {
		ret = dec_rearm();
		if (ret)
			goto fault;
	}
	vp9_started = true;
	ret = vp9_decode(snapshot, len, &f);
	if (ret)
		goto fault;
	vp9_prev = f;
	for (int i = 0; i < ARRAY_SIZE(vp9_map); i++)
		if (f.update & BIT(i))
			vp9_map[i] = f.slot;
	*pic = (struct cannon_picture) {
		.kind = f.inter ? CANNON_P : CANNON_IDR,
		.slot = f.slot,
	};
	set_bit(f.slot, &vp9_converting);
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	ret = width * height * 3 / 2;
	goto out;
fault:
	vp9_fault = true;
out:
	kvfree(snapshot);
	return ret;
}

static void vp9_copy(unsigned int slot, u8 *dst)
{
	u32 plane = width * ALIGN(height, 64);
	const u8 *bank = mv_cpu + vp9_pic(slot);

	dma_rmb();
	if (!mdp_unpack(mv_dma + vp9_pic(slot), VP9_BANK, width, plane, dst) &&
	    !READ_ONCE(mdp_wedged)) {
		mdp_fallbacks++;
		linearize_plane(dst, bank, height, 32);
		linearize_plane(dst + width * height, bank + plane, height / 2, 16);
	}
	clear_bit_unlock(slot, &vp9_converting);
	wake_up_all(&vp9_readers);
}

const struct cannon_codec_ops cannon_vp9_v1 = {
	.finish = vp9_finish,
	.select_size = vp9_select,
	.format = vp9_format,
	.submit = vp9_submit,
	.copy = vp9_copy,
};
EXPORT_SYMBOL_GPL(cannon_vp9_v1);
