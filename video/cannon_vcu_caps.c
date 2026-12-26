// SPDX-License-Identifier: GPL-2.0-only
/* MT6853 vpud capabilities, preset encoder bootstrap and bounded IDR diagnostics. */
#include <linux/unaligned.h>
#include <linux/compat.h>
#include <linux/delay.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/mm.h>

#include "vcu_pool.h"
#define SHARED_SIZE SZ_512K
struct packet {
	s32 id;
	u32 len;
	u32 payload[20];
};
#include "bars_sample.h"
#include "hevc_sample.h"
static bool hevc_probe;
module_param(hevc_probe, bool, 0400);
static unsigned int dec_ipi(void)
{
	return hevc_probe ? 3 : 2;
}
static bool hevc_encode;
module_param(hevc_encode, bool, 0400);
static unsigned int enc_ipi(void)
{
	return hevc_encode ? 16 : 15;
}
#include "vcu_trace.h"
static_assert(sizeof(struct packet) == 88);
#define SEND _IOW('v', 0, struct packet)
#define RECV _IOWR('v', 10, struct packet)
#define GET_LOG _IOW('v', 11, char[1024])
static void *shared, *shadow;
#include "vdec_test.h"
static int parsed;
module_param(parsed, int, 0444);
#include "vdec_rate.h"
#include "vdec_live.h"
#include "vdec_mdp.h"
#include "hevc_shadow.h"
static unsigned long daemon_base;
static DECLARE_WAIT_QUEUE_HEAD(queue);
static atomic_t sent[2] = { ATOMIC_INIT(0), ATOMIC_INIT(0) };
static u32 instance[2];
static int ready, answered, closed;
#include "vdec_submit.h"
const struct cannon_codec_ops cannon_henc_v1 = { .claim = claim_hevc };
EXPORT_SYMBOL_GPL(cannon_henc_v1);
module_param(closed, int, 0444);
static bool sizes;
module_param(sizes, bool, 0400);

static u32 query_id(bool enc)
{
	return (enc ? 0 : 8) + sizes;
}

static bool configure;
static int configured;
module_param(configure, bool, 0400);
module_param(configured, int, 0444);
static bool init_h264;
module_param(init_h264, bool, 0400);
static DEFINE_MUTEX(lock);
module_param(ready, int, 0444);
module_param(answered, int, 0444);

static int map_shared(struct file *file, struct vm_area_struct *vma)
{
	unsigned long off = vma->vm_pgoff << PAGE_SHIFT;
	unsigned long n = vma->vm_end - vma->vm_start;
	int ret;

	/* Capture VENC setup writes in inert RAM only. No device mappings. */
	if (shadow &&
	    ((!decode && off == 0x17020000 && n == 3 * PAGE_SIZE) ||
	     (decode && off == 0x16000000 && n == SZ_256K)) &&
	    (vma->vm_flags & VM_SHARED) && !(vma->vm_flags & VM_EXEC)) {
		vm_flags_clear(vma, VM_MAYEXEC);
		vma->vm_pgoff = 0;
		if (live)
			return dec_map(vma);
		return remap_vmalloc_range(vma, shadow, 0);
	}
	if (init_h264 &&
	    ((off > 0x40000000 && off <= 0x40040000) || off >> 32 == 2 ||
	     off >> 32 == 4 || off >> 32 == 8) &&
	    (vma->vm_flags & VM_SHARED) && !(vma->vm_flags & VM_EXEC))
		return pool_map(vma, lower_32_bits(off));
	if ((off != 0x80000000 && off != 0x88000000) || n > SHARED_SIZE ||
	    !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC)) {
		pr_info_ratelimited(
			"cannon-vcu: denied map offset %lx size %lx\n", off, n);
		return -EPERM;
	}
	vm_flags_clear(vma, VM_MAYEXEC);
	vma->vm_pgoff = 0;
	ret = remap_vmalloc_range(vma, shared, 0);
	if (!ret && off == 0x88000000)
		WRITE_ONCE(daemon_base, vma->vm_start);
	return ret;
}

