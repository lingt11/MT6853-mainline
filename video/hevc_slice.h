/* SPDX-License-Identifier: GPL-2.0-only */
/* Annex B plus optional test checksums. Never accept register values or DMA addresses. */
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
	bool wpp, video, filter, is_b, venc_idr;
	u8 reorder, pending;
	u32 w, h, nal, poc, refs, slot, anchor;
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

/* Single-layer Main, 4:2:0, 64x64 CTUs, no crop. Match the remaining SPS
 * syntax after extracting the two variable-length dimensions. */
static int hevc_sequence(const u8 *d, struct cannon_slice *s)
{
	static const u8 tail[] = {
		0x65, 0xba, 0x92, 0x4c, 0xaf, 1, 0x6a, 4, 4, 0x0a,
		8, 0, 0, 0, 8, 0, 0, 0, 0xf0, 0x40
	};
	static const u8 reordered[] = {
		0x65, 0x91, 0x39, 0x24, 0xca, 0xf0, 0x16, 0xa0, 0x40, 0x40,
		0xa0, 0x80, 0, 0, 0, 0x80, 0, 0, 0x0f, 4
	};
	static const u8 double_b[] = {
		0x65, 0x91, 0x12, 0x49, 0x32, 0xbc, 0x05, 0xa8, 0x10, 0x10,
		0x28, 0x20, 0, 0, 0, 0x20, 0, 0, 3, 0xc1
	};
	const u8 *syntax;
	u32 syntax_bits;
	static const u8 pps[] = {0,0,0,1,0x44,1,0xc1,0x72,0xb0,0x22,0x40,
				 0,0,1,0x28,1,0xaf};
	u8 rbsp[40];
	struct hevc_bits b = { .data = rbsp, .pos = 4 };
	u32 i, n = 0;

	if (!memcmp(d + 25, "\x91\x10\x09", 3))
		s->reorder = 2;
	else if (!memcmp(d + 25, "\x91\x30\x24", 3))
		s->reorder = 1;
	syntax = s->reorder == 2 ? double_b : s->reorder ? reordered : tail;
	syntax_bits = s->reorder == 2 ? 160 : s->reorder ? 158 : 154;
	if (memcmp(d, hevc_idr, 24) || (!s->reorder && memcmp(d + 25, "\xba\x02\x40", 3)) ||
	    memcmp(d + 28, hevc_idr + 28, 21) || d[49] != d[24] ||
	    (d[50] & 0xf0) != 0xa0)
		return -EOPNOTSUPP;
	for (i = 50; i < 86 && memcmp(d + i, pps, sizeof(pps)); i++)
		if (d[i] != 3 || d[i - 1] || d[i - 2])
			rbsp[n++] = d[i];
	if (i == 86)
		return -EINVAL;
	s->nal = i + 11;
	b.end = n * 8;
	s->w = hevc_ue(&b);
	s->h = hevc_ue(&b);
	if (s->w < 256 || s->w > 3840 || s->w % 64 ||
	    s->h < 192 || s->h > 2160 || s->h % 8 ||
	    b.end - b.pos < syntax_bits || b.end - b.pos >= syntax_bits + 8)
		return -EOPNOTSUPP;
	for (i = 0; i < syntax_bits; i++)
		if (hevc_bits_get(&b, 1) != ((syntax[i / 8] >> (7 - i % 8)) & 1))
			return -EOPNOTSUPP;
	if (hevc_bits_get(&b, b.end - b.pos) || b.bad)
		return -EINVAL;
	s->video = true;
	return 0;
}

/* The on-chip encoder emits 32x32 CTUs, a cropped SPS and IDR_W_RADL.
 * Accept the same single picture after a HEIF demuxer has restored
 * the parameter sets. No P/B picture may reference this still mode.
 */
static bool hevc_venc_idr(const struct cannon_hevc_au *au, struct cannon_slice *s)
{
	for (unsigned int i = 0; i < ARRAY_SIZE(henc_modes); i++) {
		const struct henc_preset *mode = &henc_modes[i];
		unsigned int n = sizeof(mode->header);

		while (n && !mode->header[n - 1])
			n--;
		if (!n || au->size < n + 8 || memcmp(au->data, mode->header, n))
			continue;
		if (!au->data[n + 2])
			n++;
		if (memcmp(au->data + n, "\0\0\1\x26\1\xaf", 6))
			continue;
		s->w = mode->height == 240 ? 320 : mode->height * 16 / 9;
		s->h = mode->height;
		s->nal = n;
		s->venc_idr = true;
		return true;
	}
	return false;
}

