/* SPDX-License-Identifier: GPL-2.0-only */

static bool decode, m2m_decode;
module_param(m2m_decode, bool, 0400);
module_param(decode, bool, 0400);
static struct slot *bs_in, *raw_out;
static bool dec_stream_ready;
static u64 dec_alloc_us;
module_param(dec_alloc_us, ullong, 0444);
static unsigned long vsi_offset;
static unsigned int dec_block = SZ_64K, dec_bank = SZ_256K;
#include "vdec_queue.h"
static unsigned int dec_stride = 320;
static unsigned int dec_y = 320 * 256, mv_size = SZ_64K;
#define MT21_FRAME (dec_y * 3 / 2)

static void select_decode_profile(void)
{
	if (cannon_preset(width, height))
		prepare_profile();
	else
		prepared.header_size = 0;
	/* Reserve for the largest permitted MT21 pitch before parsing. */
	dec_stride = ALIGN(width, 64);
	dec_y = dec_stride * ALIGN(height, 32);
	if (width == 320 && height == 240)
		return;
	dec_block = SZ_1M;
	dec_bank = ALIGN(MT21_FRAME + SZ_256K, SZ_1M);
	mv_size = ALIGN(dec_y / 4 + SZ_64K, SZ_1M);
	pool_limit = SZ_128M;
}
/* Only the initial parse may select a narrower pitch. prepare_picture()
 * republishes the UV address before submitting the first actual frame.
 */
static bool dec_layout_ok(const u32 *pic, bool first)
{
	u32 stride = pic[2], rows = ALIGN(height, 32);

	if ((pic[0] != width && pic[0] != ALIGN(width, 16)) ||
	    (pic[1] != height && pic[1] != ALIGN(height, 16)) ||
	    stride < width || stride > dec_stride || !IS_ALIGNED(stride, 16) ||
	    pic[3] != rows || pic[4] != stride * rows || pic[5] != stride * rows / 2)
		return false;
	if (stride != dec_stride) {
		if (!first || !m2m_decode)
			return false;
		dec_stride = stride;
		dec_y = stride * rows;
	}
	return true;
}

#define DEC_BATCH_MAX 30
/* Zero is open-ended for V4L2. Stop before the signed completion
 * counter can overflow. Legacy batch mode still allocates per frame.
 */
static unsigned int decode_limit(void)
{
	return frames ? frames : INT_MAX;
}

static unsigned int delivered;
module_param(delivered, uint, 0444);
static unsigned int dec_len;
static u64 dec_start_ns, dec_elapsed_us;
module_param(dec_elapsed_us, ullong, 0444);

/* Copy completed IDRs while VDEC fills the next bank. Each bank has a
 * single writer. Wait before reuse, publication of the last frame or teardown.
 */
static struct frame_copy {
	struct work_struct work;
	unsigned int index;
} copies[4];

static void copy_mt21(struct work_struct *work)
{
	struct frame_copy *job = container_of(work, struct frame_copy, work);
	unsigned int n = job->index;

	memcpy(encoded_frames + n * MT21_FRAME,
	       raw_out->cpu + (n % ARRAY_SIZE(copies)) * dec_bank, MT21_FRAME);
}

static void init_copies(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(copies); i++)
		INIT_WORK(&copies[i].work, copy_mt21);
}

static void drain_copies(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(copies); i++)
		flush_work(&copies[i].work);
}

static void deliver_mt21(unsigned int n)
{
	struct frame_copy *job = &copies[n % ARRAY_SIZE(copies)];

	job->index = n;
	if (height < 1080 || n + 1 == frames)
		copy_mt21(&job->work);
	else
		queue_work(system_unbound_wq, &job->work);
	if (n + 1 == frames)
		drain_copies();
}

static int check_single_slice(const u8 *pos, const u8 *end)
{
	while (end - pos >= 3) {
		pos = memchr(pos, 0, end - pos - 2);
		if (!pos)
			break;
		if (!pos[1] && pos[2] == 1)
			return -EINVAL;
		pos++;
	}
	return 0;
}

#include "vdec_ip.h"

/* Trusted local test stream only. No dynamic geometry or reference frames. */
static int validate_idr(const u8 *src, unsigned int len)
{
	unsigned int hdr = prepared.header_size;
	static const u8 idr[] = { 0, 0, 0, 1, 0x65 };

	if (len < hdr + 6 || len > dec_block - 256 ||
	    (memcmp(src, prepared.sps_pps, hdr) &&
	     (height != 2160 || memcmp(src, sps_2160, sizeof(sps_2160)))) ||
	    memcmp(src + hdr, idr, sizeof(idr)))
		return -EINVAL;
	return check_single_slice(src + hdr + sizeof(idr), src + len);
}

