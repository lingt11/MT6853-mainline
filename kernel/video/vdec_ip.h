/* SPDX-License-Identifier: GPL-2.0-only */
/* Progressive I/P and closed I/P/B with non-reference B pictures. */
#include "vdec_queue.h"
#include "vdec_headers.h"
static bool inter;
static unsigned int reference_ok, b_ok;

/* One job in flight. The submission release/acquire pair publishes
 * job to vpud. Commit anchor changes only after completed delivery.
 */
struct ip_order {
	bool valid, middle;
	unsigned int occupied, num[4];
	unsigned int retained, oldest, active_refs;
	unsigned int next_num, poc, pending, past, future;
};
static struct ip_order dpb = { .future = 1 }, after;
static struct cannon_picture job;

static bool ip_order_picture(const struct ip_config *cfg,
			     struct cannon_picture *pic, unsigned int poc, unsigned int active_refs, bool ref_b, int retire)
{
	unsigned int mask = (1U << cfg->poc_bits) - 1;
	unsigned int gap;

	after = dpb;
	if (cfg->pyramid && pic->kind != CANNON_IDR) {
		/* Pick a genuinely free bank before applying this picture's
		 * MMCO. Conversion finishes before the next job in this mode.
		 */
		pic->slot = ffz(dpb.occupied);
		if (pic->slot >= 4)
			return false;
		pic->drain_bank = true;
		if (retire >= 0)
			after.occupied &= ~BIT(retire);
		if (pic->kind == CANNON_P || ref_b) {
			after.occupied |= BIT(pic->slot);
			after.num[pic->slot] = dpb.next_num;
			if (hweight32(after.occupied) > 3)
				return false;
		}
	}
	after.active_refs = active_refs;
	if (pic->kind == CANNON_IDR) {
		pic->slot = (!cfg->poc_bits || cfg->refs == 3 || cfg->l0 > 1) && cfg->refs > 1 ?
				    (dpb.future + 1) % (cfg->refs + 1) : dpb.future ^ 1;
		after = (struct ip_order){ .valid = true,
					   .retained = 1,
					   .occupied = BIT(pic->slot),
					   .next_num = 1,
					   .future = pic->slot };
		return !dpb.pending;
	}
	if (!dpb.valid)
		return false;
	if (pic->kind == CANNON_B) {
		if (!dpb.pending || active_refs >= dpb.retained ||
		    poc != ((dpb.poc - 2 * dpb.pending) & mask))
			return false;
		if (cfg->pyramid) {
			if (ref_b != (dpb.pending == 2))
				return false;
			if (ref_b) {
				after.middle = true;
				after.oldest = pic->slot;
				after.next_num = (dpb.next_num + 1) &
						 ((1U << cfg->frame_bits) - 1);
			}
			pic->release = !--after.pending;
			return true;
		}
		/* Auxiliary slots never overwrite either anchor. */
		pic->drain_bank = cfg->refs == 3 || cfg->l0 > 1;
		pic->slot = pic->drain_bank ? (cfg->refs == 3 ? (dpb.future + 1) % 4 : 3) :
					       2 + (dpb.pending & 1);
		pic->release = !--after.pending;
		return true;
	}
	if (dpb.pending || active_refs > dpb.retained)
		return false;
	if (cfg->poc_bits) {
		gap = (poc - dpb.poc) & mask;
		if (!gap || gap > 6 || (gap & 1) || (cfg->cannon && gap != 2))
			return false;
		pic->delay = gap / 2 - 1;
	}
	/* Retain the full sliding window even when this picture uses
	 * fewer entries. The extra bank is always the write target.
	 */
	if (cfg->pyramid) {
		after.middle = false;
	} else if (!cfg->poc_bits || cfg->refs == 3 || cfg->l0 > 1) {
		pic->slot = (dpb.future + 1) % (cfg->refs + 1);
		if (pic->slot == dpb.future ||
		    (dpb.retained >= 2 && pic->slot == dpb.past) ||
		    (dpb.retained >= 3 && pic->slot == dpb.oldest))
			return false;
	} else {
		pic->slot = dpb.future ^ 1;
	}
	after.retained = min(dpb.retained + 1, cfg->refs);
	after.oldest = dpb.past;
	after.pending = pic->delay;
	after.next_num = (dpb.next_num + 1) & ((1U << cfg->frame_bits) - 1);
	after.poc = poc;
	after.past = dpb.future;
	after.future = pic->slot;
	return true;
}

