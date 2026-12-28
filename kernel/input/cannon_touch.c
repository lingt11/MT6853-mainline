// SPDX-License-Identifier: GPL-2.0-only
/*
 * Cannon (MT6853) FocalTech FT8719 touchscreen bring-up.
 *
 * Hardware facts:
 *  - Touch is on SPI4 (0x11018000), CSB=GPIO98, CLK=GPIO97, MO=GPIO13,
 *    MI=GPIO12; reset=GPIO15, interrupt=GPIO14.
 *  - FT8719 uses SPI mode 1 (CPOL=0, CPHA=1), 8-bit MSB-first.  Each
 *    FocalTech message sends the package byte as a one-byte frame, then
 *    waits 30us, then sends the remaining payload while CS stays low.
 *  - The touch controller has no usable firmware in flash on this board:
 *    the FT8719 RAM firmware is downloaded over SPI on every boot using
 *    the vendor ROM-boot protocol (0x55 boot entry, 0x90 boot ID,
 *    0xAE pram write, 0x08 start app).
 *  - After firmware starts, touch reports are read with a DATA_PACKAGE
 *    (0x3F) transfer of 90 bytes + 2 CRC bytes (CRC16/Kermit).
 */
#include <dt-bindings/clock/mt8192-clk.h>
#include <linux/clk.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/spi/spi.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/machine.h>
#include <linux/pinctrl/machine.h>

static const struct pinctrl_map spi_pins[] = {
	PIN_MAP_MUX_GROUP_DEFAULT("cannon-spi4", "10005000.pinctrl", "GPIO12", "func2"),
	PIN_MAP_MUX_GROUP_DEFAULT("cannon-spi4", "10005000.pinctrl", "GPIO13", "func2"),
	PIN_MAP_MUX_GROUP_DEFAULT("cannon-spi4", "10005000.pinctrl", "GPIO97", "func2"),
};
#include <linux/interrupt.h>
#include <linux/irqdomain.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/workqueue.h>
#include <focaltech_fw.inc>

#define TOUCH_SCK_HZ 3250000UL

#define IOCFG_LM	0x11e20000
#define IOCFG_TL	0x11f30000
#define SPI4_BASE	0x11018000

#define SPI_CFG0	0x00
#define SPI_CFG1	0x04
#define SPI_TX_DATA	0x10
#define SPI_RX_DATA	0x14
#define SPI_CMD		0x18
#define SPI_STATUS0	0x1c
#define SPI_PAD_SEL	0x24
#define SPI_CFG2	0x28

#define SPI_CMD_ACT		BIT(0)
#define SPI_CMD_RST		BIT(2)
#define SPI_CMD_PAUSE_EN	BIT(4)
#define SPI_CMD_DEASSERT	BIT(5)
#define SPI_CMD_SAMPLE_SEL	BIT(6)
#define SPI_CMD_CS_POL		BIT(7)
#define SPI_CMD_CPHA		BIT(8)
#define SPI_CMD_CPOL		BIT(9)
#define SPI_CMD_RX_DMA		BIT(10)
#define SPI_CMD_TX_DMA		BIT(11)
#define SPI_CMD_TXMSBF		BIT(12)
#define SPI_CMD_RXMSBF		BIT(13)
#define SPI_CMD_RX_ENDIAN	BIT(14)
#define SPI_CMD_TX_ENDIAN	BIT(15)
#define SPI_CMD_FINISH_IE	BIT(16)
#define SPI_CMD_PAUSE_IE	BIT(17)

#define TOUCH_MAX_X	1079
#define TOUCH_MAX_Y	2339
#define TOUCH_MAX_POINTS 10
#define TOUCH_DATA_LEN	90	/* 10 points * 6 + 2 header + 28 gesture */
#define TOUCH_RX_LEN	(TOUCH_DATA_LEN + 2)

static struct clk *spi4_clk;
#include <linux/platform_device.h>
#include <linux/of_platform.h>
#include "pinctrl-mtk-common-v2.h"
MODULE_IMPORT_NS("MTK_PINCTRL");

