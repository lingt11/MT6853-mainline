/* SPDX-License-Identifier: GPL-2.0-only */
/* Contrast on the central green sites, normalized for illumination. */
static u32 lens_score(void)
{
	unsigned int active = source->pix.width * 5 / 4;
	unsigned int pitch = meter_base && ultra_hd ? 5056 : active;
	u32 energy = 0, light = 0;

	for (int y = 180; y < 540; y += 4)
		for (int x = 400; x < 1200; x += 5) {
			const u8 *p = (meter_base ?: scratch) +
				(y + (source->pix.height - 720) / 2) * pitch +
				x + (active - 1600) / 2;
			int v = p[0] | ((p[1] & 3) << 8);
			int h = p[5] | ((p[6] & 3) << 8);
			int b = p[4 * pitch] | ((p[4 * pitch + 1] & 3) << 8);

			energy += abs(v - h) + abs(v - b);
			light += max(8, v - 64);
		}
	return div_u64((u64)energy * 100000, light);
}

static int lens_meter(struct i2c_adapter *ad, int frame)
{
	u32 score;
	int pos;

	if (!v4l2_ctrl_g_ctrl(source->af)) {
		lens.automatic = false;
		pos = v4l2_ctrl_g_ctrl(source->focus);
		return pos == lens.pos ? 0 : lens_move(ad, pos);
	}
	if (lens.automatic && !lens.step && frame >= lens.next) {
		u32 now = lens_score();

		lens.next = frame + 6;
		lens.weak = now < lens.peak / 2 ? lens.weak + 1 : 0;
		if (lens.weak >= 4)
			lens.automatic = false;
	}
	if (!lens.automatic) {
		lens.weak = 0;
		lens.automatic = true;
		lens.peak = 0;
		lens.best = factory_af ? infinity_code : 448;
		lens.step = 60;
		lens.end = lens.near;
		lens.next = max(frame + 3, 15);
		return lens_move(ad, lens.far);
	}
	if (!lens.step || frame < lens.next)
		return 0;
	score = lens_score();
	pr_debug("lens pos=%d score=%u\n", lens.pos, score);
	if (score > lens.peak) {
		lens.best = lens.pos;
		lens.peak = score;
	}
	pos = lens.pos + lens.step;
	lens.next = frame + 3;
	if (pos <= lens.end)
		return lens_move(ad, pos);
	if (lens.step == 60) {
		lens.step = 15;
		lens.end = min(lens.near, lens.best + 45);
		return lens_move(ad, max(lens.far, lens.best - 45));
	}
	lens.step = 0;
	lens.next = frame + 30;
	dev_info(&source->pdev->dev, "lens locked pos=%d score=%u\n", lens.best, lens.peak);
	return lens_move(ad, lens.best);
}
