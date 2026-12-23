/* SPDX-License-Identifier: GPL-2.0-only */
/* H.264 sections 7.3 and E.1. Progressive 8-bit 4:2:0, ordered slices per frame.
 * Parse parameter sets in full and the bounded prefix of each single slice.
 * This is a gate for trusted diagnostics, not a complete bitstream validator.
 */
struct ip_bits {
	u8 data[128];
	unsigned int bit, size;
	bool bad;
};

struct ip_config {
	unsigned int frame_bits, profile, poc_bits, refs, l0;
	int qp;
	bool deblock, cabac, cannon, weighted_p, pyramid;
};

static bool ip_rbsp(struct ip_bits *b, const u8 *src, unsigned int size,
		    bool prefix)
{
	unsigned int i, zeroes = 0;

	b->bit = b->size = 0;
	b->bad = false;
	for (i = 0; i < size; i++) {
		u8 value = src[i];

		if (b->size == sizeof(b->data)) {
			if (!prefix)
				return false;
			break;
		}
		if (zeroes == 2) {
			if (value < 3)
				return false;
			if (value == 3) {
				if (i + 1 >= size || src[i + 1] > 3)
					return false;
				zeroes = 0;
				continue;
			}
		}
		b->data[b->size++] = value;
		zeroes = value ? 0 : zeroes + 1;
	}
	b->size *= 8;
	return b->size != 0;
}

static u32 ip_get(struct ip_bits *b, unsigned int bits)
{
	u32 result = 0;

	if (b->bad || bits > 32 || bits > b->size - b->bit) {
		b->bad = true;
		return 0;
	}
	while (bits--) {
		unsigned int at = b->bit++;

		result = (result << 1) |
			 ((b->data[at / 8] >> (7 - at % 8)) & 1);
	}
	return result;
}

static unsigned int ip_ue(struct ip_bits *b)
{
	unsigned int zeros = 0;

	while (!ip_get(b, 1)) {
		if (b->bad || ++zeros > 16) {
			b->bad = true;
			return 0;
		}
	}
	return (1U << zeros) - 1 + ip_get(b, zeros);
}

static int ip_se(struct ip_bits *b)
{
	int code = ip_ue(b);

	return code & 1 ? (code + 1) / 2 : -code / 2;
}

static bool ip_trailing(struct ip_bits *b)
{
	if (!ip_get(b, 1) || b->size - b->bit > 7)
		return false;
	return !ip_get(b, b->size - b->bit) && !b->bad;
}

static bool ip_vui(struct ip_bits *b, bool reorder, struct ip_config *cfg)
{
	if (ip_get(b, 1) && ip_get(b, 8) == 255) {
		if (!ip_get(b, 16) || !ip_get(b, 16))
			return false;
	}
	if (ip_get(b, 1))
		ip_get(b, 1);
	if (ip_get(b, 1)) {
		ip_get(b, 4);
		if (ip_get(b, 1))
			ip_get(b, 24);
	}
	if (ip_get(b, 1) && (ip_ue(b) > 5 || ip_ue(b) > 5))
		return false;
	if (ip_get(b, 1)) {
		if (!ip_get(b, 32) || !ip_get(b, 32))
			return false;
		ip_get(b, 1);
	}
	/* No HRD or pic_struct signaling on this path. */
	if (ip_get(b, 3))
		return false;
	if (ip_get(b, 1)) {
		ip_get(b, 1);
		if (ip_ue(b) > 16 || ip_ue(b) > 16 || ip_ue(b) > 16 ||
		    ip_ue(b) > 16)
			return false;
		{
			unsigned int depth = ip_ue(b), capacity = ip_ue(b);

			cfg->pyramid = reorder && cfg->refs == 3 &&
				       depth == 2 && capacity == 4;
			if (!cfg->pyramid && (depth != reorder || capacity != cfg->refs))
				return false;
		}
	}
	return !b->bad;
}

