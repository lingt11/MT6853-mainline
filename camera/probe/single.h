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
	u32 seen;
	int result;
};

static irqreturn_t shot_interrupt(int irq, void *data)
{
	struct shot_irq *q = data;
	u32 st = readl(q->sv + 0x1c);
	bool started = q->seen & SHOT_SOF;

	q->seen |= st;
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

static int publish_bars(struct device *dev, struct cam_shot *s)
{
	struct debugfs_blob_wrapper *blob;
	struct dentry *entry;
	u8 *p = s->buf + SHOT_PAD;
	int rows = 0, zero = 0, mismatches = 0;

	dma_rmb();
	if (memchr_inv(s->buf, 0xa5, SHOT_PAD) ||
	    memchr_inv(p + SHOT_SIZE, 0xa5, SHOT_PAD))
		return -EOVERFLOW;
	/* Standard vertical bars repeat every two Bayer rows. */
	for (int i = 0; i < 1224; i++) {
		u8 *line = p + i * 2048;

		if (memchr_inv(line + 2040, 0xa5, 8))
			return -EOVERFLOW;
		rows += !!memchr_inv(line, 0xa5, 2040);
		zero += !memchr_inv(line, 0, 2040);
		mismatches += !!memcmp(line, p + (i & 1) * 2048, 2040);
	}
	dev_info(dev, "CAM2 shot rows=%d zero=%d mismatches=%d guards intact\n",
		 rows, zero, mismatches);
	if (rows != 1224 || zero == 1224 ||
	    (!scene && (zero || mismatches || !memcmp(p, p + 2048, 2040))))
		return -ENODATA;
	blob = devm_kzalloc(dev, sizeof(*blob), GFP_KERNEL);
	if (!blob)
		return -ENOMEM;
	blob->data = devm_kmemdup(dev, p, SHOT_SIZE, GFP_KERNEL);
	if (!blob->data)
		return -ENOMEM;
	blob->size = SHOT_SIZE;
	entry = debugfs_create_blob(scene ? "cannon-ov8856-scene" : "cannon-ov8856-bars", 0400, NULL, blob);
	if (IS_ERR_OR_NULL(entry))
		return -ENODEV;
	return devm_add_action_or_reset(dev, drop_bars, entry);
}

static int capture_one(struct device *dev, struct i2c_adapter *ad, void __iomem *sv, void __iomem *r)
{
	struct device *owner;
	struct module *mod;
	struct cam_shot *s;
	struct shot_irq q = { .sv = sv, .result = -ETIMEDOUT };
	typeof(&cannon_mt6853_camsv_quiesce) drain;
	int ret = -ENODEV, irq, stop, idle;
	u32 addr, frames, en;
	bool keep = false;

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
	s->used = true;
	drain = symbol_get(cannon_mt6853_camsv_quiesce);
	if (!drain)
		goto release;
	irq = platform_get_irq(to_platform_device(owner), 0);
	if (irq < 0 || (readl(s->larb + 0x398) & 0xff01) != 1 ||
	    readl(s->larb) || readl(s->larb + 0x298) || readl(sv + 0x420) ||
	    readl(sv + 0x428) || readl(sv + 0x134) || readl(sv + 0x18) ||
	    readl(sv + 0x10) != 0x40000001 || readl(sv + 0xa00) ||
	    read_byte(ad, 0x36, 0x0100) || read_byte(ad, 0x36, 0x5e00) != (scene ? 0 : 0x80))
		goto done;
	ret = drain(sv, s->larb, 3);
	dev_info(dev, "CAM2 shot preflight=%d reset=%08x\n", ret, readl(sv + 0x20));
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
	change_field(sv + 0x4c, 31, 9);
	change_field(sv + 0x2d0, 0xe0000, 0xe0000);
	writel(1632 << 16, sv + 0x138);
	writel(1224 << 16, sv + 0x13c);
	writel(0x10000, sv + 0x130);
	writel(2039, sv + 0x430);
	writel(1223, sv + 0x434);
	writel(0x08010800, sv + 0x438);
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
	    readl(sv + 0x430) != 2039 || readl(sv + 0x434) != 1223 ||
	    readl(sv + 0x438) != 0x08010800 || readl(sv + 0x134) ||
	    (readl(sv + 0x10) & 31) != 5)
		goto finish;
	readl(sv + 0x1c);
	enable_irq(irq);
	if (!scene)
		writel(0x31871, sv + 0x18);
	writel(0x40000015, sv + 0x10);
	writel(0, sv + 0x800);
	writel(0x15, sv + 0x10);
	writel(0x40000015, sv + 0x10);
	writel(0x10001, sv + 0x130);
	if (!scene)
		writel(1, sv + 0x134);
	ret = write_byte(ad, 0x0100, 1);
	if (!ret && read_byte(ad, 0x36, 0x5e00) != (scene ? 0 : 0x80))
		ret = -EIO;
	if (!ret && scene) {
		/* Settle exposure with the viewfinder gate closed. */
		msleep(120);
		if (read_byte(ad, 0x36, 0x5e00) != 0 ||
		    readl(r + 0x558) != 0x04c80660 || readl(sv + 0x134)) {
			ret = -EIO;
		} else {
			frames = readl(sv + 0x16c) >> 16;
			readl(sv + 0x1c);
			writel(0x31871, sv + 0x18);
			writel(1, sv + 0x134);
		}
	}
	if (!ret)
		ret = wait_for_completion_timeout(&q.done, msecs_to_jiffies(90)) ?
			q.result : -ETIMEDOUT;
	writel(0, sv + 0x134);
	writel(0, sv + 0x18);
	disable_irq(irq);
	dev_info(dev, "CAM2 shot st=%08x larb=%08x out=%08x fmt=%08x\n", readl(sv + 0x16c), readl(s->larb), readl(s->larb + 0x298), readl(sv + 0x4c));
	readl_poll_timeout(sv + 0x16c, en, (en & 0x3f00) == 0x100, 100, 50000);
	if (!ret)
		ret = readl_poll_timeout(r + 0x558, en, en == 0x04c80660 &&
				readl(r + 0xd30) == en, 200, 80000);
	stop = write_byte(ad, 0x0100, 0);
	msleep(40);
	frames = ((readl(sv + 0x16c) >> 16) - frames) & 255;
	dev_info(dev, "CAM2 shot irq=%08x frames=%u ret=%d stop=%d\n", q.seen, frames, ret, stop);
	if (stop || read_byte(ad, 0x36, 0x0100) || frames != 1)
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
	dev_info(dev, "CAM2 shot drain=%d module=%08x result=%d\n", idle, en, ret);
	if (idle) {
		keep = true;
		ret = idle;
		dev_err(dev, "CAM2 retaining DMA mapping until reboot\n");
	} else if (ret) {
		int rows = 0;
		dma_rmb();
		for (int i = 0; i < 1224; i++)
			rows += !!memchr_inv(s->buf + SHOT_PAD + i * 2048, 0xa5, 2040);
		dev_info(dev, "CAM2 shot diagnostic rows=%d\n", rows);
	} else if (!ret) {
		ret = publish_bars(dev, s);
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