static int parse_hevc_au(const struct cannon_hevc_au *au, struct cannon_slice *s,
			 const struct cannon_slice *prev)
{
	struct hevc_bits b = { .data = au->data, .end = au->size * 8 };
	u32 code, bits, bytes = 0, i;
	int qp, ret;

	if (au->size < 16 || au->size > SZ_1M - 640)
		return -EINVAL;
	if (!memcmp(au->data, "\0\0\0\1", 4) &&
	    (au->data[4] == 2 || !au->data[4]) && au->data[5] == 1) {
		u32 step = prev->reorder + 1;
		u32 past, future;

		if (!prev->video)
			return -EINVAL;
		s->video = true;
		s->reorder = prev->reorder;
		s->is_b = !au->data[4];
		s->w = prev->w;
		s->h = prev->h;
		b.pos = 48;
		if (hevc_bits_get(&b, 2) != 3 ||
		    hevc_ue(&b) != (s->is_b ? 0 : 1))
			return -EOPNOTSUPP;
		s->poc = hevc_bits_get(&b, 8);
		if (s->is_b) {
			if (!prev->pending || s->poc != prev->anchor * step - prev->pending)
				return -EINVAL;
			s->pending = prev->pending - 1;
			s->anchor = prev->anchor;
			/* The first of two disposable B pictures can borrow the
			 * next P slot. The current anchor A and up to two past
			 * anchors A-1, A-2 are live. A-3 is outside both lists
			 * and the next P also references at most those three.
			 * Keep the last B in slot 4 so its conversion overlaps P.
			 */
			s->slot = s->pending ? (s->anchor + 1) % 4 : 4;
		} else {
			if (prev->pending || s->poc != (prev->anchor + 1) * step)
				return -EINVAL;
			s->anchor = prev->anchor + 1;
			s->slot = s->anchor % 4;
			s->pending = s->reorder;
		}
		if (hevc_bits_get(&b, 1))
			return -EOPNOTSUPP;
		past = hevc_ue(&b);
		future = hevc_ue(&b);
		if (!past || past > s->anchor || past > (s->is_b ? 2 : 3) ||
		    future != s->is_b)
			return -EOPNOTSUPP;
		s->refs = past + future;
		for (i = 0; i < past; i++)
			if (hevc_ue(&b) != (s->is_b && !i ? s->poc % step - 1 : step - 1) ||
			    !hevc_bits_get(&b, 1))
				return -EOPNOTSUPP;
		if (future && (hevc_ue(&b) != s->pending || !hevc_bits_get(&b, 1)))
			return -EOPNOTSUPP;
		/* Temporal MVP, SAO, default reference counts, future collocated B. */
		if (hevc_bits_get(&b, 4) != 14 ||
		    (s->is_b && hevc_bits_get(&b, 2)) || hevc_ue(&b) != 2)
			return -EOPNOTSUPP;
	} else {
		/* Do not strand a delayed P buffer across a new sequence. */
		if (prev->pending)
			return -EINVAL;
		if (au->size >= 104 && !memcmp(au->data, hevc_idr, 86) &&
		    !((au->data[86] ^ hevc_idr[86]) & ~BIT(6)) &&
		    !memcmp(au->data + 87, hevc_idr + 87, 7)) {
			s->w = 320;
			s->h = 240;
			s->nal = 88;
			s->wpp = au->data[86] & BIT(6);
		} else if (!hevc_venc_idr(au, s)) {
			if (au->size < 104)
				return -EINVAL;
			ret = hevc_sequence(au->data, s);
			if (ret)
				return ret;
		}
		b.pos = (s->nal + 6) * 8;
	}
	code = hevc_ue(&b);
	qp = 26 + (code & 1 ? (int)(code + 1) / 2 : -(int)(code / 2));
	if (s->venc_idr && hevc_bits_get(&b, 4) != 0xb)
		return -EOPNOTSUPP;
	s->filter = hevc_bits_get(&b, 1);
	if (qp < 0 || qp > 51)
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
	/* A second NAL must not be interpreted as part of the slice. */
	for (i = s->nal + 6; i < au->size; i++)
		if (!au->data[i - 2] && !au->data[i - 1] && au->data[i] == 1)
			return -EOPNOTSUPP;
	for (i = s->nal + 6; i < s->start; i++)
		if (!au->data[i-2] && !au->data[i-1] && au->data[i] <= 3)
			return -EOPNOTSUPP;
	return 0;
}