static struct platform_device *pins;
static struct mtk_pinctrl *pctl;
static void __iomem *spi;
static struct spi_device *ft;
static struct gpio_desc *reset_pin, *select_pin;
static struct platform_device *port;
static struct spi_controller *host;
static struct gpiod_lookup_table touch_gpios = {
	.dev_id = "cannon-spi4",
	.table = {
		GPIO_LOOKUP("pinctrl_paris", 15, "reset", GPIO_ACTIVE_HIGH),
		GPIO_LOOKUP("pinctrl_paris", 98, "select", GPIO_ACTIVE_HIGH),
		{ }
	},
};
static struct input_dev *touch_input;
static DEFINE_MUTEX(touch_spi_lock);
static int fw_running;
static bool touch_active;
static unsigned long touch_until, polls;
module_param(polls, ulong, 0444);
static bool debug;
module_param(debug, bool, 0644);

static void regmod(void __iomem *base, u32 off, u32 mask, u32 val)
{
	u32 v = readl(base + off);

	writel((v & ~mask) | (val & mask), base + off);
}

static void touch_reset(int high)
{
	gpiod_set_value(reset_pin, high);
}

static int crc16_kermit(const u8 *data, int len)
{
	u16 crc = 0xffff;
	int i, j;

	for (i = 0; i < len; i++) {
		crc ^= data[i];
		for (j = 0; j < 8; j++)
			crc = (crc & 1) ? (u16)((crc >> 1) ^ 0x8408) :
					  (u16)(crc >> 1);
	}
	return crc & 0xffff;
}

static int spi_frame(const u8 *tx, u8 *rx, int len, bool quiet)
{
	unsigned long rate = clk_get_rate(spi4_clk);
	u32 v, st0, half, cs;
	int i, words = (len + 3) / 4;
	u8 tmp[32] = { 0 };

	if (!rate)
		return -EIO;
	half = DIV_ROUND_UP(rate, 2 * TOUCH_SCK_HZ);
	if (half > 128)
		return -ERANGE;
	cs = 2 * half - 1;
	if (len <= 0 || len > 32)
		return -EINVAL;
	if (tx)
		memcpy(tmp, tx, len);

	/* reset controller state, keeping our GPIO CS low */
	writel(readl(spi + SPI_CMD) | SPI_CMD_RST, spi + SPI_CMD);
	udelay(2);
	writel(readl(spi + SPI_CMD) & ~SPI_CMD_RST, spi + SPI_CMD);
	udelay(3);

	v = readl(spi + SPI_CMD);
	v &= ~(SPI_CMD_PAUSE_EN | SPI_CMD_CPHA | SPI_CMD_CPOL |
	       SPI_CMD_RX_DMA | SPI_CMD_TX_DMA | SPI_CMD_DEASSERT |
	       SPI_CMD_SAMPLE_SEL | SPI_CMD_CS_POL | SPI_CMD_TX_ENDIAN |
	       SPI_CMD_RX_ENDIAN | BIT(19) | BIT(21));
	v |= SPI_CMD_CPHA | SPI_CMD_TXMSBF | SPI_CMD_RXMSBF |
	     SPI_CMD_FINISH_IE | SPI_CMD_PAUSE_IE;
	writel(v, spi + SPI_CMD);
	writel(0, spi + SPI_PAD_SEL);
	regmod(spi, SPI_CFG1, GENMASK(31, 29), 0);

	/* SPI2 can reparent spi_sel after FT8719 firmware download. */
	v = half - 1;
	writel(v | (v << 16), spi + SPI_CFG2);
	writel(cs | (cs << 16), spi + SPI_CFG0);

	v = readl(spi + SPI_CFG1);
	v &= ~((0x3ffu << 16) | (0xffu << 8) | 0xffu);
	v |= ((len - 1) << 16) | cs;
	writel(v, spi + SPI_CFG1);

	for (i = 0; i < words; i++) {
		u32 w = 0;

		memcpy(&w, tmp + i * 4, 4);
		writel(w, spi + SPI_TX_DATA);
	}
	writel(readl(spi + SPI_CMD) | SPI_CMD_ACT, spi + SPI_CMD);
	/* STATUS0 is read-to-clear. Never consume RX data before FINISH. */
	if (readl_poll_timeout_atomic(spi + SPI_STATUS0, st0, st0 & BIT(0), 2, 500))
		return -ETIMEDOUT;
	if (rx) {
		memset(rx, 0, len);
		for (i = 0; i < words; i++) {
			u32 w = readl(spi + SPI_RX_DATA);
			int n = len - i * 4;

			if (n > 4)
				n = 4;
			memcpy(rx + i * 4, &w, n);
		}
	}
	if (!quiet && debug)
		pr_info("frame len=%d st0=%08x tx0=%02x rx=%02x %02x %02x %02x\n",
			len, st0, tmp[0], rx ? rx[0] : 0, rx ? rx[1] : 0,
			rx ? rx[2] : 0, rx ? rx[3] : 0);
	return 0;
}

