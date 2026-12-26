/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_VDEC_QUEUE_H
#define CANNON_VDEC_QUEUE_H
enum cannon_kind { CANNON_IDR, CANNON_P, CANNON_B };
struct cannon_picture {
	unsigned int slot;
	enum cannon_kind kind;
	unsigned int delay;
	bool release, drain_bank;
};
int cannon_vdec_format(unsigned int *w, unsigned int *h, unsigned int *limit);
int cannon_vdec_submit(const u8 *access_unit, unsigned int len, bool restart,
		       struct cannon_picture *pic);
void cannon_vdec_copy(unsigned int slot, u8 *nv12);

/* Version the dynamic interface: a front end must never call a stale ABI. */
struct cannon_workspace;
static inline bool cannon_preset(unsigned int w, unsigned int h)
{
	return (w == 320 && h == 240) || (w == 1280 && h == 720) ||
	       (w == 1920 && h == 1080) || (w == 3840 && h == 2160);
}

#define DEC_MIN_W 320U
#define DEC_MIN_H 240U
#define DEC_MAX_W 3840U
#define DEC_MAX_H 2160U
#define VP9_MAX_W 3840U
#define VP9_MAX_H 2160U
#define VP8_MAX_W 1920U
#define VP8_MAX_H 1080U
static inline bool vp8_size_ok(unsigned int w, unsigned int h)
{
	return w >= DEC_MIN_W && w <= VP8_MAX_W && h >= DEC_MIN_H && h <= VP8_MAX_H &&
	       !((w | h) & 1);
}
static inline bool cannon_size_ok(unsigned int w, unsigned int h)
{
	return w >= DEC_MIN_W && w <= DEC_MAX_W && h >= DEC_MIN_H &&
	       h <= DEC_MAX_H && !((w | h) & 1);
}

struct cannon_codec_ops {
	void (*finish)(void);
	int (*select_size)(unsigned int w, unsigned int h);
	typeof(cannon_venc_claim) *claim;
	typeof(cannon_vdec_format) *format;
	typeof(cannon_vdec_submit) *submit;
	typeof(cannon_vdec_copy) *copy;
};
extern const struct cannon_codec_ops cannon_codec_v6;
extern const struct cannon_codec_ops cannon_henc_v1;
extern const struct cannon_codec_ops cannon_hevc_v1;
extern const struct cannon_codec_ops cannon_vp9_v2;
extern const struct cannon_codec_ops cannon_vp8_v1;
#endif
