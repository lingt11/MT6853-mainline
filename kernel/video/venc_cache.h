/* SPDX-License-Identifier: GPL-2.0-only */
/* session_lock protects these templates and the single detached VENC.
 * Only the fixed codec setup and CABAC data survive firmware teardown.
 * No input, reconstructed picture, CPU pointer or IOVA is cached. */
struct venc_template {
	struct cannon_workspace layout;
	u32 allocation[ARRAY_SIZE(frame_regs)];
	u8 context[0x9000];
	bool valid;
};
static struct venc_template venc_cache[2][ARRAY_SIZE(henc_modes)];
static struct cannon_workspace independent;

static struct venc_template *venc_lookup(bool hevc, u32 w, u32 h)
{
	if (!cannon_preset(w, h))
		return NULL;
	for (int i = 0; i < ARRAY_SIZE(henc_modes); i++)
		if (henc_modes[i].height == h)
			return &venc_cache[hevc][i];
	return NULL;
}

static void save_venc_template(void)
{
	struct venc_template *t = venc_lookup(hevc_encode, width, height);
	bool context = false;

	if (!t || t->valid || !setup_valid || !configured ||
	    prepared.width != width || prepared.height != height)
		return;
	for (int i = 0; i < ARRAY_SIZE(prepared.regs); i++) {
		const struct reg_template *r = &prepared.regs[i];
		unsigned int j;

		if (!r->min_bytes)
			continue;
		for (j = 0; j < used; j++)
			if (slots[j].cpu == prepared.cpu[i] &&
			    slots[j].addr == prepared.dma[i])
				break;
		if (j == used || slots[j].bytes < r->min_bytes)
			return;
		t->allocation[i] = slots[j].bytes;
		if (r->reg == 0x8c) {
			if (r->min_bytes != sizeof(t->context))
				return;
			memcpy(t->context, prepared.cpu[i], sizeof(t->context));
			context = true;
		}
	}
	if (!context)
		return;
	t->layout = prepared;
	memset(t->layout.cpu, 0, sizeof(t->layout.cpu));
	memset(t->layout.dma, 0, sizeof(t->layout.dma));
	t->valid = true;
}

static void free_venc_bank(void)
{
	while (venc_dma.count) {
		struct slot *s = &venc_dma.bank[--venc_dma.count];

		dma_free_coherent(venc_dma.dev, s->bytes, s->cpu, s->addr);
	}
	put_device(venc_dma.dev);
	memset(&venc_dma, 0, sizeof(venc_dma));
	memset(&independent, 0, sizeof(independent));
}

static int independent_claim(struct device *dev, struct cannon_workspace *pool)
{
	guard(mutex)(&session_lock);
	if (!venc_dma.dev || quarantined || !iommu_get_domain_for_dev(dev) ||
	    iommu_get_domain_for_dev(dev) != iommu_get_domain_for_dev(venc_dma.dev))
		return -ENODEV;
	*pool = independent;
	return 0;
}

static const struct cannon_codec_ops independent_ops = { .claim = independent_claim };

static int independent_open(bool hevc, u32 w, u32 h)
{
	struct venc_template *t = venc_lookup(hevc, w, h);
	int ret = -ENOMEM;

	if (!t || !t->valid || !pool_dev || venc_dma.dev)
		return -EBUSY;
	venc_dma.dev = get_device(pool_dev);
	independent = t->layout;
	for (int i = 0; i < ARRAY_SIZE(independent.regs); i++) {
		const struct reg_template *r = &independent.regs[i];
		struct slot *s;

		if (!r->min_bytes)
			continue;
		s = &venc_dma.bank[venc_dma.count];
		s->bytes = t->allocation[i];
		s->cpu = dma_alloc_coherent(venc_dma.dev, s->bytes, &s->addr, GFP_KERNEL);
		if (!s->cpu)
			goto fail;
		venc_dma.count++;
		if (!s->addr || !IS_ALIGNED(s->addr, 16) ||
		    upper_32_bits(s->addr + s->bytes - 1)) {
			ret = -ERANGE;
			goto fail;
		}
		if (r->reg == 0x8c)
			memcpy(s->cpu, t->context, sizeof(t->context));
		independent.cpu[i] = s->cpu;
		independent.dma[i] = s->addr;
	}
	return 0;
fail:
	free_venc_bank();
	return ret;
}

/* The supervisor has only one control channel. Prepare matching profiles
 * once before a decoder occupies it. Never interrupt an active decoder. */
static void prime_venc(u32 w, u32 h)
{
	if (!fw_online || venc_dma.dev || !cannon_preset(w, h))
		return;
	for (int i = 0; i < 2; i++) {
		struct venc_template *t = venc_lookup(i, w, h);
		int ret;

		if (!t || t->valid)
			continue;
		reset_stream();
		hevc_encode = i;
		hevc_stream = vp8_stream = vp9_stream = false;
		mpeg_stream = 0;
		decode = live = m2m_decode = inter = lazy_decode = negotiate = false;
		init_h264 = trace_frame = configure = true;
		owner = i ? &cannon_henc_v1 : &cannon_codec_v6;
		ret = firmware_open(w, h);
		if (!ret)
			save_venc_template();
		release_session();
		if (ret || quarantined || drain_pending)
			break;
	}
}