static void cs_set(int high)
{
	gpiod_set_value(select_pin, high);
	if (high)
		udelay(150);
	else
		udelay(2);
}

static int run_message(struct spi_controller *ctlr, struct spi_message *msg)
{
	struct spi_transfer *x;
	int ret = 0;

	cs_set(0);
	list_for_each_entry(x, &msg->transfers, transfer_list) {
		const u8 *tx = x->tx_buf;
		u8 *rx = x->rx_buf;

		if (x->cs_change || x->bits_per_word != 8 ||
		    x->speed_hz != TOUCH_SCK_HZ) {
			ret = -EINVAL;
			break;
		}
		for (unsigned int off = 0; off < x->len; off += 32) {
			unsigned int n = min(32U, x->len - off);

			ret = spi_frame(tx ? tx + off : NULL, rx ? rx + off : NULL,
					n, true);
			if (ret)
				goto done;
			msg->actual_length += n;
		}
		/* Keep the ROM header gap deterministic. */
		if (x->delay.unit == SPI_DELAY_UNIT_USECS && x->delay.value == 30)
			udelay(30);
		else
			ret = spi_transfer_delay_exec(x);
		if (ret)
			break;
	}
done:
	writel(readl(spi + SPI_CMD) | SPI_CMD_RST, spi + SPI_CMD);
	udelay(1);
	writel(readl(spi + SPI_CMD) & ~SPI_CMD_RST, spi + SPI_CMD);
	cs_set(1);
	msg->status = ret;
	spi_finalize_current_message(ctlr);
	return 0;
}

/* The host is FIFO-only. Keep CS asserted across the package delay. */
static int ff_xfer(u8 first, const u8 *rest, int restlen, u8 *rx)
{
	struct spi_transfer frames[] = {
		{ .tx_buf = &first, .len = 1,
		  .delay = { .value = 30, .unit = SPI_DELAY_UNIT_USECS } },
		{ .tx_buf = rest, .rx_buf = rx, .len = restlen },
	};

	return spi_sync_transfer(ft, frames, ARRAY_SIZE(frames));
}

static int ff_wait_idle(void)
{
	u8 rest[1] = { 0 };
	u8 rx[1];
	u8 expect = fw_running ? 0x01 : 0x00;
	int i;

	for (i = 0; i < 100; i++) {
		if (ff_xfer(0x05, rest, 1, rx))
			return -EIO;
		if ((rx[0] & 0x81) == expect)
			return 0;
		udelay(150);
	}
	pr_err("idle timeout status=%02x expect=%02x\n", rx[0], expect);
	return -EIO;
}

static int ff_cmd_pkg(u8 ctrl, const u8 *cmd, int cmdlen)
{
	u8 rest[32] = { 0 };

	rest[0] = ctrl | (cmdlen & 0x0f);
	memcpy(rest + 1, cmd, cmdlen);
	return ff_xfer(0xc0, rest, 1 + cmdlen, NULL);
}