static bool ip_sps(struct ip_config *cfg, const u8 *p, unsigned int len)
{
	struct ip_bits b;
	unsigned int coded = ALIGN(height, 16), level, poc_type, right = 0, bottom = 0;

	if (!ip_rbsp(&b, p, len, false))
		return false;
	cfg->profile = ip_get(&b, 8);
	if ((cfg->profile != 66 && cfg->profile != 77 && cfg->profile != 100) ||
	    (ip_get(&b, 8) & 3))
		return false;
	level = ip_get(&b, 8);
	if (level < 10 || level > 51 || ip_ue(&b) != 0)
		return false;
	/* High profile with 4:2:0, 8-bit, no bypass or custom matrices. */
	if (cfg->profile == 100 &&
	    (ip_ue(&b) != 1 || ip_ue(&b) || ip_ue(&b) || ip_get(&b, 2)))
		return false;
	cfg->frame_bits = ip_ue(&b) + 4;
	cfg->pyramid = false;
	poc_type = ip_ue(&b);
	if (poc_type != 2 && (poc_type || (cfg->profile == 66 && !cfg->cannon)))
		return false;
	cfg->poc_bits = poc_type ? 0 : ip_ue(&b) + 4;
	cfg->refs = ip_ue(&b);
	if (!cfg->refs || cfg->refs > 3 ||
	    (!poc_type && (cfg->cannon ? cfg->refs != 1 : cfg->refs < 2)))
		return false;
	if (cfg->frame_bits > 16 || cfg->poc_bits > 16 ||
	    ip_get(&b, 1) ||
	    ip_ue(&b) != DIV_ROUND_UP(width, 16) - 1 || ip_ue(&b) != coded / 16 - 1 ||
	    !ip_get(&b, 1))
		return false;
	ip_get(&b, 1);
	if (ip_get(&b, 1)) {
		if (ip_ue(&b))
			return false;
		right = ip_ue(&b);
		if (ip_ue(&b))
			return false;
		bottom = ip_ue(&b);
	}
	if (right != (ALIGN(width, 16) - width) / 2 || bottom != (coded - height) / 2)
		return false;
	if (ip_get(&b, 1) && !ip_vui(&b, cfg->poc_bits && !cfg->cannon, cfg))
		return false;
	return ip_trailing(&b);
}

static bool ip_pps(struct ip_config *cfg, const u8 *p, unsigned int len)
{
	struct ip_bits b;
	int qs, chroma;
	unsigned int bipred;

	/* PPS and SPS 0, no slice groups. */
	if (!ip_rbsp(&b, p, len, false) || ip_ue(&b) || ip_ue(&b))
		return false;
	cfg->cabac = ip_get(&b, 1);
	if ((cfg->profile == 66 && cfg->cabac) || ip_get(&b, 1) || ip_ue(&b))
		return false;
	cfg->l0 = ip_ue(&b) + 1;
	if ((cfg->pyramid && cfg->l0 != 1) ||
	    (cfg->cannon ? cfg->l0 != 2 : cfg->l0 > cfg->refs) ||
	    ip_ue(&b) != cfg->cannon)
		return false;
	cfg->weighted_p = ip_get(&b, 1);
	bipred = ip_get(&b, 2);
	/* Implicit B weights use POC distances and no slice table. */
	if ((bipred && (bipred != 2 || !cfg->poc_bits)) ||
	    (cfg->profile == 66 && (cfg->weighted_p || bipred)))
		return false;
	cfg->qp = 26 + ip_se(&b);
	qs = 26 + ip_se(&b);
	chroma = ip_se(&b);
	if (cfg->qp < 0 || cfg->qp > 51 || qs < 0 || qs > 51 || chroma < -12 ||
	    chroma > 12)
		return false;
	cfg->deblock = ip_get(&b, 1);
	ip_get(&b, 1);
	if (ip_get(&b, 1))
		return false;
	if (cfg->profile == 100) {
		struct ip_bits tail = b;

		if (ip_trailing(&tail))
			return true;
		ip_get(&b, 1); /* transform_8x8_mode_flag */
		if (ip_get(&b, 1) || ip_se(&b) != chroma)
			return false;
	}
	return ip_trailing(&b);
}

