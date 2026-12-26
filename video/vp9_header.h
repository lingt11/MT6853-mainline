/* SPDX-License-Identifier: GPL-2.0-only */
/* VP9 Profile 0, one displayed frame per packet. Keep all decisions about
 * dimensions, reference slots and tile addresses outside the device. */
#define VP9_TILES 8
#define VP9_BANKS 9

struct vp9_header {
	bool inter, hp, refresh, parallel, deltas;
	u8 update, ref[3], context, level, sharp, q, filter;
	s8 lf[6], dq[3];
	u32 w, h, raw, partition, nx, ny, slot;
	struct {
		u32 offset, len, cols, rows;
	} tile[VP9_TILES];
};

struct vp9_bits {
	const u8 *data;
	u32 pos, limit;
	bool bad;
};

static u32 vp9_get(struct vp9_bits *b, int n)
{
	u32 v = 0;

	if (b->bad || b->limit - b->pos < n) {
		b->bad = true;
		return 0;
	}
	while (n--) {
		v = (v << 1) | ((b->data[b->pos / 8] >> (7 - b->pos % 8)) & 1);
		b->pos++;
	}
	return v;
}

static s8 vp9_signed(struct vp9_bits *b, int n)
{
	s8 v = vp9_get(b, n);

	return vp9_get(b, 1) ? -v : v;
}

static int vp9_parse(const u8 *data, u32 len, struct vp9_header *f,
		     const struct vp9_header *prev, const u8 *map)
{
	struct vp9_bits b = { .data = data, .limit = len * 8 };
	u32 i, cols, rows, x, y, off, used = 0;
	bool explicit_size = true, resilient;

	if (len < 8 || vp9_get(&b, 5) != 0x10)
		return -EINVAL;
	f->inter = vp9_get(&b, 1);
	if (!vp9_get(&b, 1))
		return -EOPNOTSUPP;
	resilient = vp9_get(&b, 1);
	if (!f->inter) {
		if (vp9_get(&b, 24) != 0x498342 || vp9_get(&b, 3) == 7)
			return -EINVAL;
		vp9_get(&b, 1);
		f->update = 0xff;
		f->lf[0] = 1;
		f->lf[2] = f->lf[3] = -1;
	} else {
		/* No backward adaptation, scaled or compound references yet. */
		if (!prev->w || (!prev->parallel && prev->refresh) || resilient ||
		    vp9_get(&b, 2))
			return -EOPNOTSUPP;
		f->update = vp9_get(&b, 8);
		for (i = 0; i < 3; i++) {
			f->ref[i] = map[vp9_get(&b, 3)];
			if (vp9_get(&b, 1))
				return -EOPNOTSUPP;
		}
		for (i = 0; i < 3; i++)
			if (vp9_get(&b, 1)) {
				explicit_size = false;
				f->w = prev->w;
				f->h = prev->h;
				break;
			}
		for (i = 0; i < 8; i++)
			used |= BIT(map[i]);
		f->slot = ffz(used);
		memcpy(f->lf, prev->lf, sizeof(f->lf));
	}
	if (explicit_size) {
		f->w = vp9_get(&b, 16) + 1;
		f->h = vp9_get(&b, 16) + 1;
	}
	if (f->w < 320 || f->w > VP9_MAX_W || f->w % 64 ||
	    f->h < 240 || f->h > VP9_MAX_H || f->h % 8 ||
	    (f->inter && (prev->w != f->w || prev->h != f->h)) ||
	    vp9_get(&b, 1))
		return -EINVAL;
	if (f->inter) {
		static const u8 filter[] = { 1, 0, 2, 3 };

		f->hp = vp9_get(&b, 1);
		f->filter = vp9_get(&b, 1) ? 4 : filter[vp9_get(&b, 2)];
	}
	f->refresh = !resilient && vp9_get(&b, 1);
	f->parallel = resilient || vp9_get(&b, 1);
	f->context = vp9_get(&b, 2);
	if (resilient || (!f->inter && f->context))
		return -EOPNOTSUPP;
	f->level = vp9_get(&b, 6);
	f->sharp = vp9_get(&b, 3);
	f->deltas = vp9_get(&b, 1);
	if (f->deltas && vp9_get(&b, 1))
		for (i = 0; i < ARRAY_SIZE(f->lf); i++)
			if (vp9_get(&b, 1))
				f->lf[i] = vp9_signed(&b, 6);
	f->q = vp9_get(&b, 8);
	for (i = 0; i < 3; i++)
		if (vp9_get(&b, 1))
			f->dq[i] = vp9_signed(&b, 4);
	if (vp9_get(&b, 1) || !f->q)
		return -EOPNOTSUPP;
	cols = DIV_ROUND_UP(f->w, 64);
	rows = DIV_ROUND_UP(f->h, 64);
	/* At most 30 superblocks across, so min_log2_tile_cols is zero. */
	for (f->nx = 1; cols >= 8 * f->nx && vp9_get(&b, 1); f->nx *= 2)
		;
	f->ny = vp9_get(&b, 1) ? 2U << vp9_get(&b, 1) : 1;
	if (f->nx * f->ny > VP9_TILES || f->ny > rows)
		return -EOPNOTSUPP;
	f->partition = vp9_get(&b, 16);
	if (vp9_get(&b, (-b.pos) & 7) || b.bad || !f->partition)
		return -EINVAL;
	f->raw = b.pos / 8;
	off = f->raw + f->partition;
	for (y = 0; y < f->ny; y++) {
		for (x = 0; x < f->nx; x++) {
			u32 n = y * f->nx + x, size;

			if (off >= len)
				return -EINVAL;
			size = len - off;
			if (n + 1 < f->ny * f->nx) {
				if (size <= 4)
					return -EINVAL;
				size = get_unaligned_be32(data + off);
				off += 4;
			}
			if (!size || size > len - off)
				return -EINVAL;
			f->tile[n].offset = off;
			f->tile[n].len = size;
			f->tile[n].cols = (x + 1) * cols / f->nx - x * cols / f->nx;
			f->tile[n].rows = (y + 1) * rows / f->ny - y * rows / f->ny;
			off += size;
		}
	}
	return 0;
}