static int ff_data_pkg(const u8 *data, int len)
{
	return ff_xfer(0x3f, data, len, NULL);
}

static int ff_read_bootid(u8 *id)
{
	u8 cmd = 0x90;
	u8 rest[4] = { 0 };
	u8 rx[4] = { 0 };
	u16 crc;

	if (ff_wait_idle())
		return -EIO;
	if (ff_cmd_pkg(0xa0, &cmd, 1))
		return -EIO;
	if (ff_wait_idle())
		return -EIO;
	if (ff_xfer(0x3f, rest, 4, rx))
		return -EIO;
	id[0] = rx[0];
	id[1] = rx[1];
	crc = (rx[3] << 8) | rx[2];
	if (crc != crc16_kermit(id, 2))
		return -EIO;
	return 0;
}

static int ff_read_reg_app(u8 reg, u8 *val)
{
	u8 cmd[3] = { reg, 0x00, 0x01 };
	u8 rest[3] = { 0 };
	u8 rx[3] = { 0 };
	u16 crc;

	if (ff_wait_idle())
		return -EIO;
	if (ff_cmd_pkg(0xa0, cmd, 3))
		return -EIO;
	if (ff_wait_idle())
		return -EIO;
	if (ff_xfer(0x3f, rest, 3, rx))
		return -EIO;
	crc = (rx[2] << 8) | rx[1];
	if (crc != crc16_kermit(rx, 1))
		return -EIO;
	*val = rx[0];
	return 0;
}

static int touch_download_fw_once(void)
{
	u32 fw_len, off;
	u8 cmd55 = 0x55;
	u8 start = 0x08;
	u8 id[2] = { 0 };
	u8 val = 0;

	if (focaltech_fw_len < 0x104)
		return -EINVAL;
	fw_len = ((u32)focaltech_fw[0x100] << 8) | focaltech_fw[0x101];
	if (fw_len < 0x120 || fw_len > focaltech_fw_len)
		return -EINVAL;

	fw_running = 0;
	touch_reset(0);
	msleep(5);
	touch_reset(1);
	mdelay(8);

	if (ff_wait_idle())
		return -EIO;
	if (ff_cmd_pkg(0x00, &cmd55, 1))
		return -EIO;
	mdelay(8);
	if (ff_read_bootid(id) || id[0] != 0x87 || id[1] != 0x19) {
		pr_err("boot id mismatch: %02x %02x\n", id[0], id[1]);
		return -EIO;
	}

	for (off = 0; off < fw_len; off += 4092) {
		u32 plen = fw_len - off > 4092 ? 4092 : fw_len - off;
		u8 cmd[6];

		cmd[0] = 0xae;
		cmd[1] = (off >> 16) & 0xff;
		cmd[2] = (off >> 8) & 0xff;
		cmd[3] = off & 0xff;
		cmd[4] = (plen >> 8) & 0xff;
		cmd[5] = plen & 0xff;
		if (ff_wait_idle())
			return -EIO;
		if (ff_cmd_pkg(0x00, cmd, 6))
			return -EIO;
		if (ff_wait_idle())
			return -EIO;
		if (ff_data_pkg(focaltech_fw + off, plen))
			return -EIO;
		mdelay(3);
	}

	if (ff_wait_idle())
		return -EIO;
	if (ff_cmd_pkg(0x00, &start, 1))
		return -EIO;
	fw_running = 1;
	msleep(100);

	if (ff_read_reg_app(0xa3, &val) || val != 0x87) {
		pr_err("firmware start check failed: reg a3=%02x\n", val);
		return -EIO;
	}
	return 0;
}

static int touch_download_fw(void)
{
	int i, ret;

	for (i = 0; i < 3; i++) {
		ret = touch_download_fw_once();
		if (!ret)
			return 0;
		pr_err("firmware download attempt %d failed: %d\n", i + 1, ret);
		msleep(20);
	}
	return -EIO;
}

