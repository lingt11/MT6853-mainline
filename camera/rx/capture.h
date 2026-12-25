/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/debugfs.h>
#include <linux/interrupt.h>
#include "../rx/shot.h"

static bool single;
module_param(single, bool, 0400);
extern int cannon_mt6853_camsv_quiesce(void __iomem *, void __iomem *, unsigned int);
#define SHOT_ERR (BIT(4) | BIT(5) | BIT(16) | BIT(17))
#define SHOT_DONE BIT(11)
#define SHOT_SOF BIT(6)
struct shot_irq {
	struct completion done;
	void __iomem *sv;
	u32 seen, limit, sof, finished;
	u64 first_ns, last_ns, max_gap;
	int result;
};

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

static void drop_bars(void *entry)
{
	debugfs_remove(entry);
}

static void free_image(void *p)
{
	kvfree(p);
}

struct shot_mode {
	u32 width, height, pitch, stride_flags, count;
	bool drop_late;
	u16 addr;
	bool scene, dual;
	const char *name;
	int (*deliver)(const u8 *src, u32 pitch, u32 bytes, u32 rows);
	int (*publish)(u32 frame, u64 stamp);
	int (*meter)(struct i2c_adapter *ad, u16 addr, u32 frame);
	bool *quarantined;
	int (*idle)(struct i2c_adapter *, u16);
	int (*check)(struct i2c_adapter *, u16);
	int (*stream)(struct i2c_adapter *, u16, bool);
};

static int publish_bars(struct device *dev, struct cam_shot *s, const struct shot_mode *m)
{
	struct debugfs_blob_wrapper *blob;
	struct dentry *entry;
	u8 *p = s->buf + SHOT_PAD;
	size_t size = m->pitch * m->height;
	u32 bytes = m->width * 5 / 4;
	int rows = 0, zero = 0, mismatches = 0;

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
		mismatches += !!memcmp(line, p + (i & 1) * m->pitch, bytes);
	}
	dev_info(dev, "shot rows=%d zero=%d mismatches=%d guards intact\n",
		 rows, zero, mismatches);
	if (rows != m->height || zero == m->height ||
	    (!m->scene && !m->dual && (zero || mismatches || !memcmp(p, p + m->pitch, bytes))))
		return -ENODATA;
	if (m->deliver)
		return m->deliver(p, m->pitch, bytes, m->height);
	blob = devm_kzalloc(dev, sizeof(*blob), GFP_KERNEL);
	if (!blob)
		return -ENOMEM;
	blob->data = kvmalloc(size, GFP_KERNEL);
	if (!blob->data)
		return -ENOMEM;
	if (devm_add_action_or_reset(dev, free_image, blob->data))
		return -ENOMEM;
	memcpy(blob->data, p, size);
	blob->size = size;
	entry = debugfs_create_blob(m->name, 0400, NULL, blob);
	if (IS_ERR_OR_NULL(entry))
		return -ENODEV;
	return devm_add_action_or_reset(dev, drop_bars, entry);
}

