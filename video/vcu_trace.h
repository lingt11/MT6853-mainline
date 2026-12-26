/* SPDX-License-Identifier: GPL-2.0-only */
struct submission {
	u64 commands, handle;
	u32 order, codec, core, secure;
};
struct command_list {
	u8 op[2048];
	u64 addr[2048], data[2048];
	u32 mask[2048], offset[2048], size[2048], count;
};
#include "venc_one.h"
#define SUBMIT _IOW('v', 8, struct submission)
static bool trace_frame;
static bool header;
module_param(header, bool, 0400);
module_param(trace_frame, bool, 0400);
static int captured;
module_param(captured, int, 0444);
static int trace_commands(void __user *ptr)
{
	struct submission req;
	struct command_list *list;
	unsigned int i;
	u32 histogram[8] = {};

	if (copy_from_user(&req, ptr, sizeof(req)) || req.commands >> 32 ||
	    req.secure)
		return -EINVAL;
	list = vmemdup_user(u64_to_user_ptr(req.commands), sizeof(*list));
	if (IS_ERR(list))
		return PTR_ERR(list);
	if (list->count && list->count <= 2048) {
		for (i = 0; i < list->count; i++)
			histogram[min_t(u8, 7, list->op[i])]++;
		pr_info_once(
			"cannon-vcu: job=%u count=%u read/write/poll/event/copy/polla/secure/other=%u/%u/%u/%u/%u/%u/%u/%u\n",
			req.codec, list->count, histogram[0], histogram[1],
			histogram[2], histogram[3], histogram[4], histogram[5],
			histogram[6], histogram[7]);
		WRITE_ONCE(captured, list->count);
		if (!encode && frame_bs && !header) {
			guard(mutex)(&pool_mutex);
			if (!setup_valid) {
				int rc = hevc_encode ? check_hevc_job(list) : check_frame(list);

				setup_valid = !rc;
				if (rc)
					pr_err("cannon-vcu: rejected encoder setup (%d)\n", rc);
			}
		} else if (encode) {
			int rc = encode_one(list);
			pr_info("cannon-vcu: frame result=%d\n", rc);
		}
	} else {
		pr_info_once(
			"cannon-vcu: unknown list layout count=%u first=%u\n",
			list->count, list->op[0]);
	}
	kvfree(list);
	return -EOPNOTSUPP;
}

static int bars(struct packet *p, u32 handle)
{
	static const u8 colors[][3] = { { 235, 128, 128 }, { 210, 16, 146 },
					{ 170, 166, 16 },  { 145, 54, 34 },
					{ 106, 202, 222 }, { 81, 90, 240 },
					{ 41, 240, 110 },  { 16, 128, 128 } };
	struct slot *y, *uv, *bs;
	int i;

	guard(mutex)(&pool_mutex);
	if (used > ARRAY_SIZE(slots) - 3 ||
	    total > pool_limit - y_alloc - uv_alloc - bs_alloc)
		return -ENOMEM;
	y = &slots[used];
	uv = y + 1;
	bs = y + 2;
	for (i = 0; i < 3; i++) {
		struct slot *s = &slots[used];

		s->bytes = i == 2 ? bs_alloc : (i == 1 ? uv_alloc : y_alloc);
		s->cpu = dma_alloc_coherent(pool_dev, s->bytes, &s->addr,
					    GFP_KERNEL);
		if (!s->cpu)
			return -ENOMEM;
		total += s->bytes;
		used++;
	}
	for (i = 0; i < width * ALIGN(height, 32); i++) {
		const u8 *c = colors[(i % width) / (width / 8)];

		((u8 *)y->cpu)[i] = c[0];
		if (i < width * ALIGN(height, 32) / 2)
			((u8 *)uv->cpu)[i] = c[1 + (i & 1)];
	}
	frame_y = y;
	frame_uv = uv;
	frame_bs = bs;
	*p = (struct packet){
		.id = enc_ipi(),
		.len = 64,
		.payload = { 0xc002, handle, y->addr, uv->addr, 0,
			     width * ALIGN(height, 32),
			     width * ALIGN(height, 32) / 2, 0, bs->addr,
			     bs->bytes, 0, 0, 0, U32_MAX, U32_MAX, 0x302 },
	};
	if (header) {
		p->payload[15] = 0x200;
		p->payload[2] = p->payload[3] = p->payload[5] = p->payload[6] =
			0;
	}
	return 0;
}
