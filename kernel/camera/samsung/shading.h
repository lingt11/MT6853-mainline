/* SPDX-License-Identifier: GPL-2.0-only */
#include <asm/simd.h>
#include <linux/unaligned.h>

/* Xiaomi OFILM: 72 bytes of metadata then 225 little-endian Q13
 * quartets. Keep independent grids even for the two shared-bus cameras. */
struct shading_mesh {
	u16 gain[15][15];
};
static struct shading_mesh meshes[4];
static const struct shading_mesh *active_mesh;
static unsigned int lsc_mask;
static unsigned long lsc_frames;
static bool lens_shading = true;
module_param(lens_shading, bool, 0644);
module_param(lsc_mask, uint, 0444);
module_param(lsc_frames, ulong, 0444);

static bool read_mesh(struct i2c_adapter *ad, u16 addr, enum factory_module id)
{
	static const u16 sizes[][2] = { { 2000, 1500 }, { 2104, 1560 }, { 1632, 1224 }, { 800, 600 } };
	u8 *data __free(kfree) = kmalloc(1874, GFP_KERNEL);
	u32 sum = 0;

	if (!data)
		return false;
	for (int i = 0; i < 1874; i += 8) {
		u16 offset = 0x82 + i;
		u8 cmd[] = { offset >> 8, offset & 255 };
		struct i2c_msg m[] = {
			{ .addr = addr, .len = 2, .buf = cmd },
			{ .addr = addr, .flags = I2C_M_RD, .len = min(8, 1874 - i), .buf = data + i },
		};

		if (i2c_transfer(ad, m, 2) != 2 || data[0] != 1)
			return false;
	}
	for (int i = 1; i < 1873; i++)
		sum += data[i];
	if (data[1873] != sum % 255 + 1 || get_unaligned_le16(data + 13) != 15 ||
	    get_unaligned_le16(data + 15) != 15 ||
	    get_unaligned_le16(data + 17) != sizes[id][0] ||
	    get_unaligned_le16(data + 19) != sizes[id][1])
		return false;
	for (int i = 0; i < 225; i++) {
		u32 total = 0;

		for (int j = 0; j < 4; j++) {
			u32 v = get_unaligned_le16(data + 73 + 8 * i + 2 * j);

			if (v < 6144 || v > 40960 || (i == 112 && abs((int)v - 8192) > 512))
				return false;
			total += v;
		}
		/* Approximate gamma 2 on post-ISP luma. Leave chroma alone. */
		meshes[id].gain[i / 15][i % 15] = clamp_t(u32, int_sqrt(total / 2), 128, 224);
	}
	return true;
}

static enum factory_module mesh_id;
static void load_shading(struct i2c_adapter *ad, u16 addr, enum factory_module id)
{
	if (!READ_ONCE(lens_shading))
		return;
	if (!(lsc_mask & BIT(id)) && !read_mesh(ad, addr, id))
		return;
	lsc_mask |= BIT(id);
	mesh_id = id;
	active_mesh = &meshes[id];
}

static inline u32 mesh_axis(u32 pos, u32 length, u32 field, u32 full)
{
	return 7 * 256 - field * 7 * 256 / full +
		div_u64((u64)(2 * pos + 1) * field * 7 * 256, length * full);
}

static inline u32 mesh_mix(u32 a, u32 b, u32 f)
{
	return (a * (256 - f) + b * f + 128) >> 8;
}

static unsigned long tone_frames;
module_param(tone_frames, ulong, 0444);

/* In-place limited-range Y, with optional bilinear shading every 16x8.
 * Curve x + strength*x*(219-x)/32768, x = Y - 16.
 * The x*(219-x) term fits signed 16 bits and both endpoints remain fixed. */
static void shade_luma(u8 *dst, u32 w, u32 h, int strength, u32 left, u32 top)
{
#ifdef CONFIG_KERNEL_MODE_NEON
	const bool front = mesh_id == FRONT_3L6;
	const bool aux = mesh_id == WIDE_OV8856 || mesh_id == MACRO_HI259;
	u32 fw = aux ? 4 : front ? 4208 : 4000;
	u32 fh = aux ? 4 : front ? 3120 : 3000;
	u32 cw = aux ? 4 : front && w == 1280 ? 2560 : 3840;
	u32 ch = aux ? 3 : cw * 9 / 16;
	u16 xs[240];
	u8 gains[240];

	const bool shade = active_mesh && READ_ONCE(lens_shading);

	if ((!shade && !strength) || !may_use_simd() || w > 3840 || w % 16 || h % 8)
		return;
	if (!shade)
		memset(gains, 128, sizeof(gains));
	else
		for (u32 x = 0; x < w / 16; x++)
			xs[x] = mesh_axis(x * 16 + 8, w, cw, fw) +
				(w == 3840 ? ((int)left - 80) * 3584 / 4000 : 0);
	for (u32 y = 0; y < h; y += 8) {
		if (shade) {
			u32 v = mesh_axis(y + 4, h, ch, fh) +
				(w == 3840 ? ((int)top - 420) * 3584 / 3000 : 0);
			const u16 *a = active_mesh->gain[v >> 8], *b = active_mesh->gain[(v >> 8) + 1];
			u16 row[15];

			for (int i = 0; i < 15; i++)
				row[i] = mesh_mix(a[i], b[i], v & 255);
			for (u32 x = 0; x < w / 16; x++) {
				u32 j = xs[x] >> 8;

				gains[x] = mesh_mix(row[j], row[j + 1], xs[x] & 255);
			}
		}
		scoped_ksimd() {
			for (u32 i = 0; i < 8; i++) {
				u8 *p = dst + (y + i) * w;
				const u8 *g = gains;
				u32 count = w / 16;

				asm volatile(
					".arch_extension simd\n"
					"movi v4.16b, #16\n"
					"movi v5.16b, #219\n"
					"dup v6.8h, %w[t]\n"
					"1: ld1r {v1.16b}, [%[g]], #1\n"
					"ld1 {v0.16b}, [%[p]]\n"
					"uqsub v0.16b, v0.16b, v4.16b\n"
					"umull v2.8h, v0.8b, v1.8b\n"
					"umull2 v3.8h, v0.16b, v1.16b\n"
					"uqrshrn v0.8b, v2.8h, #7\n"
					"uqrshrn2 v0.16b, v3.8h, #7\n"
					"umin v0.16b, v0.16b, v5.16b\n"
					"cbz %w[t], 2f\n"
					"sub v1.16b, v5.16b, v0.16b\n"
					"umull v2.8h, v0.8b, v1.8b\n"
					"umull2 v3.8h, v0.16b, v1.16b\n"
					"sqrdmulh v2.8h, v2.8h, v6.8h\n"
					"sqrdmulh v3.8h, v3.8h, v6.8h\n"
					"xtn v1.8b, v2.8h\n"
					"xtn2 v1.16b, v3.8h\n"
					"add v0.16b, v0.16b, v1.16b\n"
					"2: add v0.16b, v0.16b, v4.16b\n"
					"st1 {v0.16b}, [%[p]], #16\n"
					"subs %w[n], %w[n], #1\n"
					"b.ne 1b\n"
					: [p] "+&r" (p), [g] "+&r" (g), [n] "+&r" (count)
					: [t] "r" (strength)
					: "memory", "cc", "v0","v1","v2","v3","v4","v5","v6");
			}
		}
	}
	if (shade)
		lsc_frames++;
	if (strength)
		tone_frames++;
#endif
}
