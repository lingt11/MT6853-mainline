// SPDX-License-Identifier: GPL-2.0
// Cannon AW87519 and AW87359 on I2C6, with legacy GPIO fallback.
#include <linux/module.h>
#include <linux/io.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/delay.h>

#define PIN_BASE 0x10005000
#define AW87519_ADDR 0x58
#define AW87359_ADDR 0x59
#define PIN_SCL 109
#define PIN_SDA 110
#define PIN_RST 140
#define VAUD18_CON0 0x1c9a

extern int cannon_pmic_read16(u16 reg);
extern int cannon_pmic_write16(u16 addr, u16 data);

static void __iomem *pio;
static struct i2c_adapter *amp_bus;

static void pin_mode(int pin, int group_off, int group_base, int shift)
{
    u32 v = readl(pio + group_off);
    v &= ~(0xfU << shift);
    v |= (u32)group_base << shift;
    writel(v, pio + group_off);
}

static void set_dir(int pin, int out)
{
    u32 off = (pin / 32) * 0x10;
    u32 bit = pin % 32;
    u32 v = readl(pio + off);
    if (out) v |= BIT(bit); else v &= ~BIT(bit);
    writel(v, pio + off);
}

static void set_out(int pin, int val)
{
    u32 off = 0x100 + (pin / 32) * 0x10;
    u32 bit = pin % 32;
    u32 v = readl(pio + off);
    if (val) v |= BIT(bit); else v &= ~BIT(bit);
    writel(v, pio + off);
}

static void i2c_delay(void) { udelay(5); }

static void scl(int high)
{
    if (high) set_dir(PIN_SCL, 0);
    else { set_out(PIN_SCL, 0); set_dir(PIN_SCL, 1); }
    i2c_delay();
}

static void sda(int high)
{
    if (high) set_dir(PIN_SDA, 0);
    else { set_out(PIN_SDA, 0); set_dir(PIN_SDA, 1); }
    i2c_delay();
}

static int sda_val(void)
{
    u32 off = 0x200 + (PIN_SDA / 32) * 0x10;
    return !!(readl(pio + off) & BIT(PIN_SDA % 32));
}

static void i2c_start(void)
{
    sda(1); scl(1); sda(0); scl(0);
}

static void i2c_stop(void)
{
    sda(0); scl(1); sda(1);
}

static int i2c_write_byte(u8 val)
{
    int i, nack;
    for (i = 7; i >= 0; i--) {
        sda((val >> i) & 1);
        scl(1); scl(0);
    }
    sda(1);
    scl(1);
    nack = sda_val();
    scl(0);
    return nack;
}

static int i2c_read_byte(u8 *val)
{
    int i, nack;
    u8 b = 0;
    sda(1);
    for (i = 0; i < 8; i++) {
        scl(1);
        if (sda_val()) b |= BIT(7 - i);
        scl(0);
    }
    sda(0);
    scl(1); nack = sda_val(); scl(0);
    sda(1);
    *val = b;
    return nack;
}

static int aw_write_addr(u8 addr, u8 reg, u8 val)
{
    int try, ret = 0;
    for (try = 0; try < 5; try++) {
        ret = 0;
        if (amp_bus) {
            u8 bytes[] = { reg, val };
            struct i2c_msg msg = { .addr = addr, .len = 2, .buf = bytes };

            if (i2c_transfer(amp_bus, &msg, 1) == 1)
                return 0;
            msleep(2);
            continue;
        }
        i2c_start();
        ret |= i2c_write_byte(addr << 1);
        ret |= i2c_write_byte(reg);
        ret |= i2c_write_byte(val);
        i2c_stop();
        if (!ret) return 0;
        msleep(2);
    }
    return -EIO;
}

static int aw_write(u8 reg, u8 val)
{
    return aw_write_addr(AW87519_ADDR, reg, val);
}