/* 7.3.3.2: parse one L0 entry for a progressive 4:2:0 P slice.
 * Validate denominators and signed weights before the reference marking
 * bit. The original table stays in the bitstream for the decoder.
 */
static bool ip_p_weight(struct ip_bits *b)
{
	unsigned int component;

	if (ip_get(b, 1) &&
	    ((unsigned int)(ip_se(b) + 128) > 255 ||
	     (unsigned int)(ip_se(b) + 128) > 255))
		return false;
	if (ip_get(b, 1)) {
		for (component = 0; component < 2; component++)
			if ((unsigned int)(ip_se(b) + 128) > 255 ||
			    (unsigned int)(ip_se(b) + 128) > 255)
				return false;
	}
	return !b->bad;
}

static bool ip_slice(const struct ip_config *cfg, const u8 *p, unsigned int len,
		     enum cannon_kind kind, unsigned int expected,
		     unsigned int *poc, unsigned int *active_refs,
		     unsigned int *first_mb, unsigned int *idr_id,
		     bool ref_b, bool skip_b, unsigned int remove)
{
	struct ip_bits b;
	unsigned int type, deblock;
	bool is_b = kind == CANNON_B;
	bool idr = kind == CANNON_IDR;
	int qp;

	if (!ip_rbsp(&b, p, len, true))
		return false;
	*first_mb = ip_ue(&b);
	type = ip_ue(&b);
	if (type > 9 ||
	    type % 5 != (idr  ? 2 :
			 is_b ? 1 :
				0) ||
	    ip_ue(&b) || ip_get(&b, cfg->frame_bits) != (idr ? 0 : expected))
		return false;
	*idr_id = idr ? ip_ue(&b) : 0;
	if (*idr_id > 65535)
		return false;
	*poc = ip_get(&b, cfg->poc_bits);
	if (idr) {
		if (*poc || ip_get(&b, 2))
			return false;
	} else {
		unsigned int active = cfg->l0;

		if (is_b && (cfg->cannon || !cfg->poc_bits || !ip_get(&b, 1)))
			return false;
		/* Cannon requires a one-entry override. POC type 2 uses
		 * sliding-window L0, with one entry immediately after IDR.
		 */
		if (ip_get(&b, 1)) {
			active = ip_ue(&b) + 1;
			if (active > min(cfg->refs, cfg->l0) || (is_b && ip_ue(&b)))
				return false;
		} else if (cfg->cannon) {
			return false;
		}
		/* Strict pyramid P skips exactly the preceding reference B. */
		if (ip_get(&b, 1) != skip_b ||
		    (skip_b && (ip_ue(&b) || ip_ue(&b) != 1 || ip_ue(&b) != 3)))
			return false;
		*active_refs = active;
		if (!is_b && cfg->weighted_p) {
			unsigned int i;

			if (ip_ue(&b) > 7 || ip_ue(&b) > 7)
				return false;
			for (i = 0; i < active; i++)
				if (!ip_p_weight(&b))
					return false;
		}
		if (is_b && ip_get(&b, 1))
			return false;
		if ((!is_b || ref_b) &&
		    (ip_get(&b, 1) != !!remove ||
		     (remove && (ip_ue(&b) != 1 || ip_ue(&b) != remove - 1 ||
				 ip_ue(&b)))))
			return false;
		if (cfg->cabac && ip_ue(&b) > 2)
			return false;
	}
	qp = cfg->qp + ip_se(&b);
	if (qp < 0 || qp > 51)
		return false;
	if (cfg->deblock) {
		deblock = ip_ue(&b);
		if (deblock > 2 ||
		    (deblock != 1 && ((unsigned int)(ip_se(&b) + 6) > 12 ||
				      (unsigned int)(ip_se(&b) + 6) > 12)))
			return false;
	}
	return !b.bad && b.bit < b.size;
}
