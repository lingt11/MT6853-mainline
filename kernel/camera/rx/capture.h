/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/interrupt.h>
#include "../rx/shot.h"

extern int cannon_mt6853_camsv_quiesce(void __iomem *, void __iomem *, unsigned int);
#define SHOT_ERR (BIT(4) | BIT(5) | BIT(16) | BIT(17))
#define SHOT_DONE BIT(11)
#define SHOT_SOF BIT(6)
struct shot_irq {
	struct completion done;
	void __iomem *sv;
	u32 seen, limit, sof, finished;
	u32 slot[3];
	raw_spinlock_t ring_lock;
	u32 writing, ready, held, sequence;
	u64 ready_ns;
	u64 stamp[2];
	u64 first_ns, last_ns, max_gap;
	int result;
};

/* IRQ and consumer exchange ownership under ring_lock. When DIP is
 * slow, recycle the previous unclaimed frame, never its input slot.
 */
static void shot_rotate(struct shot_irq *q)
{
	u32 next, addr;

	guard(raw_spinlock)(&q->ring_lock);
	next = (q->writing + 1) % 3;
	if (next == q->held)
		next = (next + 1) % 3;
	addr = q->slot[next];
	writel(addr, q->sv + 0x420);
	writel(0x15, q->sv + 0x10);
	writel(0x40000015, q->sv + 0x10);
	if (readl(q->sv + 0x420) != addr) {
		writel(0, q->sv + 0x134);
		writel(0, q->sv + 0x18);
		q->result = -EIO;
		return;
	}
	q->ready = q->writing;
	q->ready_ns = q->last_ns;
	q->sequence = q->finished;
	q->writing = next;
}

static irqreturn_t shot_interrupt(int irq, void *data)
{
	struct shot_irq *q = data;
	u32 st = readl(q->sv + 0x1c);
	bool started = q->seen & SHOT_SOF;

	q->seen |= st;
	if (q->limit) {
		if (st & SHOT_SOF) {
			u64 now = ktime_get_ns();

			if (!q->sof)
				q->first_ns = now;
			else
				q->max_gap = max(q->max_gap, now - q->last_ns);
			q->last_ns = now;
			WRITE_ONCE(q->stamp[q->sof & 1], now);
			if (++q->sof >= q->limit)
				writel(0, q->sv + 0x134);
		}
		if ((st & SHOT_ERR) || q->sof > q->limit ||
		    ((st & SHOT_DONE) && q->sof != q->finished + 1)) {
			writel(0, q->sv + 0x134);
			writel(0, q->sv + 0x18);
			q->result = -EIO;
			complete(&q->done);
		} else if (st & SHOT_DONE) {
			q->finished++;
			q->result = 0;
			/* Stage the next base in blanking, never mid-frame. */
			if (q->slot[2]) {
				shot_rotate(q);
			} else if (q->slot[1] && q->finished < q->limit) {
				u32 addr = q->slot[q->finished & 1];

				writel(addr, q->sv + 0x420);
				writel(0x15, q->sv + 0x10);
				writel(0x40000015, q->sv + 0x10);
				if (readl(q->sv + 0x420) != addr) {
					writel(0, q->sv + 0x134);
					writel(0, q->sv + 0x18);
					q->result = -EIO;
				}
			}
			complete(&q->done);
		}
		return IRQ_HANDLED;
	}
	if (st & SHOT_SOF)
		writel(0, q->sv + 0x134);
	if ((st & SHOT_ERR) || (started && (st & SHOT_SOF)) || (st & SHOT_DONE)) {
		writel(0, q->sv + 0x134);
		writel(0, q->sv + 0x18);
		readl(q->sv + 0x18);
		q->result = started && (st & SHOT_DONE) &&
			    !(st & (SHOT_ERR | SHOT_SOF)) ? 0 : -EIO;
		complete(&q->done);
	}
	return IRQ_HANDLED;
}

struct shot_mode {
	u32 width, height, pitch, stride_flags, count;
	bool drop_late;
	int (*consume)(struct device *, struct cam_shot *, struct i2c_adapter *,
		       u16, u32, u64);
	u16 addr;
	bool dual;
	int (*deliver)(const u8 *src, u32 pitch, u32 bytes, u32 rows);
	int (*publish)(u32 frame, u64 stamp);
	int (*meter)(struct i2c_adapter *ad, u16 addr, u32 frame);
	bool *quarantined;
	int (*idle)(struct i2c_adapter *, u16);
	int (*check)(struct i2c_adapter *, u16);
	int (*stream)(struct i2c_adapter *, u16, bool);
};