static long reply(const struct packet *p)
{
	const u32 *w = p->payload;
	int enc = p->id >= 14;
	unsigned long base, off;
	int i, count = 0;
	u32 stride = sizes ? 36 : 12;

	if (p->len > sizeof(p->payload))
		return -EINVAL;
	if (!p->id && p->len >= 4) {
		WRITE_ONCE(ready, w[0] == 1);
		pr_info("cannon-vcu: init=%u len=%u\n", w[0], p->len);
		wake_up_interruptible(&queue);
		return 0;
	}
	if (READ_ONCE(answered) & BIT(enc))
		return -EALREADY;
	if (init_h264) {
		if (p->len < 20 || w[0] != (enc ? 0xd000 : 0xb000) || w[1] ||
		    w[2] != 0x100 || w[3]) {
			pr_info_ratelimited(
				"cannon-vcu: init failed id=%d len=%u msg=%x status=%d\n",
				p->id, p->len, w[0], w[1]);
			return -EINVAL;
		}
		base = READ_ONCE(daemon_base);
		off = (unsigned long)w[4] - base;
		if (!base || off >= SHARED_SIZE || (off & 3))
			return -ERANGE;
		mutex_lock(&lock);
		answered |= BIT(enc);
		mutex_unlock(&lock);
		pr_info("cannon-vcu: %s instance ipi=%d offset=%lx\n",
			enc ? "enc" : "dec", p->id, off);
		return 0;
	}
	if (p->len < 36 || w[0] != (enc ? 0xd004 : 0xb006) || w[1] ||
	    w[4] != query_id(enc) || !atomic_read(&sent[enc])) {
		pr_info_ratelimited(
			"cannon-vcu: unexpected id=%d len=%u msg=%x status=%d\n",
			p->id, p->len, w[0], w[1]);
		return -EINVAL;
	}
	/* Never use AP address fields from a user reply as pointers. */
	base = READ_ONCE(daemon_base);
	off = (unsigned long)w[8] - base;
	if (!base || off > SHARED_SIZE - (enc ? 64 : 128) * stride || (off & 3))
		return -ERANGE;
	for (i = 0; i < (enc ? 64 : 128); i++) {
		u32 *fmt = shared + off + i * stride;
		u32 code = READ_ONCE(fmt[0]);

		if (!code || code == U32_MAX)
			continue;
		if (sizes) {
			pr_info("cannon-vcu: sizes %s %p4cc profile=%x level=%x w=%u..%u/%u h=%u..%u/%u\n",
				enc ? "enc" : "dec", &code, fmt[1], fmt[2],
				fmt[3], fmt[4], fmt[5], fmt[6], fmt[7], fmt[8]);
			count++;
			continue;
		}
		if (!enc || READ_ONCE(fmt[1]) == 1)
			pr_info("cannon-vcu: %s %p4cc type=%u planes=%u\n",
				enc ? "enc" : "dec", &code, READ_ONCE(fmt[1]),
				READ_ONCE(fmt[2]));
		count++;
	}
	if (!count)
		return -ENODATA;
	mutex_lock(&lock);
	answered |= BIT(enc);
	mutex_unlock(&lock);
	pr_info_ratelimited("cannon-vcu: %s %d formats\n", enc ? "enc" : "dec",
			    count);
	return 0;
}

