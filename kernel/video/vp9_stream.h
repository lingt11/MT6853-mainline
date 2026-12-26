/* SPDX-License-Identifier: GPL-2.0-only */
static struct vp9_header vp9_prev;
static u8 vp9_map[8];
static unsigned int vp9_superframes, vp9_hidden, vp9_compound, vp9_existing;
static bool vp9_selected, vp9_fault, vp9_started;
static DECLARE_WAIT_QUEUE_HEAD(vp9_readers);
static unsigned long vp9_converting;

static void vp9_finish(void)
{
	if (vp9_superframes || vp9_hidden || vp9_compound || vp9_existing)
		pr_info("cannon-vcu: VP9 superframes=%u hidden=%u compound_modes=%u existing=%u\n",
			vp9_superframes, vp9_hidden, vp9_compound, vp9_existing);
	vp9_superframes = vp9_hidden = vp9_compound = vp9_existing = 0;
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

static int vp9_run(const u8 *src, u32 len, const struct vp9_header *f)
{
	u32 refs;
	int ret;

	/* Replaying a slot needs the same reader exclusion as overwriting
	 * it, since the conversion bitmap tracks a single reader per slot. */
	if (!wait_event_timeout(vp9_readers,
				(f->inter || f->existing) ? !test_bit(f->slot, &vp9_converting) :
							    !READ_ONCE(vp9_converting), HZ))
		return -ETIMEDOUT;
	if (READ_ONCE(mdp_wedged))
		return -EIO;
	if (f->existing) {
		vp9_existing++;
		return 0;
	}
	if (read_core_uv() < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	if (vp9_started || (hevc_fast && width * height > 1920U * 1080)) {
		ret = dec_rearm_mode(true);
		if (ret)
			return ret;
	}
	vp9_started = true;
	ret = vp9_decode(src, len, f, &refs);
	if (ret)
		return ret;
	vp9_prev = *f;
	if (refs)
		vp9_compound++;
	if (!f->show)
		vp9_hidden++;
	if (completed < INT_MAX)
		WRITE_ONCE(completed, completed + 1);
	return 0;
}

static int vp9_submit(const u8 *src, unsigned int len, bool restart,
		      struct cannon_picture *pic)
{
	struct vp9_packet *pkt;
	const struct vp9_header *f;
	u8 *snapshot;
	u32 offset = 0;
	int ret;

	if (!vp9_selected || vp9_fault || !len || len > VP9_FIFO - 1024)
		return -EINVAL;
	snapshot = kvmemdup(src, len, GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	pkt = kzalloc(sizeof(*pkt), GFP_KERNEL);
	if (!pkt) {
		ret = -ENOMEM;
		goto out;
	}
	if (restart)
		vp9_prev = (struct vp9_header){};
	ret = vp9_plan(snapshot, len, pkt, &vp9_prev, vp9_map);
	if (ret)
		goto out;
	f = &pkt->frame[0];
	if (f->w != width || f->h != height) {
		if (!wait_event_timeout(vp9_readers, !READ_ONCE(vp9_converting), HZ)) {
			ret = -ETIMEDOUT;
			goto fault;
		}
		width = dec_stride = f->w;
		height = f->h;
		vp9_prev = (struct vp9_header){};
		ret = -EPIPE;
		goto out;
	}
	for (u32 i = 0; i < pkt->count; i++) {
		f = &pkt->frame[i];
		ret = vp9_run(snapshot + offset, pkt->len[i], f);
		if (ret)
			goto fault;
		offset += pkt->len[i];
	}
	memcpy(vp9_map, pkt->map, sizeof(vp9_map));
	if (pkt->count > 1)
		vp9_superframes++;
	if (f->show) {
		*pic = (struct cannon_picture) {
			.kind = f->inter || f->existing ? CANNON_P : CANNON_IDR,
			.slot = f->slot,
		};
		set_bit(f->slot, &vp9_converting);
		ret = width * height * 3 / 2;
	}
	goto out;
fault:
	vp9_fault = true;
out:
	kfree(pkt);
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

const struct cannon_codec_ops cannon_vp9_v2 = {
	.finish = vp9_finish,
	.select_size = vp9_select,
	.format = vp9_format,
	.submit = vp9_submit,
	.copy = vp9_copy,
};
EXPORT_SYMBOL_GPL(cannon_vp9_v2);