static int deliver_still(struct device *dev, struct cam_shot *s, const struct shot_mode *m)
{
	u8 *p = s->buf + SHOT_PAD;
	size_t size = m->pitch * m->height;
	u32 bytes = m->width * 5 / 4;
	int rows = 0, zero = 0;

	dma_rmb();
	if (memchr_inv(s->buf, 0xa5, SHOT_PAD) ||
	    memchr_inv(p + size, 0xa5, s->capacity - size + SHOT_PAD))
		return -EOVERFLOW;
	for (u32 i = 0; i < m->height; i++) {
		u8 *line = p + i * m->pitch;

		if (memchr_inv(line + bytes, 0xa5, m->pitch - bytes))
			return -EOVERFLOW;
		rows += !!memchr_inv(line, 0xa5, bytes);
		zero += !memchr_inv(line, 0, bytes);
	}
	if (rows != m->height || zero == m->height)
		return -ENODATA;
	return m->deliver(p, m->pitch, bytes, m->height);
}

extern void cannon_ddr_camera(u32 pitch, u32 height);

static int capture_mode(struct device *dev, struct i2c_adapter *ad, void __iomem *sv,
			void __iomem *r, const struct shot_mode *m)
{
	struct device *owner;
	struct module *mod;
	struct cam_shot *s;
	struct shot_irq q = { .sv = sv, .limit = m->count, .result = -ETIMEDOUT };
	int ret = -ENODEV, irq, stop, idle;
	u32 addr, frames, en;
	bool keep = false, stopped = false;
	u32 expected = (m->height << 16) | m->width;
	u32 bytes = m->width * 5 / 4;
	u32 stride = m->stride_flags | m->pitch;
	u32 sen = m->dual ? 0x10002 : 0x10000;

	owner = bus_find_device_by_name(&platform_bus_type, NULL, "1a092000.camera");
	if (!owner)
		return ret;
	if (!device_trylock(owner))
		goto put;
	if (!owner->driver || strcmp(owner->driver->name, "cannon-map"))
		goto unlock;
	mod = owner->driver->owner;
	s = dev_get_drvdata(owner);
	if (!s || s->used || !try_module_get(mod))
		goto unlock;
	if (!m->pitch || m->pitch < bytes || !m->height || m->height > SHOT_LARGE / m->pitch)
		goto release;
	cannon_ddr_camera(m->pitch, m->height);
	ret = cannon_alloc_ring(owner, s, (size_t)m->pitch * m->height,
				m->consume ? 3 : m->count && m->width == 4000 ? 2 : 1);
	if (ret)
		goto release;
	ret = -EIO;
	if (s->alternate) {
		if (m->consume) {
			q.slot[2] = lower_32_bits(s->alternate->alternate->dma + SHOT_PAD);
			q.held = U32_MAX;
			raw_spin_lock_init(&q.ring_lock);
		}
		q.slot[0] = lower_32_bits(s->dma + SHOT_PAD);
		q.slot[1] = lower_32_bits(s->alternate->dma + SHOT_PAD);
	}
	s->used = true;
	irq = platform_get_irq(to_platform_device(owner), 0);
	if (irq < 0 || (readl(s->larb + 0x398) & 0xff01) != 1 ||
	    readl(s->larb) || readl(s->larb + 0x298) || readl(sv + 0x420) ||
	    readl(sv + 0x428) || readl(sv + 0x134) || readl(sv + 0x18) ||
	    readl(sv + 0x10) != 0x40000001 || readl(sv + 0xa00) ||
	    (m->idle ? m->idle(ad, m->addr) : read_byte(ad, m->addr, 0x0100)) || m->check(ad, m->addr))
		goto release;
	ret = cannon_mt6853_camsv_quiesce(sv, s->larb, 3);
	dev_info(dev, "CAMSV shot preflight=%d reset=%08x\n", ret, readl(sv + 0x20));
	if (ret)
		goto release;
	init_completion(&q.done);
	ret = request_irq(irq, shot_interrupt, IRQF_NO_AUTOEN, "cannon-capture", &q);
	if (ret)
		goto release;
	addr = lower_32_bits(s->dma + SHOT_PAD);
	frames = readl(sv + 0x16c) >> 16;
	dma_wmb();
	writel(5, sv + 0x10);
	writel(0, sv + 0x800); /* Pixel data only, no separate frame header. */
	change_field(sv + 0x14, 31, 1);
	writel(0x8005, sv + 0x30);
	change_field(sv + 0x4c, 0x7f, m->dual ? 0x29 : 9);
	change_field(sv + 0x2d0, 0xe0000, 0xe0000);
	writel(m->width << 16, sv + 0x138);
	writel(m->height << 16, sv + 0x13c);
	writel(sen, sv + 0x130);
	writel(bytes - 1, sv + 0x430);
	writel(m->height - 1, sv + 0x434);
	writel(stride, sv + 0x438);
	/* CAMSV3: 0x300 produced four zero lines per six. */
	writel(0x80000100, sv + 0x43c);
	writel(0x00800060, sv + 0x440);
	writel(0x00400020, sv + 0x444);
	writel(0, sv + 0x448);
	writel(0, sv + 0x428);
	writel(addr, sv + 0x420);
	writel(0x40000005, sv + 0x10);
	ret = -EIO;
	if (readl(sv + 0x800) || readl(sv + 0x420) != addr || readl(sv + 0x428) ||
	    readl(sv + 0x448) != (0) ||
	    readl(sv + 0x430) != bytes - 1 || readl(sv + 0x434) != m->height - 1 ||
	    readl(sv + 0x438) != stride || readl(sv + 0x134) ||
	    (readl(sv + 0x10) & 31) != 5)
		goto finish;
	readl(sv + 0x1c);
	enable_irq(irq);
	writel(0x40000015, sv + 0x10);
	writel(0, sv + 0x800);
	writel(0x15, sv + 0x10);
	writel(0x40000015, sv + 0x10);
	writel(sen | 1, sv + 0x130);
	ret = m->stream(ad, m->addr, true);
	if (!ret && m->check(ad, m->addr))
		ret = -EIO;
	if (!ret) {
		/* Settle exposure with the viewfinder gate closed. */
		msleep(m->count && m->width == 4000 ? 250 : 120);
		if (m->check(ad, m->addr) ||
		    readl(r + 0x558) != expected || readl(sv + 0x134)) {
			ret = -EIO;
		} else {
			frames = readl(sv + 0x16c) >> 16;
			readl(sv + 0x1c);
			writel(0x31871, sv + 0x18);
			writel(1, sv + 0x134);
		}
	}
	if (!ret && m->count) {
		u32 slack = !!s->alternate;
		u32 late = 0;

		for (u32 i = 1; i <= m->count; i++) {
			u64 stamp;
			struct cam_shot *slot = slack && !(i & 1) ? s->alternate : s;
			u8 *pixels = slot->buf + SHOT_PAD;

			if (!wait_for_completion_timeout(&q.done, msecs_to_jiffies(m->width == 4000 ? 250 : 150))) {
				ret = -ETIMEDOUT;
				break;
			}
			ret = READ_ONCE(q.result);
			if (q.slot[2]) {
				u32 index;

				if (ret)
					break;
				scoped_guard(raw_spinlock_irqsave, &q.ring_lock) {
					index = q.sequence == i ? q.ready : U32_MAX;
					if (index != U32_MAX) {
						q.held = index;
						stamp = q.ready_ns;
					}
				}
				if (index == U32_MAX)
					continue;
				slot = index == 0 ? s : index == 1 ?
					s->alternate : s->alternate->alternate;
				dma_rmb();
				if (i <= 3 && !memchr_inv(slot->buf + SHOT_PAD, 0xa5, 4096))
					ret = -ENODATA;
				else
					ret = m->consume(owner, slot, ad, m->addr, i, stamp);
				if (ret == -EHWPOISON) {
					keep = true;
					*m->quarantined = true;
					break;
				}
				scoped_guard(raw_spinlock_irqsave, &q.ring_lock)
					q.held = U32_MAX;
				if (ret == -ECANCELED) {
					stopped = true;
					ret = 0;
					break;
				}
				if (ret)
					break;
				continue;
			}
			/* Discard a frame if its slot has already been reused.
			 * Consume one completion per frame, never publish a torn copy.
			 */
			if (!ret && m->drop_late && READ_ONCE(q.sof) > i + slack && ++late < 12)
				continue;
			if (ret || READ_ONCE(q.sof) > i + slack) {
				ret = ret ?: -EOVERFLOW;
				break;
			}
			stamp = READ_ONCE(q.stamp[(i - 1) & 1]);
			dma_rmb();
			/* Refuse to publish an unwritten alternate mapping. */
			if (slack && i <= 2 && !memchr_inv(pixels, 0xa5, 4096)) {
				ret = -ENODATA;
				break;
			}
			ret = m->deliver(pixels, m->pitch, bytes, m->height);
			dma_rmb();
			if (!ret && READ_ONCE(q.sof) > i + slack) {
				if (m->drop_late && ++late < 12)
					continue;
				ret = -EOVERFLOW;
			}
			late = 0;
			if (ret == -ECANCELED) {
				stopped = true;
				ret = 0;
				break;
			}
			if (!ret)
				ret = m->publish(i, stamp);
			if (!ret && m->meter && i + 2 < m->count)
				ret = m->meter(ad, m->addr, i);
			if (ret)
				break;
		}
	} else if (!ret)
		ret = wait_for_completion_timeout(&q.done, msecs_to_jiffies(90)) ?
			q.result : -ETIMEDOUT;
	writel(0, sv + 0x134);
	writel(0, sv + 0x18);
	disable_irq(irq);
	dev_info(dev, "CAMSV shot st=%08x larb=%08x out=%08x fmt=%08x\n", readl(sv + 0x16c), readl(s->larb), readl(s->larb + 0x298), readl(sv + 0x4c));
	readl_poll_timeout(sv + 0x16c, en, (en & 0x3f00) == 0x100, 100, 50000);
	if (!ret)
		ret = readl_poll_timeout(r + 0x558, en, en == expected &&
				readl(r + 0xd30) == en, 200, 80000);
	stop = m->stream(ad, m->addr, false);
	if (stop == -ETIMEDOUT || stop == -EAGAIN) {
		usleep_range(2000, 3000);
		stop = m->stream(ad, m->addr, false);
	}
	msleep(40);
	frames = ((readl(sv + 0x16c) >> 16) - frames) & 255;
	dev_info(dev, "CAMSV shot irq=%08x frames=%u ret=%d stop=%d\n", q.seen, frames, ret, stop);
	if (m->count)
		dev_info(dev, "HD sof=%u done=%u span_us=%llu gap_us=%llu err=%d\n",
			 q.sof, q.finished, (q.last_ns - q.first_ns) / 1000, q.max_gap / 1000, ret);
	if (stop || (m->idle ? m->idle(ad, m->addr) : read_byte(ad, m->addr, 0x0100)) ||
	    (!ret && !stopped && frames != ((m->count ?: 1) & 255)))
		ret = -EIO;
finish:
	free_irq(irq, &q);
	idle = cannon_mt6853_camsv_quiesce(sv, s->larb, 3);
	en = readl(sv + 0x10);
	if (!idle) {
		writel(en & ~BIT(4), sv + 0x10);
		change_field(sv + 0x800, 1, 0);
		writel(0, sv + 0x420);
		msleep(5);
		/* Allow the last outstanding write to drain without reissuing
		 * the reset. Keep the complete ring pinned on any ambiguity. */
		if (readl_poll_timeout(s->larb, addr, !addr && !readl(s->larb + 0x298),
				       100, 50000) ||
		    (readl(sv + 0x10) & BIT(4)) || readl(sv + 0x420) ||
		    readl(sv + 0x134) || readl(s->larb) || readl(s->larb + 0x298))
			idle = -EBUSY;
	}
	dev_info(dev, "CAMSV shot drain=%d module=%08x result=%d\n", idle, en, ret);
	if (idle) {
		keep = true;
		if (m->quarantined)
			*m->quarantined = true;
		ret = idle;
		dev_err(dev, "CAMSV retaining DMA mapping until reboot\n");
	} else if (!ret) {
		if (m->count) {
			size_t used = m->pitch * m->height;

			for (; s; s = s->alternate)
				if (memchr_inv(s->buf, 0xa5, SHOT_PAD) ||
				    memchr_inv(s->buf + SHOT_PAD + used, 0xa5,
					       s->capacity - used + SHOT_PAD))
					ret = -EOVERFLOW;
		} else {
			ret = deliver_still(dev, s, m);
		}
	}
release:
	if (!keep)
		module_put(mod);
unlock:
	device_unlock(owner);
put:
	put_device(owner);
	return ret;
}
