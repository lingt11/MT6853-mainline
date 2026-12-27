/* SPDX-License-Identifier: GPL-2.0-only */
/* One active camera. Each DMA lease is held through the metering pass. */
static u32 bins[17], red_q8, blue_q8;
static unsigned long hist_frames, wb_updates, exposure_updates;
module_param(hist_frames, ulong, 0444);
module_param(wb_updates, ulong, 0444);
module_param(exposure_updates, ulong, 0444);

static bool hw_meter(u32 *mean, u32 *clipped)
{
	u32 width = source->wide ? (source->macro ? 1600 : 1632) : source->pix.width;
	u32 total = 0;
	u64 sum = 0;

	for (int i = 0; i < ARRAY_SIZE(bins); i++) {
		total += bins[i];
		sum += (u64)i * bins[i];
	}
	if (total != width * (width * 9 / 16) * 16)
		return false;
	*mean = div_u64(sum * 16, total);
	*clipped = div_u64(4800ULL * bins[16], total);
	hist_frames++;
	return true;
}

static bool auto_gamma = true;
static int tone_strength;
static unsigned long tone_updates;
module_param(auto_gamma, bool, 0644);
module_param(tone_strength, int, 0444);
module_param(tone_updates, ulong, 0444);

/* Use only complete, normalized TDSHP histograms. Avoid changing the
 * response during manual exposure or while a frame is in flight. */
static void update_tone(bool measured, u32 luma, u32 highlights)
{
	int target = 0, next;

	if (!isp_ops || !meter_base)
		return;
	if (measured && READ_ONCE(auto_gamma)) {
		u32 shadows = bins[0] + bins[1] + bins[2];
		u32 total = 0;

		for (int i = 0; i < ARRAY_SIZE(bins); i++)
			total += bins[i];
		target = clamp((116 - (int)luma) / 2, -16, 32);
		if (shadows > total / 10 && luma < 160)
			target = max(target, 12);
		if (highlights >= 96)
			target = min(target, 0);
		if (abs(target - tone_strength) < 3)
			return;
		next = tone_strength + clamp(target - tone_strength, -6, 6);
	} else {
		next = 0;
	}
	if (next == tone_strength)
		return;
	tone_strength = next;
	tone_updates++;
}

static void balance(u32 r, u32 g, u32 b, u32 valid)
{
	typeof(&cannon_dip_balance) set;
	u32 red = red_q8, blue = blue_q8;

	if (!source->awb || !isp_ops)
		return;
	if (!v4l2_ctrl_g_ctrl(source->awb)) {
		red = v4l2_ctrl_g_ctrl(source->red);
		blue = v4l2_ctrl_g_ctrl(source->blue);
	} else if (valid >= 240) {
		red = (3 * red + clamp(256 * g / r, 128U, 512U) + 2) / 4;
		blue = (3 * blue + clamp(256 * g / b, 128U, 512U) + 2) / 4;
	}
	set = symbol_get(cannon_dip_balance);
	if (set) {
		if (!set(red, blue)) {
			red_q8 = red;
			blue_q8 = blue;
			wb_updates++;
		}
		symbol_put(cannon_dip_balance);
	}
}

/* Apply before stream-on. Manual V4L2 values always have priority. */
static void start_balance(const struct factory_color *color)
{
	if (!source || !source->awb || !isp_ops)
		return;
	red_q8 = color->red;
	blue_q8 = color->blue;
	balance(0, 0, 0, 0);
}

static int cam2_exposure(struct i2c_adapter *ad, u32 lines, u32 gain)
{
	int ret;

	if (!source->macro) {
		ret = ofilm_exposure(ad, lines, gain, write_byte);
		if (!ret && (get_id(ad, 0x36, 0x3501) != lines << 4 ||
			     get_id(ad, 0x36, 0x3508) != gain))
			ret = -EIO;
		return ret;
	}
	/* HI259 page 20, release group hold even on a failed write. */
	ret = macro_write(ad, 3, 0) ?: macro_write(ad, 0x1f, 1) ?:
	      macro_write(ad, 3, 0x20) ?: macro_write(ad, 0x22, lines >> 8) ?:
	      macro_write(ad, 0x23, lines & 255) ?: macro_write(ad, 0x60, 16384 / gain - 17) ?:
	      macro_write(ad, 0x61, 0);
	if (macro_write(ad, 3, 0) || macro_write(ad, 0x1f, 0))
		return -EIO;
	return ret;
}
