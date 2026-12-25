/* SPDX-License-Identifier: GPL-2.0-only */
/* Private test corpus. Never accept register values or DMA addresses. */
struct cannon_hevc_au {
	const u8 *data;
	u32 size, y_crc, uv_crc;
};

static const struct cannon_hevc_au hevc_set[] = {
	{ hevc_idr, sizeof(hevc_idr), 0x822e16a9, 0x32621f60 },
#ifdef CANNON_HEVC_SET
	HEVC_CLIPS,
#endif
};

struct cannon_slice {
	u32 start, qp;
	bool wpp;
};

struct hevc_bits {
	const u8 *data;
	u32 pos, end;
	bool bad;
};

static u32 hevc_bits_get(struct hevc_bits *b, u32 n)
{
	u32 v = 0;

	if (n > 16 || n > b->end - b->pos) {
		b->bad = true;
		return 0;
	}
	while (n--) {
		u32 p = b->pos++;

		v = (v << 1) | ((b->data[p / 8] >> (7 - p % 8)) & 1);
	}
	return v;
}

static u32 hevc_ue(struct hevc_bits *b)
{
	u32 n = 0;

	while (!hevc_bits_get(b, 1)) {
		if (b->bad || ++n > 15) {
			b->bad = true;
			return 0;
		}
	}
	return (1U << n) - 1 + hevc_bits_get(b, n);
}

/* Exact VPS/SPS/PPS, IDR_N_LP, one I slice, both SAO flags set. The
 * supported header subset has no emulation prevention bytes. */
static int parse_hevc_idr(const struct cannon_hevc_au *au, struct cannon_slice *s)
{
	struct hevc_bits b = { .data = au->data, .pos = 94 * 8, .end = au->size * 8 };
	u32 code, bits, bytes = 0, i;
	int qp;

	if (au->size < 104 || au->size > SZ_64K - 640 ||
	    memcmp(au->data, hevc_idr, 86) ||
	    ((au->data[86] ^ hevc_idr[86]) & ~BIT(6)) ||
	    memcmp(au->data + 87, hevc_idr + 87, 7))
		return -EOPNOTSUPP;
	s->wpp = au->data[86] & BIT(6);
	code = hevc_ue(&b);
	qp = 26 + (code & 1 ? (int)(code + 1) / 2 : -(int)(code / 2));
	if (qp < 0 || qp > 51 || !hevc_bits_get(&b, 1))
		return -EINVAL;
	if (s->wpp) {
		if (hevc_ue(&b) != 3)
			return -EINVAL;
		bits = hevc_ue(&b) + 1;
		if (bits > 16)
			return -EINVAL;
		for (i = 0; i < 3; i++)
			bytes += hevc_bits_get(&b, bits) + 1;
	}
	if (!hevc_bits_get(&b, 1) || hevc_bits_get(&b, -b.pos & 7) || b.bad)
		return -EINVAL;
	s->start = b.pos / 8;
	s->qp = qp;
	if (s->start + bytes >= au->size || s->start + 4 > au->size)
		return -EINVAL;
	for (i = 95; i < s->start; i++)
		if (!au->data[i - 2] && !au->data[i - 1] && au->data[i] <= 3)
			return -EOPNOTSUPP;
	return 0;
}