static void touch_report_release_all(void)
{
	int i;

	for (i = 0; i < TOUCH_MAX_POINTS; i++) {
		input_mt_slot(touch_input, i);
		input_mt_report_slot_state(touch_input, MT_TOOL_FINGER, false);
	}
	input_report_key(touch_input, BTN_TOUCH, 0);
	input_sync(touch_input);
	touch_active = false;
}

static void touch_handle_report(const u8 *rx)
{
	u16 x[TOUCH_MAX_POINTS] = { 0 };
	u16 y[TOUCH_MAX_POINTS] = { 0 };
	u8 area[TOUCH_MAX_POINTS] = { 0 };
	u32 mask = 0;
	int i;

	for (i = 0; i < TOUCH_MAX_POINTS; i++) {
		int base = 6 * i;
		u8 ev = rx[2 + base] >> 6;
		u8 id = rx[4 + base] >> 4;

		if (id >= 0x0a)
			break;
		if (ev == 0 || ev == 2) {
			u16 px = ((rx[2 + base] & 0x0f) << 8) | rx[3 + base];
			u16 py = ((rx[4 + base] & 0x0f) << 8) | rx[5 + base];
			u8 a = rx[7 + base] >> 4;

			if (px > TOUCH_MAX_X)
				px = TOUCH_MAX_X;
			if (py > TOUCH_MAX_Y)
				py = TOUCH_MAX_Y;
			mask |= BIT(id);
			x[id] = px;
			y[id] = py;
			area[id] = a ? a : 1;
		}
	}

	for (i = 0; i < TOUCH_MAX_POINTS; i++) {
		if (mask & BIT(i)) {
			input_mt_slot(touch_input, i);
			input_mt_report_slot_state(touch_input, MT_TOOL_FINGER,
						   true);
			input_report_abs(touch_input, ABS_MT_POSITION_X, x[i]);
			input_report_abs(touch_input, ABS_MT_POSITION_Y, y[i]);
			input_report_abs(touch_input, ABS_MT_TOUCH_MAJOR,
					 area[i]);
		}
	}
	/* release slots that disappeared from the current frame */
	for (i = 0; i < TOUCH_MAX_POINTS; i++) {
		if (!(mask & BIT(i))) {
			input_mt_slot(touch_input, i);
			input_mt_report_slot_state(touch_input, MT_TOOL_FINGER,
						   false);
		}
	}
	input_report_key(touch_input, BTN_TOUCH, mask ? 1 : 0);
	input_sync(touch_input);
	touch_active = mask != 0;
	if (debug)
		pr_info("report mask=%03x p0=%u,%u n=%u\n", mask, x[0], y[0],
			rx[1] & 0x0f);
}

static void touch_poll_work(struct work_struct *w);
static DECLARE_DELAYED_WORK(touch_poll_dw, touch_poll_work);

/* GPIO14 stays in input mode while SPI4 is idle. The pinctrl driver
 * owns the mapping and the chained EINT controller. */
static unsigned int touch_irq;
static atomic_t edge_pending = ATOMIC_INIT(0);
static bool irq_monitor, missed_edge;
static bool use_irq = true;
module_param(use_irq, bool, 0444);
module_param(irq_monitor, bool, 0444);

static irqreturn_t touch_edge(int irq, void *data)
{
	atomic_set(&edge_pending, 1);
	mod_delayed_work(system_freezable_wq, &touch_poll_dw, 0);
	return IRQ_HANDLED;
}

static void touch_request_irq(void)
{
	struct device_node *np;
	struct irq_domain *domain;
	unsigned int irq;

	if (!use_irq)
		return;
	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6853-pinctrl");
	if (!np)
		return;
	domain = irq_find_host(np);
	of_node_put(np);
	if (!domain)
		return;
	irq = irq_find_mapping(domain, 14);
	if (irq && !request_irq(irq, touch_edge, IRQF_TRIGGER_FALLING,
				"cannon-touch", touch_input))
		touch_irq = irq;
}