static struct ip_config ip_cfg;
static u8 ip_params[256];
static unsigned int ip_param_len;

/* The parameter sets must be self-contained. Find only the next NAL,
 * ignoring escaped start-code emulation bytes. */
static u8 *ip_next(u8 *p, u8 *end)
{
	u8 *begin = p;

	while (end - p >= 3) {
		p = memchr(p, 0, end - p - 2);
		if (!p)
			break;
		if (!p[1] && p[2] == 1)
			return p > begin && !p[-1] ? p - 1 : p;
		p++;
	}
	return NULL;
}

static bool ip_start(const u8 *p, const u8 *end, u8 header)
{
	return end - p >= 5 && get_unaligned_be32(p) == 1 && p[4] == header;
}

/* x264 commonly uses three-byte prefixes for SEI and IDR even
 * when the preceding SPS and PPS use four-byte prefixes. */
static unsigned int ip_prefix(const u8 *p, const u8 *end, u8 header)
{
	if (ip_start(p, end, header))
		return 4;
	return end - p >= 4 && !p[0] && !p[1] && p[2] == 1 &&
	       p[3] == header ? 3 : 0;
}

/* Accept a single, unescaped user_data_unregistered message before
 * the SPS or between PPS and IDR. Do not discard timing, captions or other SEI messages.
 */
static int skip_encoder_sei(u8 *dst, unsigned int len, u8 following)
{
	u8 *end = dst + len, *p, *next;
	unsigned int bytes = 0, prefix = ip_prefix(dst, end, 6);

	if (!prefix)
		return len;
	p = dst + prefix + 1;
	if (p >= end || *p++ != 5)
		return -EINVAL;
	while (p < end && *p == 255) {
		if (bytes > 4096)
			return -EINVAL;
		bytes += *p++;
	}
	if (p >= end)
		return -EINVAL;
	bytes += *p++;
	if (bytes < 16 || bytes > 4096 || end - p <= bytes || p[bytes] != 0x80)
		return -EINVAL;
	next = ip_next(p, end);
	if (next != p + bytes + 1 || !ip_prefix(next, end, following))
		return -EINVAL;
	for (; p + 2 < next; p++)
		if (!p[0] && !p[1] && p[2] <= 3)
			return -EINVAL;
	len = end - next;
	if (ip_prefix(next, end, following) == 3) {
		memmove(dst + 1, next, len);
		dst[0] = 0;
		return len + 1;
	}
	memmove(dst, next, len);
	return len;
}

/* All slices in an access unit share picture identity and reference
 * counts. Never forward a second picture in the same hardware job. */
static bool ip_slices(const struct ip_config *cfg, u8 *nal, u8 *end,
		      enum cannon_kind kind, unsigned int *poc,
		      unsigned int *active, bool ref_b, int *retire)
{
	unsigned int prev = 0, id = 0, slices = 0;
	unsigned int limit = DIV_ROUND_UP(width, 16) * DIV_ROUND_UP(height, 16);
	u8 header = nal[4];
	bool skip_b = cfg->pyramid && kind == CANNON_P && dpb.middle;
	unsigned int remove = 0;

	*retire = -1;
	if (skip_b || (ref_b && hweight32(dpb.occupied) == 3)) {
		*retire = dpb.oldest;
		if (!(dpb.occupied & BIT(dpb.oldest)))
			return false;
		remove = (dpb.next_num - dpb.num[dpb.oldest]) &
			 ((1U << cfg->frame_bits) - 1);
		if (!remove || (skip_b && remove != 1))
			return false;
	}

	while (nal < end) {
		unsigned int mb, cur_id, cur_poc, refs = 0;
		u8 *next;

		if (end - nal < 5 || ++slices > 16)
			return false;
		if (!nal[2])
			nal++;
		if (nal[0] || nal[1] || nal[2] != 1 || nal[3] != header)
			return false;
		nal += 4;
		next = ip_next(nal, end) ?: end;
		if (!ip_slice(cfg, nal, next - nal, kind, dpb.next_num,
			      &cur_poc, &refs, &mb, &cur_id,
			      ref_b, skip_b, remove) || mb >= limit)
			return false;
		if (slices == 1) {
			if (mb)
				return false;
			id = cur_id;
			*poc = cur_poc;
			*active = refs;
		} else if (mb <= prev || id != cur_id || cur_poc != *poc ||
			   refs != *active) {
			return false;
		}
		prev = mb;
		nal = next;
	}
	return slices > 0;
}