static int aw_read_addr(u8 addr, u8 reg, u8 *val)
{
    int ret = 0;

    if (amp_bus) {
        struct i2c_msg msgs[] = {
            { .addr = addr, .len = 1, .buf = &reg },
            { .addr = addr, .len = 1, .flags = I2C_M_RD, .buf = val },
        };

        return i2c_transfer(amp_bus, msgs, 2) == 2 ? 0 : -EIO;
    }
    i2c_start();
    ret |= i2c_write_byte(addr << 1);
    ret |= i2c_write_byte(reg);
    i2c_start();
    ret |= i2c_write_byte((addr << 1) | 1);
    ret |= i2c_read_byte(val);
    i2c_stop();
    return ret ? -EIO : 0;
}

static int aw_read(u8 reg, u8 *val)
{
    return aw_read_addr(AW87519_ADDR, reg, val);
}

static const u8 aw87359_dspk_cfg[] = {
    0x70, 0x80, 0x01, 0x00, 0x01, 0x00, 0x02, 0x0C,
    0x03, 0x08, 0x04, 0x05, 0x05, 0x10, 0x06, 0x07,
    0x07, 0x4E, 0x08, 0x06, 0x09, 0x08, 0x0A, 0x4A,
    0x61, 0xBB, 0x62, 0x80, 0x63, 0x29, 0x64, 0x58,
    0x65, 0xCD, 0x66, 0x3C, 0x67, 0x2F, 0x68, 0x07,
    0x69, 0xDB, 0x01, 0x0D,
};

static const u8 aw87519_kspk_cfg[] = {
    0x69, 0x80, 0x69, 0xB7, 0x01, 0xF0, 0x02, 0x09,
    0x03, 0xE8, 0x04, 0x11, 0x05, 0x10, 0x06, 0x43,
    0x07, 0x4E, 0x08, 0x03, 0x09, 0x08, 0x0A, 0x4A,
    0x60, 0x16, 0x61, 0x20, 0x62, 0x01, 0x63, 0x0B,
    0x64, 0xC5, 0x65, 0xA4, 0x66, 0x78, 0x67, 0xC4,
    0x68, 0x90,
};

/* AW87359 D-class receiver settings from the Cannon vendor profile.
 * UCM opens the analog muxes before switching profiles.
 */
static const u8 aw87359_drcv_cfg[] = {
    0x70, 0x80, 0x01, 0x00, 0x01, 0x00, 0x02, 0x00,
    0x03, 0x08, 0x04, 0x05, 0x05, 0x00, 0x06, 0x0f,
    0x07, 0x4e, 0x08, 0x09, 0x09, 0x08, 0x0a, 0x4b,
    0x61, 0xbb, 0x62, 0x80, 0x63, 0x29, 0x64, 0x58,
    0x65, 0xcd, 0x66, 0x80, 0x67, 0x2f, 0x68, 0x07,
    0x69, 0xdb, 0x01, 0x0d,
};

static DEFINE_MUTEX(amp_lock);
static int active_mode = -1;

int cannon_receiver_mode(int mode);
int cannon_receiver_mode(int mode)
{
    const u8 *cfg = mode ? aw87359_drcv_cfg : aw87359_dspk_cfg;
    u8 id;
    int i, ret = 0;

    static_assert(sizeof(aw87359_drcv_cfg) == sizeof(aw87359_dspk_cfg));
    mutex_lock(&amp_lock);
    if (mode < 0) {
        ret = active_mode < 0 ? -EIO : active_mode;
        goto out;
    }
    if (mode == active_mode)
        goto out;
    if (mode > 1 || !pio) {
        ret = -ENODEV;
        goto out;
    }
    for (i = 0; i < 5; i++) {
        if (!aw_read_addr(AW87359_ADDR, 0, &id) && id == 0x59)
            break;
        usleep_range(2000, 2500);
    }
    if (i == 5) {
        ret = -ENODEV;
        goto out;
    }
    for (i = 0; i < sizeof(aw87359_dspk_cfg); i += 2) {
        if (aw_write_addr(AW87359_ADDR, cfg[i], cfg[i + 1])) {
            aw_write_addr(AW87359_ADDR, 1, 0);
            active_mode = -1;
            ret = -EIO;
            goto out;
        }
    }
    active_mode = mode;
    ret = 1;
out:
    mutex_unlock(&amp_lock);
    return ret;
}
EXPORT_SYMBOL_GPL(cannon_receiver_mode);