static long vcu_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *ptr = (void __user *)arg;
	struct packet p;
	int enc;

	if (live && cmd == _IO('v', 0xf0))
		return arm_mv();
	if (init_h264 && (cmd == _IOWR('v', 4, struct mem_req) ||
			  cmd == _IOWR('v', 5, struct mem_req))) {
		struct mem_req r;
		unsigned int i;

		if (copy_from_user(&r, ptr, sizeof(r)))
			return -EFAULT;
		guard(mutex)(&pool_mutex);
		for (i = 0; i < used; i++)
			if (!slots[i].retired && r.iova == slots[i].addr &&
			    r.len <= slots[i].bytes) {
				dma_mb();
				return 0;
			}
		return -EINVAL;
	}
	if (trace_frame && cmd == _IOW('v', 9, u32[4]))
		return wait_event_interruptible(queue, false);
	if (init_h264 && (cmd == ALLOC || cmd == RELEASE || cmd == PAGE_REQ ||
			  cmd == PAGE_RELEASE))
		return pool_request(cmd, ptr);
	if (trace_frame && cmd == SUBMIT) {
		trace_commands(ptr);
		return wait_event_interruptible(queue, false);
	}
	if (cmd == GET_LOG)
		return wait_event_interruptible(queue, false);
	if (cmd != SEND && cmd != RECV) {
		pr_info_ratelimited("cannon-vcu: unsupported ioctl %#x\n", cmd);
		return -ENOTTY;
	}
	if (copy_from_user(&p, ptr, sizeof(p)))
		return -EFAULT;
	if (p.id < 0 || p.id >= 24)
		return -EINVAL;
	if (cmd == SEND) {
		int ret;

		pr_info_ratelimited(
			"cannon-vcu: reply id=%d msg=%x status=%d len=%d task=%s\n",
			p.id, p.payload[0], p.payload[1], p.len, current->comm);
		if (!p.id)
			return reply(&p);
		if (hevc_probe && (p.id != dec_ipi() || p.len < 8))
			return -EINVAL;
		enc = p.id >= 14;
		if (live && p.id == 2 && p.len >= 16 && p.payload[0] == 0xc000) {
			ret = dec_wait(&p, ptr);
			if (m2m_decode && (ret || p.payload[1]))
				cancel_decode();
			return ret;
		}
		if (live && p.id == 2 &&
		    (p.payload[0] == 0xc003 || p.payload[0] == 0xc004))
			return 0;
		if (decode && p.payload[0] == 0xb001 &&
		    (unsigned long)instance[0] - daemon_base <
			    SHARED_SIZE - 0x3700) {
			u32 *pic = shared +
				   ((unsigned long)instance[0] - daemon_base) +
				   0x1af8;

			pr_info_ratelimited(
				"cannon-vcu: parse=%d flags=%x pic=%ux%u buf=%ux%u size=%u,%u layout=%x fmt=%x\n",
				p.payload[1], pic[-49], pic[0], pic[1], pic[2],
				pic[3], pic[4], pic[5], pic[13], pic[14]);
			if ((m2m_decode || frames) && live) {
				unsigned int n = READ_ONCE(delivered);
				if (p.id != 2 || p.len < 16 || p.payload[1] ||
				    p.payload[2] != 0x100 ||
				    !dec_layout_ok(pic, !READ_ONCE(parsed)) ||
				    (pic[13] & 7) || n >= decode_limit()) {
					if (m2m_decode) {
						WRITE_ONCE(cancelled, true);
						wake_up_all(&queue);
					}
					return wait_event_interruptible(queue, false);
				}
				if (READ_ONCE(parsed)) {
					if (READ_ONCE(completed) != n + 1 ||
					    pic[-49] ||
					    atomic_cmpxchg(&sent[0], 3, 4) != 3)
						return 0;
					dma_rmb();
					if (!m2m_decode)
						deliver_mt21(n);
					if (m2m_decode || n + 1 == frames)
						dec_elapsed_us =
							(ktime_get_ns() -
							 dec_start_ns) /
							1000;
					smp_store_release(&delivered, n + 1);
					if (m2m_decode)
						wake_up_all(&queue);
					if (n + 1 == decode_limit())
						return wait_event_interruptible(
							queue, false);
					atomic_set(&sent[0], 2);
					wake_up_interruptible(&queue);
					return 0;
				}
			}
			if (hevc_probe && (p.len < 16 || p.payload[2] != 0x100 ||
					   !dec_layout_ok(pic, true) || (pic[13] & 7))) {
				return wait_event_interruptible(queue, false);
			}
			if (hevc_probe && READ_ONCE(parsed) && !p.payload[1])
				WRITE_ONCE(hevc_refs, check_hevc_refs());
			if (!p.payload[1] && !READ_ONCE(parsed)) {
				WRITE_ONCE(parsed, 1);
				wake_up_interruptible(&queue);
				msleep(10);
				return 0;
			}
			return wait_event_interruptible(queue, false);
		}
		if (trace_frame && p.payload[0] == 0xd005) {
			if (READ_ONCE(captured))
				return wait_event_interruptible(queue, false);
			if (p.payload[1])
				return wait_event_interruptible(queue, false);
			msleep(10);
			return 0;
		}
		if (configure && p.payload[0] == 0xd001 && enc && p.len >= 16 &&
		    p.payload[2] == 0x100 && atomic_read(&sent[1]) == 2) {
			pr_info_once("cannon-vcu: config status=%d len=%u\n",
				     p.payload[1], p.len);
			WRITE_ONCE(configured, p.payload[1] ? -1 : 1);
			wake_up_interruptible(&queue);
			msleep(2);
			return 0;
		}
		if (init_h264 && p.payload[0] == (enc ? 0xd003 : 0xb003) &&
		    p.len >= 16 && !p.payload[1] && p.payload[2] == 0x100 &&
		    (READ_ONCE(answered) & BIT(enc))) {
			mutex_lock(&lock);
			closed |= BIT(enc);
			mutex_unlock(&lock);
			pr_info("cannon-vcu: %s instance closed\n",
				enc ? "enc" : "dec");
			return wait_event_interruptible(queue, false);
		}
		ret = reply(&p);
		if (ret == -EALREADY) {
			msleep(5);
			return 0;
		}
		if (ret || !init_h264)
			return wait_event_interruptible(queue, false);
		WRITE_ONCE(instance[enc], p.payload[4]);
		wake_up_interruptible(&queue);
		return 0;
	}
	enc = p.id >= 14;
	if (trace_frame && enc == decode)
		return wait_event_interruptible(queue, false);
	if (wait_event_interruptible(
		    queue,
		    READ_ONCE(ready) &&
			    (!atomic_read(&sent[enc]) ||
			     (decode && !enc && atomic_read(&sent[0]) == 2 &&
			      READ_ONCE(parsed) && access_unit_ready()) ||
			     (enc && atomic_read(&sent[1]) == 2 &&
			      READ_ONCE(configured)) ||
			     (atomic_read(&sent[enc]) == 1 &&
			      READ_ONCE(instance[enc]) && access_unit_ready()))))
		return -ERESTARTSYS;
	if (!atomic_read(&sent[enc]))
		msleep(30);
	if (atomic_cmpxchg(&sent[enc], 0, 1)) {
		if (decode && !enc) {
			int ret;

			if (atomic_cmpxchg(&sent[0], 2, 3) == 2) {
				u8 *vsi = shared + vsi_offset;

				if (frames || m2m_decode) {
					if (delivered && dec_rearm()) {
						if (m2m_decode)
						cancel_decode();
					pr_err("cannon-vcu: rearm failed\n");
						return wait_event_interruptible(
							queue, false);
					}
					ret = prepare_picture(delivered);
					if (ret) {
						if (m2m_decode)
							cancel_decode();
						return ret;
					}
					if (!delivered)
						dec_start_ns = ktime_get_ns();
				} else {
					*(u32 *)(vsi + 0x1a34) = 0;
					*(u64 *)(vsi + 0x1ac8) = 0x500;
					*(u64 *)(vsi + 0x1ad0) = 0x600;
					*(u32 *)(vsi + 0x1af0) = 4;
				}
				p = (struct packet){
					.id = dec_ipi(),
					.len = 24,
					.payload = { 0xa001, instance[0],
						     dec_len, dec_block, 0, 0 }
				};
				return copy_to_user(ptr, &p, sizeof(p)) ?
					       -EFAULT :
					       0;
			}
			if (atomic_cmpxchg(&sent[0], 1, 2) != 1)
				return -EAGAIN;
			ret = start_decode(&p, instance[0],
					   (unsigned long)instance[0] -
						   daemon_base);
			if (ret)
				return ret;
			return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
		}
		if (configure && enc && !READ_ONCE(configured)) {
			const u32 config[] = { 6,
					       rate,
					       width,
					       height,
					       width,
					       ALIGN(height, 32),
					       30,
					       30,
					       30,
					       hevc_encode ? 2 : 0,
					       hevc_encode ? (height == 2160 ? 16 :
							      height == 1080 ? 10 : 8) :
					       height == 2160 ? 15 :
					       height == 1080 ? 11 :
								9,
					       0,
					       30,
					       0,
					       1,
					       0 };
			unsigned long off = (unsigned long)instance[1] -
					    READ_ONCE(daemon_base);

			if (off > SHARED_SIZE - sizeof(config) ||
			    atomic_cmpxchg(&sent[1], 1, 2) != 1)
				return -EINVAL;
			memcpy(shared + off, config, sizeof(config));
			p = (struct packet){
				.id = enc_ipi(),
				.len = 48,
				.payload = { 0xc001, instance[1], 0, 0 },
			};
			return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
		}
		if (trace_frame && enc && configured == 1 &&
		    atomic_cmpxchg(&sent[1], 2, 4) == 2) {
			unsigned long off = (unsigned long)instance[1] -
					    READ_ONCE(daemon_base);
			const u64 tokens[2] = { 0x300, header ? 0 : 0x400 };
			int ret = bars(&p, instance[1]);
			if (off > SHARED_SIZE - 0x7a8)
				return -EINVAL;
			memcpy(shared + off + 0x798, tokens, sizeof(tokens));

			if (ret)
				return ret;
			return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
		}
		if (!READ_ONCE(instance[enc]) ||
		    atomic_xchg(&sent[enc], 3) == 3)
			return -EAGAIN;
		p = (struct packet){
			.id = enc ? enc_ipi() : dec_ipi(),
			.len = 8,
			.payload = { enc ? 0xc003 : 0xa003,
				     READ_ONCE(instance[enc]) },
		};
		return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
	}
	/* Opaque nonzero cookies, never kernel addresses. */
	p = (struct packet){
		.id = enc ? 14 : 1,
		.len = 24,
		.payload = { enc ? 0xc004 : 0xa006, query_id(enc), 0x100, 0,
			     0x200, 0 },
	};
	if (init_h264)
		p = (struct packet){
			.id = enc ? enc_ipi() : dec_ipi(),
			.len = 16,
			.payload = { enc ? 0xc000 : 0xa000, 0, 0x100, 0 },
		};
	return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
}