static int prepare_picture(unsigned int n)
{
	u8 *src;
	u8 *vsi = shared + vsi_offset;
	unsigned int slot = inter ? job.slot : n % ARRAY_SIZE(copies);
	u32 bank = slot * dec_bank;
	if (n >= decode_limit() || (!m2m_decode && uploaded != frames * dec_block))
		return -ENODATA;
	if (!m2m_decode && n >= ARRAY_SIZE(copies))
		flush_work(&copies[n % ARRAY_SIZE(copies)].work);
	src = input_frames + (m2m_decode ? 0 : n * dec_block);
	dec_len = get_unaligned_le32(src);
	src += 4;
	/* In queue mode the private copy has already been checked before
	 * release-publishing submitted. It stays immutable until delivery.
	 */
	if (!dec_len || dec_len > dec_block - 256 ||
	    (!m2m_decode && validate_idr(src, dec_len)))
		return -EINVAL;
	memset(bs_in->cpu + dec_len, 0, dec_block - dec_len);
	memcpy(bs_in->cpu, src, dec_len);

	*(u32 *)(vsi + 0x1a34) = 0;
	*(u64 *)(vsi + 0x1a38) = bs_in->addr;
	*(u64 *)(vsi + 0x1a40) = U64_MAX;
	*(u64 *)(vsi + 0x1a48) = raw_out->addr + bank;
	*(u64 *)(vsi + 0x1a88) = U64_MAX;
	*(u64 *)(vsi + 0x1a90) = U64_MAX;
	*(u64 *)(vsi + 0x1a50) = raw_out->addr + bank + dec_y;
	/* Keep input/output cookies disjoint, including after 256 frames.
	 * Only four picture slots are live at a time.
	 */
	*(u64 *)(vsi + 0x1ac8) = 0x500 + (n & 255);
	*(u64 *)(vsi + 0x1ad0) = 0x600 + (n & 255);
	*(u32 *)(vsi + 0x1adc) = slot;
	*(u64 *)(vsi + 0x1ae8) = n * 33333ULL;
	*(u32 *)(vsi + 0x1af0) = 4;
	dma_wmb();
	return 0;
}

static int reserve_decode_banks(void)
{
	u64 begin = ktime_get_ns();
	unsigned int i;

	guard(mutex)(&pool_mutex);
	if (used > ARRAY_SIZE(slots) - 2 ||
	    total > pool_limit - 4 * dec_bank - dec_block)
		return -ENOMEM;
	bs_in = &slots[used];
	raw_out = bs_in + 1;
	for (i = 0; i < 2; i++) {
		struct slot *s = &slots[used];

		s->bytes = i ? 4 * dec_bank : dec_block;
		s->cpu = dma_alloc_coherent(pool_dev, s->bytes, &s->addr,
					    GFP_KERNEL);
		if (!s->cpu)
			return -ENOMEM;
		used++;
		total += s->bytes;
	}
	dec_alloc_us = (ktime_get_ns() - begin) / 1000;
	return 0;
}

static int start_decode(struct packet *p, u32 handle, unsigned long offset)
{
	u8 *vsi = shared + offset;
	int ret;

	if (offset > SHARED_SIZE - 0x3700 || (offset & 7))
		return -EINVAL;
	if (!m2m_decode) {
		ret = reserve_decode_banks();
		if (ret)
			return ret;
	}
	vsi_offset = offset;
	dec_len = hevc_probe ? sizeof(hevc_idr) : bars_full_h264_len;
	if (dec_len > dec_block - 256)
		return -EINVAL;
	if (frames || m2m_decode) {
		ret = prepare_picture(0);
		if (ret)
			return ret;
	} else
		memcpy(bs_in->cpu, hevc_probe ? hevc_idr : bars_full_h264, dec_len);
	*(u64 *)(vsi + 0x1a38) = bs_in->addr;
	*(u64 *)(vsi + 0x1a40) = U64_MAX;
	*(u64 *)(vsi + 0x1a48) = raw_out->addr;
	*(u64 *)(vsi + 0x1a50) = raw_out->addr + dec_y;
	*(u64 *)(vsi + 0x1a88) = U64_MAX;
	*(u64 *)(vsi + 0x1a90) = U64_MAX;
	*(u64 *)(vsi + 0x1ac8) = 0x500;
	*(u64 *)(vsi + 0x1ad0) = 0x600;
	*(u32 *)(vsi + 0x1ad8) = 2;
	smp_store_release(&dec_stream_ready, true);
	*p = (struct packet){ .id = dec_ipi(),
			      .len = 24,
			      .payload = { 0xa001, handle, dec_len, dec_block,
					   0, 0 } };
	return 0;
}
