/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_IMAGE_H
#define CANNON_IMAGE_H
#include <linux/videodev2.h>
#include "image_scale.h"
struct transform {
	struct v4l2_pix_format src, dst;
	struct v4l2_rect crop;
	unsigned int rotate, quality;
};
static inline const struct scaling *find_scale(const struct transform *t)
{
	for (int i = 0; i < ARRAY_SIZE(scales); i++) {
		const struct scaling *s = &scales[i];
		if (s->iw == t->crop.width && s->ih == t->crop.height &&
		    s->ow == t->dst.width && s->oh == t->dst.height)
			return s;
	}
	return NULL;
}
bool cannon_image_allowed(void);
int cannon_image_run(const struct transform *t, const void *src, void *dst);
int cannon_image_register(void);
void cannon_image_unregister(void);
#endif
