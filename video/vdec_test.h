/* SPDX-License-Identifier: GPL-2.0-only */
#include "bars_sample.h"
static bool decode;
module_param(decode, bool, 0400);
static struct slot *bs_in, *raw_out;
static unsigned long vsi_offset;
static int start_decode(struct packet *p, u32 handle, unsigned long offset)
{
	u8 *vsi = shared + offset;
	unsigned int i;

	if (offset > SHARED_SIZE - 0x3700 || (offset & 7))
		return -EINVAL;
	guard(mutex)(&pool_mutex);
	if (used > ARRAY_SIZE(slots) - 2 || total > SZ_32M - SZ_2M)
		return -ENOMEM;
	bs_in = &slots[used];
	raw_out = bs_in + 1;
	for (i = 0; i < 2; i++) {
		struct slot *s = &slots[used];

		s->bytes = i ? SZ_1M : SZ_64K;
		s->cpu = dma_alloc_coherent(pool_dev, s->bytes, &s->addr,
					    GFP_KERNEL);
		if (!s->cpu)
			return -ENOMEM;
		used++;
		total += s->bytes;
	}
	vsi_offset = offset;
	memcpy(bs_in->cpu, bars_full_h264, bars_full_h264_len);
	*(u64 *)(vsi + 0x1a38) = bs_in->addr;
	*(u64 *)(vsi + 0x1a40) = U64_MAX;
	*(u64 *)(vsi + 0x1a48) = raw_out->addr;
	*(u64 *)(vsi + 0x1a50) = raw_out->addr + 320 * 256;
	*(u64 *)(vsi + 0x1a88) = U64_MAX;
	*(u64 *)(vsi + 0x1a90) = U64_MAX;
	*(u64 *)(vsi + 0x1ac8) = 0x500;
	*(u64 *)(vsi + 0x1ad0) = 0x600;
	*(u32 *)(vsi + 0x1ad8) = 2;
	*p = (struct packet){ .id = 2,
			      .len = 24,
			      .payload = { 0xa001, handle, bars_full_h264_len,
					   SZ_64K, 0, 0 } };
	return 0;
}