static void touch_poll_work(struct work_struct *w)
{
	bool edge = atomic_xchg(&edge_pending, 0);
	int di = 1;
	bool irq_ready;
	unsigned int delay;

	/* EINT owns this input. Read through its pinctrl provider. */
	if (mtk_hw_get_value(pctl, &pctl->soc->pins[14], PINCTRL_PIN_REG_DI, &di))
		di = 1;
	irq_ready = !di;

	/* A missed assertion restores the fast watchdog until a valid edge. */
	if (irq_ready && !edge && !touch_active &&
	    time_after_eq(jiffies, touch_until)) {
		missed_edge = true;
		WRITE_ONCE(irq_monitor, false);
	}

	/*
	 * The command interrupt is not always raised for the final release
	 * report. While a contact is active, read the controller even when the
	 * line is idle so a release cannot remain latched. Ignore speculative
	 * reads without a valid data packet; only the interrupt path treats a
	 * bad CRC as a forced release.
	 */
	if (edge || irq_ready || touch_active) {
		u8 zeros[TOUCH_RX_LEN] = { 0 };
		u8 rx[TOUCH_RX_LEN] = { 0 };
		u16 crc;

		touch_until = jiffies + msecs_to_jiffies(160);
		mutex_lock(&touch_spi_lock);
		if (ff_xfer(0x3f, zeros, TOUCH_RX_LEN, rx)) {
			mutex_unlock(&touch_spi_lock);
			if (touch_active)
				touch_report_release_all();
			WRITE_ONCE(irq_monitor, false);
			missed_edge = true;
			goto rearm;
		}
		mutex_unlock(&touch_spi_lock);
		crc = (rx[TOUCH_RX_LEN - 1] << 8) | rx[TOUCH_RX_LEN - 2];
		if (crc != crc16_kermit(rx, TOUCH_DATA_LEN)) {
			if (debug && irq_ready)
				pr_info("bad touch crc %04x hdr=%02x\n", crc,
					rx[0]);
			if (irq_ready && touch_active)
				touch_report_release_all();
		} else if ((rx[0] & 0xf0) == 0x90) {
			if (edge) {
				missed_edge = false;
				WRITE_ONCE(irq_monitor, true);
			}
			touch_handle_report(rx);
		} else if (debug && irq_ready) {
			pr_info("bad touch hdr %02x %02x\n", rx[0], rx[1]);
		}
	}
rearm:
	/* An edge queued during SPI must take precedence over this timer. */
	polls++;
	delay = touch_irq && !missed_edge ? 64 : 16;
	if (READ_ONCE(irq_monitor))
		delay = 250;
	if (touch_active)
		delay = 4;
	else if (time_before(jiffies, touch_until))
		/* After release a working IRQ schedules immediate SPI work. */
		delay = READ_ONCE(irq_monitor) ? 16 : 4;
	queue_delayed_work(system_freezable_wq, &touch_poll_dw,
			   msecs_to_jiffies(delay));
}

static void touch_hw_unmap(void)
{

	if (pins) {
		platform_device_put(pins);
		pins = NULL;
		pctl = NULL;
	}
	spi = NULL;
	if (spi4_clk) {
		clk_disable_unprepare(spi4_clk);
		clk_put(spi4_clk);
		spi4_clk = NULL;
	}
}