static int capture_mode(struct device *dev, struct i2c_adapter *ad, void __iomem *sv,
			void __iomem *r, const struct shot_mode *m)
{
	struct device *owner;
	struct module *mod;
	struct cam_shot *s;
	struct shot_irq q = { .sv = sv, .limit = m->count, .result = -ETIMEDOUT };
	typeof(&cannon_mt6853_camsv_quiesce) drain;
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
	if (!owner->driver || strcmp(owner->driver->name, "cannon-map-test"))
		goto unlock;
	mod = owner->driver->owner;
	s = dev_get_drvdata(owner);
	if (!s || !s->buf || s->used || !try_module_get(mod))
		goto unlock;
	if (m->pitch < bytes || m->height > s->capacity / m->pitch ||
	    s->capacity != ((m->dual || m->count) ? SHOT_LARGE : SHOT_SIZE))
		goto release;
	s->used = true;
	drain = symbol_get(cannon_mt6853_camsv_quiesce);
	if (!drain)
		goto release;
	irq = platform_get_irq(to_platform_device(owner), 0);
	if (irq < 0 || (readl(s->larb + 0x398) & 0xff01) != 1 ||
	    readl(s->larb) || readl(s->larb + 0x298) || readl(sv + 0x420) ||
	    readl(sv + 0x428) || readl(sv + 0x134) || readl(sv + 0x18) ||
	    readl(sv + 0x10) != 0x40000001 || readl(sv + 0xa00) ||
	    (m->idle ? m->idle(ad, m->addr) : read_byte(ad, m->addr, 0x0100)) || m->check(ad, m->addr))
		goto done;
	ret = drain(sv, s->larb, 3);
	dev_info(dev, "CAMSV shot preflight=%d reset=%08x\n", ret, readl(sv + 0x20));
	if (ret)
		goto done;
	init_completion(&q.done);
	ret = request_irq(irq, shot_interrupt, IRQF_NO_AUTOEN, "cannon-bars", &q);
	if (ret)
		goto done;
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
	if (!m->scene)
		writel(0x31871, sv + 0x18);
	writel(0x40000015, sv + 0x10);
	writel(0, sv + 0x800);
	writel(0x15, sv + 0x10);
	writel(0x40000015, sv + 0x10);
	writel(sen | 1, sv + 0x130);
	if (!m->scene)
		writel(1, sv + 0x134);
	ret = m->stream(ad, m->addr, true);
	if (!ret && m->check(ad, m->addr))
		ret = -EIO;
	if (!ret && m->scene) {
		/* Settle exposure with the viewfinder gate closed. */
		msleep(120);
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
		u8 *pixels = s->buf + SHOT_PAD;
		u32 late = 0;

		for (u32 i = 1; i <= m->count; i++) {
			u64 stamp;

			if (!wait_for_completion_timeout(&q.done, msecs_to_jiffies(150))) {
				ret = -ETIMEDOUT;
				break;
			}
			ret = READ_ONCE(q.result);
			/* A single DMA slot can be reused before the worker runs.
			 * Consume one completion per frame, never publish a torn copy.
			 */
			if (!ret && m->drop_late && READ_ONCE(q.sof) != i && ++late < 12)
				continue;
			if (ret || READ_ONCE(q.sof) != i) {
				ret = ret ?: -EOVERFLOW;
				break;
			}
			stamp = READ_ONCE(q.last_ns);
			dma_rmb();
			ret = m->deliver(pixels, m->pitch, bytes, m->height);
			dma_rmb();
			if (!ret && READ_ONCE(q.sof) != i) {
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
	idle = drain(sv, s->larb, 3);
	en = readl(sv + 0x10);
	if (!idle) {
		writel(en & ~BIT(4), sv + 0x10);
		change_field(sv + 0x800, 1, 0);
		writel(0, sv + 0x420);
		msleep(5);
		if ((readl(sv + 0x10) & BIT(4)) || readl(sv + 0x420) ||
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
	} else if (ret) {
		int rows = 0;
		dma_rmb();
		for (int i = 0; i < m->height; i++)
			rows += !!memchr_inv(s->buf + SHOT_PAD + i * m->pitch, 0xa5, bytes);
		dev_info(dev, "CAMSV shot diagnostic rows=%d\n", rows);
	} else if (!ret) {
		if (m->count) {
			size_t used = m->pitch * m->height;

			if (memchr_inv(s->buf, 0xa5, SHOT_PAD) ||
			    memchr_inv(s->buf + SHOT_PAD + used, 0xa5,
				       s->capacity - used + SHOT_PAD))
				ret = -EOVERFLOW;
		} else {
			ret = publish_bars(dev, s, m);
		}
	}
done:
	symbol_put(cannon_mt6853_camsv_quiesce);
release:
	if (!keep)
		module_put(mod);
unlock:
	device_unlock(owner);
put:
	put_device(owner);
	return ret;
}