/* Only transfer ownership after vpud and all its mappings are gone. */
static int vcu_open(struct inode *inode, struct file *file)
{
	guard(mutex)(&pool_mutex);
	if (lazy_decode && smp_load_acquire(&activated) != 1)
		return -EAGAIN;
	if (claimed)
		return -EBUSY;
	users++;
	return 0;
}

static int vcu_release(struct inode *inode, struct file *file)
{
	guard(mutex)(&pool_mutex);
	users--;
	return 0;
}

static const struct file_operations ops = {
	.open = vcu_open,
	.release = vcu_release,
	.owner = THIS_MODULE,
	.read = read_result,
	.write = upload_frames,
	.mmap = map_shared,
	.unlocked_ioctl = vcu_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};
static struct miscdevice vcu = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "cannon-vcu-test",
	.fops = &ops,
	.mode = 0600,
};
#include "hevc_fetch.h"
#include "hevc_stream.h"
#include "vp9_frame.h"
#include "vp9_stream.h"
#include "vp8_frame.h"
#include "vp8_stream.h"
#include "mpeg_frame.h"
#include "mpeg_stream.h"

static int legacy_init(unsigned int pool_size)
{
	int ret;

	if (vp9_stream || inter || live || hevc_probe || init_h264 || configure || encode || decode ||
	    m2m_decode || frames || uhd_clock || stock_clock || hevc_stream || hevc_fetch ||
	    hevc_frame || hevc_repeat != 1 || height != 240)
		return -EINVAL;
	vcore_uv = read_core_uv();
	if (vcore_uv < DEC_OPP1_MIN_UV)
		return -EAGAIN;
	ret = pool_open();
	if (ret)
		return ret;
	mv_size = pool_size;
	ret = dec_setup();
	if (ret) {
		pool_close();
		return ret;
	}
	if (mdp && mdp_open())
		pr_info("cannon-vcu: legacy decoder using CPU conversion\n");
	return 0;
}

