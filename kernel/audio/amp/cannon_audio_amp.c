// SPDX-License-Identifier: GPL-2.0
// Cannon AW87519 and AW87359 on I2C6.
#include <linux/module.h>
#include <linux/io.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/delay.h>

#define PIN_BASE 0x10005000
#define AW87519_ADDR 0x58
#define AW87359_ADDR 0x59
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

static int aw_write_addr(u8 addr, u8 reg, u8 val)
{
    u8 bytes[] = { reg, val };
    struct i2c_msg msg = { .addr = addr, .len = 2, .buf = bytes };

    for (int try = 0; try < 5; try++) {
        if (i2c_transfer(amp_bus, &msg, 1) == 1)
            return 0;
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
    struct i2c_msg msgs[] = {
        { .addr = addr, .len = 1, .buf = &reg },
        { .addr = addr, .len = 1, .flags = I2C_M_RD, .buf = val },
    };

    return i2c_transfer(amp_bus, msgs, 2) == 2 ? 0 : -EIO;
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
static int mode;
static bool speaker_on, receiver_on;
module_param(speaker_on, bool, 0444);
module_param(receiver_on, bool, 0444);

extern int cannon_amp_attach(int (*set)(unsigned int, bool));
static typeof(&cannon_amp_attach) attach;

static int receiver_program(int profile)
{
    const u8 *cfg = profile ? aw87359_drcv_cfg : aw87359_dspk_cfg;
    u8 id;
    int i;

    static_assert(sizeof(aw87359_drcv_cfg) == sizeof(aw87359_dspk_cfg));
    for (i = 0; i < 5; i++) {
        if (!aw_read_addr(AW87359_ADDR, 0, &id) && id == 0x59)
            break;
        usleep_range(2000, 2500);
    }
    if (i == 5)
        return -ENODEV;
    for (i = 0; i < sizeof(aw87359_dspk_cfg); i += 2) {
        if (aw_write_addr(AW87359_ADDR, cfg[i], cfg[i + 1])) {
            aw_write_addr(AW87359_ADDR, 1, 0);
            return -EIO;
        }
    }
    return 0;
}

int cannon_receiver_mode(int profile);
int cannon_receiver_mode(int profile)
{
    int ret = 0;

    mutex_lock(&amp_lock);
    if (profile < 0) {
        ret = mode;
    } else if (profile > 1) {
        ret = -EINVAL;
    } else if (profile != mode) {
        if (receiver_on)
            ret = receiver_program(profile);
        if (!ret) {
            mode = profile;
            ret = 1;
        } else {
            receiver_on = false;
        }
    }
    mutex_unlock(&amp_lock);
    return ret;
}
EXPORT_SYMBOL_GPL(cannon_receiver_mode);

static int speaker_start(void)
{
    u8 id;
    int i;

    set_out(PIN_RST, 0);
    msleep(5);
    set_out(PIN_RST, 1);
    msleep(5);
    if (aw_write(0x64, 0x2c))
        goto fail;
    msleep(2);
    if (aw_read(0, &id) || id != 0x59)
        goto fail;
    for (i = 0; i < ARRAY_SIZE(aw87519_kspk_cfg); i += 2)
        if (aw_write(aw87519_kspk_cfg[i], aw87519_kspk_cfg[i + 1]))
            goto fail;
    return 0;
fail:
    set_out(PIN_RST, 0);
    return -EIO;
}

static int amp_power(unsigned int id, bool on)
{
    int ret = 0;

    mutex_lock(&amp_lock);
    if (id == 0) {
        if (!on)
            set_out(PIN_RST, 0);
        else if (!speaker_on)
            ret = speaker_start();
        speaker_on = on && !ret;
    } else if (id == 1) {
        if (!on)
            ret = aw_write_addr(AW87359_ADDR, 1, 0);
        else if (!receiver_on)
            ret = receiver_program(mode);
        if (!ret)
            receiver_on = on;
    } else {
        ret = -EINVAL;
    }
    mutex_unlock(&amp_lock);
    if (ret)
        pr_err_ratelimited("cannon_amp: output %u power %d failed: %d\n",
                           id, on, ret);
    return ret;
}

static int __init cannon_amp_init(void)
{
    struct device_node *np;
    int i, ret = 0;
    int (*pmic_r)(u16) = NULL;
    int (*pmic_w)(u16, u16) = NULL;
    int v, retw;


    pmic_r = symbol_get(cannon_pmic_read16);
    pmic_w = symbol_get(cannon_pmic_write16);
    if (pmic_r && pmic_w) {
        pr_info("cannon_amp: pmic id=%04x hwcid=%04x\n", pmic_r(0x0000), pmic_r(0x0008));
        v = pmic_r(VAUD18_CON0);
        pr_info("cannon_amp: VAUD18_CON0=%04x\n", v);
        retw = v < 0 ? v : (v & 1) ? 0 : pmic_w(VAUD18_CON0, v | 1);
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
        iounmap(pio);
        return -ENODEV;
    }
    pin_mode(PIN_RST, 0x410, 0, 4 * (PIN_RST - 136));
    set_dir(PIN_RST, 1);

    /* VAUD18 is shared with the jack detector. Only gate the two PAs. */
    set_out(PIN_RST, 0);
    ret = amp_power(1, false);
    if (ret)
        goto fail;
    attach = symbol_get(cannon_amp_attach);
    if (!attach) {
        ret = -ENODEV;
        goto fail;
    }
    ret = attach(amp_power);
    if (!ret)
        return 0;
    symbol_put(cannon_amp_attach);
    amp_power(0, false);
    amp_power(1, false);
fail:
    i2c_put_adapter(amp_bus);
    iounmap(pio);
    return ret;
}

static void __exit cannon_amp_exit(void)
{
    attach(NULL);
    symbol_put(cannon_amp_attach);
    amp_power(0, false);
    amp_power(1, false);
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
MODULE_SOFTDEP("pre: cannon-hw-bus");