static int touch_hw_setup(void)
{
	struct of_phandle_args spec = {
		.args_count = 1, .args = { CLK_INFRA_SPI4 },
	};
	struct clk *clk;
	struct device_node *np;
	int ret;
	u32 v;

	/* Keep the controller and its shared parent running from the first
	 * reset until the IRQ and polling worker have both stopped.
	 */
	spec.np = of_find_compatible_node(NULL, NULL, "mediatek,mt8192-infracfg");
	if (!spec.np)
		return -ENODEV;
	clk = of_clk_get_from_provider(&spec);
	of_node_put(spec.np);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	ret = clk_prepare_enable(clk);
	if (ret) {
		clk_put(clk);
		return ret;
	}
	spi4_clk = clk;
	if (!clk_get_rate(clk))
		return -EIO;

	/* Use the Paris driver's lock for shared GPIO and IOCFG words. */
	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6853-pinctrl");
	if (!np)
		return -ENODEV;
	pins = of_find_device_by_node(np);
	of_node_put(np);
	if (!pins)
		return -EPROBE_DEFER;
	device_lock(&pins->dev);
	if (device_is_bound(&pins->dev) &&
	    !strcmp(dev_driver_string(&pins->dev), "mt6853-pinctrl"))
		pctl = platform_get_drvdata(pins);
	device_unlock(&pins->dev);
	if (!pctl)
		return -EPROBE_DEFER;
	spi = devm_platform_ioremap_resource(port, 0);
	if (IS_ERR(spi))
		return PTR_ERR(spi);
	reset_pin = devm_gpiod_get(&port->dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(reset_pin))
		return PTR_ERR(reset_pin);
	select_pin = devm_gpiod_get(&port->dev, "select", GPIOD_OUT_HIGH);
	if (IS_ERR(select_pin))
		return PTR_ERR(select_pin);

	/* input enable and pull-ups */
	mtk_rmw(pctl, 6, 0x50, BIT(10) | BIT(11) | BIT(17) | BIT(19),
	       BIT(10) | BIT(11) | BIT(17) | BIT(19));
	mtk_rmw(pctl, 8, 0x40, BIT(2) | BIT(3), BIT(2) | BIT(3));
	mtk_rmw(pctl, 8, 0x50, BIT(2) | BIT(3), 0);
	mtk_rmw(pctl, 8, 0x70, BIT(2) | BIT(3), BIT(2) | BIT(3));
	/* controller static reset/config */
	writel(readl(spi + SPI_CMD) | SPI_CMD_RST, spi + SPI_CMD);
	udelay(2);
	writel(readl(spi + SPI_CMD) & ~SPI_CMD_RST, spi + SPI_CMD);
	udelay(3);
	v = readl(spi + SPI_CMD);
	v &= ~(SPI_CMD_PAUSE_EN | SPI_CMD_CPHA | SPI_CMD_CPOL |
	       SPI_CMD_RX_DMA | SPI_CMD_TX_DMA | SPI_CMD_DEASSERT |
	       SPI_CMD_SAMPLE_SEL | SPI_CMD_CS_POL | SPI_CMD_TX_ENDIAN |
	       SPI_CMD_RX_ENDIAN | BIT(19) | BIT(21));
	v |= SPI_CMD_TXMSBF | SPI_CMD_RXMSBF;
	writel(v, spi + SPI_CMD);
	writel(0, spi + SPI_PAD_SEL);
	return 0;
}

static int ft_probe(struct spi_device *dev)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;

	ft = dev;
	touch_input = input_allocate_device();
	if (!touch_input)
		return -ENOMEM;
	touch_input->dev.parent = &dev->dev;
	touch_input->name = "cannon-touch-raw";
	touch_input->phys = "input/ts";
	touch_input->id.bustype = BUS_SPI;
	__set_bit(EV_SYN, touch_input->evbit);
	__set_bit(EV_KEY, touch_input->evbit);
	__set_bit(EV_ABS, touch_input->evbit);
	__set_bit(BTN_TOUCH, touch_input->keybit);
	touch_input->propbit[0] = BIT(INPUT_PROP_DIRECT);
	input_alloc_absinfo(touch_input);
	if (!touch_input->absinfo) {
		ret = -ENOMEM;
		goto free_input;
	}
	input_set_abs_params(touch_input, ABS_MT_POSITION_X, 0, TOUCH_MAX_X,
			     0, 0);
	input_set_abs_params(touch_input, ABS_MT_POSITION_Y, 0, TOUCH_MAX_Y,
			     0, 0);
	input_set_abs_params(touch_input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	ret = input_mt_init_slots(touch_input, TOUCH_MAX_POINTS, 0);
	if (ret)
		goto free_input;


	ret = touch_download_fw();
	if (ret) {
		pr_err("firmware download failed: %d\n", ret);
		goto free_input;
	}

	ret = input_register_device(touch_input);
	if (ret)
		goto free_input;

	touch_until = jiffies + msecs_to_jiffies(160);
	touch_request_irq();
	queue_delayed_work(system_freezable_wq, &touch_poll_dw, msecs_to_jiffies(4));
	pr_info("FT8719 ready (fw %u bytes)\n", focaltech_fw_len);
	return 0;

free_input:
	input_free_device(touch_input);
	touch_input = NULL;
	return ret;
}