static int __init start(void)
{
	int ret;

	if (hevc_encode && (!configure || !trace_frame || !init_h264 || encode ||
			    decode || live || header || frames || vp8_stream || vp9_stream ||
			    hevc_stream || hevc_fetch))
		return -EINVAL;
	if (mpeg_stream) {
		if (vp8_stream || hevc_encode ||
		    (mpeg_stream != 2 && mpeg_stream != 4 && mpeg_stream != 263))
			return -EINVAL;
		return legacy_init(MPG_POOL);
	}
	if (vp8_stream)
		return legacy_init(VP8_POOL);
	if (vp9_stream)
		return vp9_init();
	if (hevc_stream) {
		if (hevc_fetch || hevc_frame || hevc_repeat != 1)
			return -EINVAL;
		hevc_fetch = hevc_frame = true;
	}
	if (hevc_fetch) {
		ret = hevc_fetch_init();
		if (!ret && hevc_stream && mdp && mdp_open())
			pr_info("cannon-mdp: unavailable, using CPU conversion\n");
		return ret;
	}
	if (hevc_frame)
		return -EINVAL;
	if (hevc_probe && (!decode || live || m2m_decode || frames || height != 240))
		return -EINVAL;
	if (negotiate && (!lazy_decode || height != 240))
		return -EINVAL;
	if (lazy_decode && !m2m_decode)
		return -EINVAL;
	if ((inter && !m2m_decode) || (m2m_decode && (!live || frames > INT_MAX)) ||
	    (uhd_clock && (!live || !stock_clock || (!negotiate && height != 2160))) ||
	    (sizes && init_h264) ||
	    (decode &&
	     (!trace_frame || !init_h264 || configure || encode || header)) ||
	    (encode && (!configure || !trace_frame || !init_h264 || header)) ||
	    (live &&
	     (!decode || !init_h264 || !trace_frame || encode || header)))
		return -EINVAL;
	if (height != 240 && !(live && (frames || m2m_decode)) &&
	    (!trace_frame || !init_h264 || !configure || decode || encode ||
	     frames))
		return -EINVAL;
	if (stock_clock)
		vcore_uv = read_core_uv();
	ret = select_profile();
	if (ret)
		return ret;
	if (live)
		select_decode_profile();
	shared = vmalloc_user(SHARED_SIZE);
	if (!shared)
		return -ENOMEM;
	if (init_h264) {
		shadow = vmalloc_user(decode ? SZ_256K : 3 * PAGE_SIZE);
		if (!shadow) {
			vfree(shared);
			return -ENOMEM;
		}
	}
	ret = init_h264 ? pool_open() : 0;
	if (!ret && live && !lazy_decode)
		ret = dec_setup();
	if (!ret && (frames || m2m_decode)) {
		if ((!encode && !live) ||
		    (!m2m_decode && frames > (live ? DEC_BATCH_MAX : BATCH_MAX)))
			ret = -EINVAL;
		else {
			upload_limit = m2m_decode ?
					       0 :
					       frames * (live ? dec_block :
								NV12_BYTES);
			input_frames =
				vzalloc(negotiate ? SZ_1M :
						m2m_decode ? dec_block : upload_limit);
			if (!m2m_decode)
				encoded_frames = vzalloc(
					live ? frames * MT21_FRAME : SZ_8M);
			if (!input_frames || (!m2m_decode && !encoded_frames))
				ret = -ENOMEM;
		}
	}
	/* Eager mode reserves all banks before publishing the device. */
	if (!ret && m2m_decode && !lazy_decode)
		ret = reserve_decode_banks();
	init_copies();
	if (!ret)
		ret = misc_register(&vcu);
	if (!ret && m2m_decode && !lazy_decode && mdp)
		mdp_open();
	if (ret) {
		vfree(input_frames);
		vfree(encoded_frames);
		vfree(shadow);
		dec_shutdown();
		pool_close();
	}
	if (ret)
		vfree(shared);
	return ret;
}
static void __exit stop(void)
{
	if (hevc_fetch || vp9_stream || vp8_stream || mpeg_stream) {
		mdp_report();
		if (dec_shutdown())
			pool_close();
		return;
	}
	misc_deregister(&vcu);
	put_pid(decoder_client);
	drain_copies();
	mdp_report();
	vfree(input_frames);
	vfree(encoded_frames);
	vfree(shadow);
	if (dec_shutdown())
		pool_close();
	vfree(shared);
}
module_init(start);
module_exit(stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon VCU capability and H.264 preset diagnostic");