static int __init cannon_amp_init(void)
{
    struct device_node *np;
    int i, ret = 0;
    int (*pmic_r)(u16) = NULL;
    int (*pmic_w)(u16, u16) = NULL;
    int v, retw;
    u8 id = 0;

    pmic_r = symbol_get(cannon_pmic_read16);
    pmic_w = symbol_get(cannon_pmic_write16);
    if (pmic_r && pmic_w) {
        pr_info("cannon_amp: pmic id=%04x hwcid=%04x\n", pmic_r(0x0000), pmic_r(0x0008));
        v = pmic_r(VAUD18_CON0);
        pr_info("cannon_amp: VAUD18_CON0=%04x\n", v);
        retw = pmic_w(VAUD18_CON0, (u16)((v < 0 ? 0 : v) | 1));
        v = pmic_r(VAUD18_CON0);
        pr_info("cannon_amp: VAUD18 write=%d now %04x\n", retw, v);
    }

    if (pmic_r)
        symbol_put(cannon_pmic_read16);
    if (pmic_w)
        symbol_put(cannon_pmic_write16);
    pio = ioremap(PIN_BASE, 0x1000);
    if (!pio) return -ENOMEM;

    np = of_find_node_by_path("/i2c@11f00000");
    if (np) {
        /* The overlay can be visible before deferred pinctrl probe completes. */
        for (i = 0; i < 100; i++) {
            amp_bus = of_get_i2c_adapter_by_node(np);
            if (amp_bus)
                break;
            msleep(20);
        }
        of_node_put(np);
        if (!amp_bus) {
            iounmap(pio);
            return -ENODEV;
        }
        pr_info("cannon_amp: %s\n", amp_bus->name);
    }
    if (!amp_bus) {
        pin_mode(PIN_SCL, 0x3d0, 0, 4 * (PIN_SCL - 104));
        pin_mode(PIN_SDA, 0x3d0, 0, 4 * (PIN_SDA - 104));
        set_dir(PIN_SCL, 0); set_out(PIN_SCL, 0);
        set_dir(PIN_SDA, 0); set_out(PIN_SDA, 0);
    }
    pin_mode(PIN_RST, 0x410, 0, 4 * (PIN_RST - 136));
    set_dir(PIN_RST, 1);

    set_out(PIN_RST, 0); msleep(5);
    set_out(PIN_RST, 1); msleep(5);

    if (aw_write(0x64, 0x2c))
        pr_err("cannon_amp: i2c wake write failed\n");
    msleep(2);
    if (!aw_read(0x00, &id))
        pr_info("cannon_amp: AW87519 chip id 0x%02x\n", id);
    else
        pr_err("cannon_amp: AW87519 probe failed\n");

    for (i = 0; i < ARRAY_SIZE(aw87519_kspk_cfg); i += 2) {
        if (aw_write(aw87519_kspk_cfg[i], aw87519_kspk_cfg[i + 1])) {
            pr_err("cannon_amp: write 0x%02x=0x%02x failed\n", aw87519_kspk_cfg[i], aw87519_kspk_cfg[i + 1]);
            ret = -EIO;
            break;
        }
    }
    pr_info("cannon_amp: AW87519 speaker config %s\n", ret ? "failed" : "done");

    if (cannon_receiver_mode(0) < 0)
        pr_warn("cannon_amp: AW87359 speaker setup failed\n");
    {
        u8 r1 = 0, r2 = 0, r6 = 0, r9 = 0, r64 = 0, r69 = 0;
        aw_read(0x01, &r1); aw_read(0x02, &r2); aw_read(0x06, &r6);
        aw_read(0x09, &r9); aw_read(0x64, &r64); aw_read(0x69, &r69);
        pr_info("cannon_amp: regs 01=%02x 02=%02x 06=%02x 09=%02x 64=%02x 69=%02x\n",
                r1, r2, r6, r9, r64, r69);
    }
    return 0;
}

static void __exit cannon_amp_exit(void)
{
    if (amp_bus)
        i2c_put_adapter(amp_bus);
    if (pio) {
        set_out(PIN_RST, 0);
        iounmap(pio);
    }
}

module_init(cannon_amp_init);
module_exit(cannon_amp_exit);
MODULE_DESCRIPTION("Cannon AW87519 speaker amp bring-up");
MODULE_LICENSE("GPL");