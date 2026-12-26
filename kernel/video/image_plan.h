/* SPDX-License-Identifier: GPL-2.0-only */
/* RSZ uses input coordinates (Q15) for expansion and output coordinates
 * (Q20) for reduction. Centre the rounding error between both endpoints.
 */
static u32 image_step(u32 in, u32 out, u32 *phase)
{
	u32 span, step;

	if (out > in) {
		span = (in - 1) << 15;
		step = span / (out - 1);
		*phase = (span - step * (out - 1)) / 2;
	} else {
		span = (out - 1) << 20;
		step = DIV_ROUND_UP_ULL(span, in - 1);
		*phase = ((u64)step * (in - 1) - span) / 2;
	}
	return step;
}

static int image_plan(const struct transform *t, struct scaling *plan)
{
	u32 w = t->crop.width, h = t->crop.height;
	u32 ow = t->dst.width, oh = t->dst.height;
	bool up = ow > w;
	u32 px, py, x = 0, unit = up ? BIT(15) : BIT(20);
	u32 count = DIV_ROUND_UP(max(w, ow), 480U);

	if (ow == w || oh == h || up != (oh > h) || ow > 2 * w || oh > 2 * h ||
	    w > 4 * ow || h > 4 * oh || count > ARRAY_SIZE(plan->tile))
		return -EINVAL;
	plan->dx = image_step(w, ow, &px);
	plan->dy = image_step(h, oh, &py);
	plan->filter = up ? (ow * 4 >= w * 7 ? 2 : 3) :
			    (ow * 2 > w && oh * 2 > h);
	plan->count = count;
	for (u32 i = 0; i < count; i++) {
		struct strip *s = &plan->tile[i];
		bool last = i + 1 == count;
		u32 end = last ? ow : round_down(ow * (i + 1) / count, 4U);
		u32 n = end - x, left = x ? x - 4 : 0;
		u32 right = last ? end : end + 3;
		u32 start = 0, stop = w, dx = plan->dx;
		u32 step = up ? unit : dx, mul = up ? dx : unit;
		u64 pos = (u64)left * mul + px;
		u32 phase, rd, re, out = n + !!x;

		/* Reserve filter taps and eight extra pixels for AAL/HDR. */
		if (x) {
			u32 base = div_u64(pos, step);
			u32 margin = up ? 4 : DIV_ROUND_UP(2 * unit, dx);
			if (base < margin + 8)
				return -EINVAL;
			start = round_down(base - margin, 2U);
		}
		if (!last)
			stop = ALIGN(
				div_u64((u64)right * mul + px, step) +
					(up ? 8 :
					      DIV_ROUND_UP(3 * unit, dx) + 1),
				2);
		if (stop > w || (!last && stop + 8 > w) || start >= stop)
			return -EINVAL;
		rd = x ? start - 8 : 0;
		re = last ? stop : stop + 8;
		if (re - rd > 560 || right - left > 528)
			return -EINVAL;
		phase = pos - (u64)start * step;
		*s = (struct strip){
			.x = x,
			.rot_in = oh << 16 | out,
			.rot_out = oh << 16 | n,
			.clip = !!x,
			.buf = n << 16 | (up ? 0x3c00 : 0x4000),
			.color = out,
			.sharp_in = (right - left) << 16 | oh,
			.sharp_clip = x ? 3 << 16 : 0,
			.sharp_out = out << 16 | oh,
			.sharp_edge = (right - left - (last ? 1 : 4)) << 16 |
				      (x ? 4 : 0),
			.mode = last ? 0x1000 : 0x3000,
			.rsz_in = h << 16 | (stop - start),
			.phase = { phase / unit, phase % unit, 0, py,
				   phase / unit, phase % unit },
			.rsz_out = oh << 16 | (right - left),
			.aal_in = (re - rd) << 16 | h,
			.aal_clip = (start - rd) << 16,
			.aal_out = (stop - start) << 16 | h,
			.hdr_x = rd,
			.hdr_in = h << 16 | (re - rd),
			.hdr_edge = (re - rd - 1) << 16,
			.offset = rd,
			.fetch = h << 16 | (re - rd),
			.roi = h << 16 | (re - rd),
		};
		x = end;
	}
	return 0;
}
