// SPDX-License-Identifier: GPL-2.0-only
/* One-shot MT6853 vpud capability exchange. Explicit opt-in for a fixed test frame. */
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
#include "vcu_trace.h"
static_assert(sizeof(struct packet) == 88);
#define SEND _IOW('v', 0, struct packet)
#define RECV _IOWR('v', 10, struct packet)
#define GET_LOG _IOW('v', 11, char[1024])
static void *shared, *shadow;
#include "vdec_test.h"
#include "vdec_live.h"
static unsigned long daemon_base;
static DECLARE_WAIT_QUEUE_HEAD(queue);
static atomic_t sent[2] = { ATOMIC_INIT(0), ATOMIC_INIT(0) };
static u32 instance[2];
static int ready, answered, closed, parsed;
module_param(closed, int, 0444);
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
		pr_info("cannon-vcu: %s H264 instance offset=%lx\n",
			enc ? "enc" : "dec", off);
		return 0;
	}
	if (p->len < 36 || w[0] != (enc ? 0xd004 : 0xb006) || w[1] ||
	    w[4] != (enc ? 0 : 8) || !atomic_read(&sent[enc])) {
		pr_info_ratelimited(
			"cannon-vcu: unexpected id=%d len=%u msg=%x status=%d\n",
			p->id, p->len, w[0], w[1]);
		return -EINVAL;
	}
	/* Never use AP address fields from a user reply as pointers. */
	base = READ_ONCE(daemon_base);
	off = (unsigned long)w[8] - base;
	if (!base || off > SHARED_SIZE - (enc ? 64 : 128) * 12 || (off & 3))
		return -ERANGE;
	for (i = 0; i < (enc ? 64 : 128); i++) {
		u32 *fmt = shared + off + i * 12;
		u32 code = READ_ONCE(fmt[0]);

		if (!code)
			continue;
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
		enc = p.id >= 14;
		if (live && p.id == 2 && p.len >= 16 && p.payload[0] == 0xc000)
			return dec_wait(&p, ptr);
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
				"cannon-vcu: parse=%d flags=%x pic=%ux%u buf=%ux%u size=%u,%u\n",
				p.payload[1], pic[-49], pic[0], pic[1], pic[2],
				pic[3], pic[4], pic[5]);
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
			      READ_ONCE(parsed)) ||
			     (enc && atomic_read(&sent[1]) == 2 &&
			      READ_ONCE(configured)) ||
			     (atomic_read(&sent[enc]) == 1 &&
			      READ_ONCE(instance[enc])))))
		return -ERESTARTSYS;
	if (!atomic_read(&sent[enc]))
		msleep(30);
	if (atomic_cmpxchg(&sent[enc], 0, 1)) {
		if (decode && !enc) {
			int ret;

			if (atomic_cmpxchg(&sent[0], 2, 3) == 2) {
				u8 *vsi = shared + vsi_offset;

				*(u32 *)(vsi + 0x1a34) = 0;
				*(u64 *)(vsi + 0x1ac8) = 0x500;
				*(u64 *)(vsi + 0x1ad0) = 0x600;
				*(u32 *)(vsi + 0x1af0) = 4;
				p = (struct packet){
					.id = 2,
					.len = 24,
					.payload = { 0xa001, instance[0],
						     bars_full_h264_len, SZ_64K,
						     0, 0 }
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
			const u32 config[] = { 6,  1000000, 320, 240, 320, 256,
					       30, 30,	    30,	 0,   9,   0,
					       30, 0,	    1,	 0 };
			unsigned long off = (unsigned long)instance[1] -
					    READ_ONCE(daemon_base);

			if (off > SHARED_SIZE - sizeof(config) ||
			    atomic_cmpxchg(&sent[1], 1, 2) != 1)
				return -EINVAL;
			memcpy(shared + off, config, sizeof(config));
			p = (struct packet){
				.id = 15,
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
			.id = enc ? 15 : 2,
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
		.payload = { enc ? 0xc004 : 0xa006, enc ? 0 : 8, 0x100, 0,
			     0x200, 0 },
	};
	if (init_h264)
		p = (struct packet){
			.id = enc ? 15 : 2,
			.len = 16,
			.payload = { enc ? 0xc000 : 0xa000, 0, 0x100, 0 },
		};
	return copy_to_user(ptr, &p, sizeof(p)) ? -EFAULT : 0;
}

static const struct file_operations ops = {
	.owner = THIS_MODULE,
	.read = read_result,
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
static int __init start(void)
{
	int ret;

	if ((decode &&
	     (!trace_frame || !init_h264 || configure || encode || header)) ||
	    (encode && (!configure || !trace_frame || !init_h264 || header)) ||
	    (live &&
	     (!decode || !init_h264 || !trace_frame || encode || header)))
		return -EINVAL;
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
	if (!ret && live)
		ret = dec_setup();
	if (!ret)
		ret = misc_register(&vcu);
	if (ret) {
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
	misc_deregister(&vcu);
	vfree(shadow);
	if (dec_shutdown())
		pool_close();
	vfree(shared);
}
module_init(start);
module_exit(stop);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon bounded VCU format query, diagnostic only");
