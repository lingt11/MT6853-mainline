/* SPDX-License-Identifier: GPL-2.0-only */
/* Diagnostic only. Never use shadow values to program real hardware. */
static int hevc_refs;
module_param(hevc_refs, int, 0400);

static int check_hevc_refs(void)
{
	u32 *mc = shadow + 0x21000;
	u32 y, uv;
	u32 *bank = shadow + 0x23000;
	u32 mv = READ_ONCE(bank[0x20c / 4]);
	u64 addr = (u64)mv << 4;
	unsigned int i;

	guard(mutex)(&pool_mutex);
	if (!raw_out || !raw_out->cpu || raw_out->retired || raw_out->bytes < 122880 ||
	    upper_32_bits(raw_out->addr + 122879))
		return -EINVAL;
	y = raw_out->addr;
	uv = y + 81920;
	if (mc[0x224 / 4] != y >> 9 || mc[0x228 / 4] != uv >> 8)
		return -ERANGE;
	for (i = 0; i < 16; i++)
		if (mc[0x45c / 4 + i] != y || mc[0x4dc / 4 + i] != y ||
		    mc[0xbe0 / 4 + i] != uv || mc[0xc60 / 4 + i] != uv)
			return -EBADMSG;
	for (i = 0; i < 32; i++)
		if (!mv || bank[i] != mv)
			return -ENODATA;
	/* Only check the base address. This does not establish DMA extent. */
	for (i = 0; i < used; i++) {
		struct slot *s = &slots[i];

		if (s != raw_out && s != bs_in && s->cpu && !s->retired &&
		    !s->scratch && addr >= s->addr && addr - s->addr < s->bytes)
			return 1;
	}
	return -ENOENT;
}