static int stage_ip(u8 *dst, const u8 *src, unsigned int len,
		    struct cannon_picture *pic)
{
	struct ip_config cfg = ip_cfg;
	u8 *slice, *end, hint = 0;
	unsigned int params, poc;
	unsigned int active_refs = 0;
	int payload, retire;
	bool ref_b = false, had_sei;

	if (len < 7 || len > dec_block - 257)
		return -EINVAL;
	memcpy(dst, src, len);
	if (ip_start(dst, dst + len, 9)) {
		hint = dst[5];
		/* h264parse emits primary_pic_type 7 for any slice type. */
		if (hint == 0xf0)
			hint = 0;
		else if (hint != 0x10 && hint != 0x30 && hint != 0x50)
			return -EINVAL;
		len -= 6;
		memmove(dst, dst + 6, len);
	}
	if (len < 7)
		return -EINVAL;
	payload = skip_encoder_sei(dst, len, 0x67);
	if (payload < 0)
		return payload;
	had_sei = payload != len;
	len = payload;
	end = dst + len;
	slice = dst;
	if (ip_start(dst, end, 0x67)) {
		u8 *pps = ip_next(dst + 5, end);

		/* Our Baseline SPS has type-0 POC but no reordering.
		 * Only allow the unusual PPS defaults for this exact preset.
		 */
		cfg.cannon = prepared.header_size && len > prepared.header_size &&
			     !memcmp(dst, prepared.sps_pps, prepared.header_size);
		if (!pps || !ip_start(pps, end, 0x68) ||
		    !ip_sps(&cfg, dst + 5, pps - dst - 5))
			return -EINVAL;
		slice = ip_next(pps + 5, end);
		if (!slice || !ip_pps(&cfg, pps + 5, slice - pps - 5))
			return -EINVAL;
	}
	params = slice - dst;
	if (params && !had_sei && ip_prefix(slice, end, 6)) {
		payload = skip_encoder_sei(slice, end - slice, 0x65);
		if (payload < 0)
			return payload;
		len = params + payload;
		end = dst + len;
	}
	if (params > sizeof(ip_params) || end - slice < 7)
		return -EINVAL;
	if (!slice[0] && !slice[1] && slice[2] == 1) {
		memmove(slice + 1, slice, end - slice);
		end++;
		len++;
	}
	if (ip_start(slice, end, 0x41)) {
		if (params || (hint && hint != 0x30) || !dpb.valid)
			return -EINVAL;
		pic->kind = CANNON_P;
	} else if (ip_start(slice, end, 0x01) ||
		   (cfg.pyramid && ip_start(slice, end, 0x21))) {
		ref_b = slice[4] == 0x21;
		if (params || (hint && hint != 0x50) || !dpb.pending)
			return -EINVAL;
		pic->kind = CANNON_B;
	} else if (ip_start(slice, end, 0x65)) {
		if (!params || (hint && hint != 0x10))
			return -EINVAL;
		/* A live HAL instance cannot change parameter sets. */
		if (ip_param_len &&
		    (params != ip_param_len || memcmp(ip_params, dst, params)))
			return -EINVAL;
		pic->kind = CANNON_IDR;
	} else {
		return -EINVAL;
	}
	if (!ip_slices(&cfg, slice, end, pic->kind, &poc, &active_refs,
		       ref_b, &retire) ||
	    !ip_order_picture(&cfg, pic, poc, active_refs, ref_b, retire))
		return -EINVAL;
	if (pic->kind == CANNON_IDR && !ip_param_len) {
		ip_cfg = cfg;
		memcpy(ip_params, dst, params);
		ip_param_len = params;
	}
	return len;
}