static void ft_remove(struct spi_device *dev)
{
	if (touch_irq)
		free_irq(touch_irq, touch_input);
	cancel_delayed_work_sync(&touch_poll_dw);
	if (touch_input) {
		input_unregister_device(touch_input);
		touch_input = NULL;
	}
}

static struct spi_driver ft_driver = {
	.driver = { .name = "cannon-ft8719", .suppress_bind_attrs = true },
	.probe = ft_probe,
	.remove = ft_remove,
};

static int port_probe(struct platform_device *pdev)
{
	int ret = touch_hw_setup();

	if (ret)
		goto fail;
	host = devm_spi_alloc_host(&pdev->dev, 0);
	if (!host) {
		ret = -ENOMEM;
		goto fail;
	}
	host->mode_bits = SPI_CPHA;
	host->bits_per_word_mask = SPI_BPW_MASK(8);
	host->max_speed_hz = TOUCH_SCK_HZ;
	host->transfer_one_message = run_message;
	ret = spi_register_controller(host);
	if (!ret)
		return 0;
fail:
	touch_hw_unmap();
	return ret;
}

static void port_remove(struct platform_device *pdev)
{
	spi_unregister_controller(host);
	touch_hw_unmap();
}

static struct platform_driver port_driver = {
	.driver = { .name = "cannon-spi4", .suppress_bind_attrs = true },
	.remove = port_remove,
};

static int __init cannon_touch_init(void)
{
	struct resource res = DEFINE_RES_MEM(SPI4_BASE, 0x100);
	struct spi_board_info info = {
		.modalias = "cannon-ft8719", .mode = SPI_MODE_1,
		.max_speed_hz = TOUCH_SCK_HZ,
	};
	struct spi_device *dev;
	int ret;

	if (!of_machine_is_compatible("xiaomi,cannon") ||
	    !of_machine_is_compatible("mediatek,mt6853"))
		return -ENODEV;
	port = platform_device_register_simple("cannon-spi4", -1, &res, 1);
	if (IS_ERR(port))
		return PTR_ERR(port);
	ret = pinctrl_register_mappings(spi_pins, ARRAY_SIZE(spi_pins));
	if (ret) {
		platform_device_unregister(port);
		return ret;
	}
	gpiod_add_lookup_table(&touch_gpios);
	ret = platform_driver_probe(&port_driver, port_probe);
	if (ret)
		goto drop;
	ret = spi_register_driver(&ft_driver);
	if (ret)
		goto remove_port;
	dev = spi_new_device(host, &info);
	if (dev && device_is_bound(&dev->dev))
		return 0;
	ret = -ENODEV;
	spi_unregister_driver(&ft_driver);
remove_port:
	platform_driver_unregister(&port_driver);
drop:
	gpiod_remove_lookup_table(&touch_gpios);
	pinctrl_unregister_mappings(spi_pins);
	platform_device_unregister(port);
	return ret;
}

static void __exit cannon_touch_exit(void)
{
	spi_unregister_driver(&ft_driver);
	platform_driver_unregister(&port_driver);
	gpiod_remove_lookup_table(&touch_gpios);
	pinctrl_unregister_mappings(spi_pins);
	platform_device_unregister(port);
}
module_init(cannon_touch_init);
module_exit(cannon_touch_exit);
MODULE_DESCRIPTION("Cannon MT6853 FocalTech FT8719 touchscreen");
MODULE_LICENSE("GPL");
