// SPDX-License-Identifier: GPL-2.0-only
/* Only for HEVC_PROBE with inert shadow MMIO. Feed the bundled IDR to the
 * vendor parser, starting at the preceding aligned 16-byte boundary. */
#include "vpud_event.c"
#include "hevc_sample.h"

static unsigned pos = 80 * 8;
static unsigned next_bit(void)
{
	if (pos >= sizeof(hevc_idr) * 8)
		_exit(124);
	unsigned bit = (hevc_idr[pos / 8] >> (7 - pos % 8)) & 1;
	pos++;
	return bit;
}

/* Unsigned and signed Exp-Golomb reads consume the complete codeword. */
static unsigned golomb(unsigned sign)
{
	unsigned zeros = 0, code = 1;

	while (!next_bit())
		if (++zeros > 30)
			_exit(124);
	while (zeros--)
		code = (code << 1) | next_bit();
	code--;
	if (!sign)
		return code;
	return code & 1 ? (code + 1) / 2 : -(code / 2);
}

#define READER(name) \
	unsigned H265_HAL_Read##name(void *h, unsigned r, unsigned *v, void *p)
#define CALL_ORIGINAL(name) \
	static unsigned (*orig)(void *, unsigned, unsigned *, void *); \
	if (!orig) { \
		void *lib = dlopen("libvcodecdrv.so", 2); \
		if (!lib) _exit(121); \
		orig = dlsym(lib, "H265_HAL_Read" #name); \
		if (!orig || orig == H265_HAL_Read##name) _exit(122); \
	} \
	unsigned rc = orig(h, r, v, p)

READER(VLD)
{
	CALL_ORIGINAL(VLD);
	if (r == 0xe8) {
		pos = 80 * 8;
		*v = 1;
	}
	return rc;
}

READER(HEVCVLD)
{
	CALL_ORIGINAL(HEVCVLD);
	if (r == 0x98 || r == 0x9c)
		*v = golomb(r == 0x9c);
	if (r == 0x84)
		*v = (*v & ~0x700u) | ((pos & 7) << 8);
	if (r == 0x94)
		*v = 0;
	if (r <= 128 && !(r % 4)) {
		pos += r / 4;
		if (pos > sizeof(hevc_idr) * 8 - 32)
			_exit(124);
		*v = 0;
		for (unsigned i = pos; i < pos + 32; i++)
			*v = (*v << 1) | ((hevc_idr[i / 8] >> (7 - i % 8)) & 1);
	}
	return rc;
}
