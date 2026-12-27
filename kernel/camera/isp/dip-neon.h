// SPDX-License-Identifier: GPL-2.0-only
#include <asm/simd.h>

/* Scale 16 samples exactly as limited_y/c. For p = sample * scale,
 * round(p / 255) = ((p + 128) + ((p + 128) >> 8)) >> 8.
 * The largest intermediate is 57471. v4..v7 are scratch.
 */
#define CRZO_SCALE(reg, scale) \
	"umull v4.8h, " reg ".8b, " scale ".8b\n" \
	"umull2 v5.8h, " reg ".16b, " scale ".16b\n" \
	"add v4.8h, v4.8h, v18.8h\n" \
	"add v5.8h, v5.8h, v18.8h\n" \
	"ushr v6.8h, v4.8h, #8\n" \
	"ushr v7.8h, v5.8h, #8\n" \
	"addhn " reg ".8b, v4.8h, v6.8h\n" \
	"addhn2 " reg ".16b, v5.8h, v7.8h\n" \
	"add " reg ".16b, " reg ".16b, v19.16b\n"

/* Read just the retained pixels from the two cached rows. Write each
 * half directly into its final vb2 rows, skipping the overlap on input.
 */
static inline void crzo_neon_pair(const u8 *src, u8 *top, u8 *uv, bool nv12)
{
	const u8 *next = src + CRZO_PITCH;
	u8 *bottom = top + (nv12 ? HD_Y_STRIDE : 2 * HD_Y_STRIDE);
	unsigned int left = HD_HALF;

	BUILD_BUG_ON(HD_HALF % 16);
	asm volatile(
		".arch_extension simd\n"
		"movi v16.16b, #219\n"
		"movi v17.16b, #224\n"
		"movi v18.8h, #128\n"
		"movi v19.16b, #16\n"
		"1: ldp q4, q5, [%[src]], #32\n"
		"ldp q6, q7, [%[next]], #32\n"
		"uzp1 v0.16b, v4.16b, v5.16b\n"
		"uzp2 v1.16b, v4.16b, v5.16b\n"
		"uzp1 v2.16b, v6.16b, v7.16b\n"
		"uzp2 v3.16b, v6.16b, v7.16b\n"
		CRZO_SCALE("v0", "v16")
		CRZO_SCALE("v2", "v16")
		"cbz %w[nv], 2f\n"
		"urhadd v1.16b, v1.16b, v3.16b\n"
		CRZO_SCALE("v1", "v17")
		"str q0, [%[top]], #16\n"
		"str q2, [%[bottom]], #16\n"
		"str q1, [%[uv]], #16\n"
		"b 3f\n"
		"2:\n"
		CRZO_SCALE("v1", "v17")
		CRZO_SCALE("v3", "v17")
		"st2 {v0.16b, v1.16b}, [%[top]], #32\n"
		"st2 {v2.16b, v3.16b}, [%[bottom]], #32\n"
		"3: subs %w[left], %w[left], #16\n"
		"b.ne 1b\n"
		: [src] "+&r" (src), [next] "+&r" (next),
		  [top] "+&r" (top), [bottom] "+&r" (bottom),
		  [uv] "+&r" (uv), [left] "+&r" (left)
		: [nv] "r" ((unsigned int)nv12)
		: "memory", "cc", "v0", "v1", "v2", "v3", "v4", "v5", "v6",
		  "v7", "v16", "v17", "v18", "v19");
}
#undef CRZO_SCALE
