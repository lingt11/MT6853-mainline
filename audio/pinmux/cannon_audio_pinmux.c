// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/io.h>

#define PIN_BASE 0x10005000
static int __init cannon_pinmux_init(void)
{
    void __iomem *base = ioremap(PIN_BASE, 0x1000);
    u32 v;
    if (!base)
        return -ENOMEM;
    v = readl(base + 0x340);
    v  &= ~(0xfU << (4 * (33 - 32)));
    v  |=  (1U << (4 * (33 - 32)));
    v  &= ~(0xfU << (4 * (34 - 32)));
    v  |=  (1U << (4 * (34 - 32)));
    v  &= ~(0xfU << (4 * (36 - 32)));
    v  |=  (1U << (4 * (36 - 32)));
    writel(v, base + 0x340);
    v = readl(base + 0x430);
    v  &= ~(0xfU << (4 * (152 - 152)));
    v  |=  (1U << (4 * (152 - 152)));
    v  &= ~(0xfU << (4 * (153 - 152)));
    v  |=  (1U << (4 * (153 - 152)));
    v  &= ~(0xfU << (4 * (154 - 152)));
    v  |=  (1U << (4 * (154 - 152)));
    v  &= ~(0xfU << (4 * (155 - 152)));
    v  |=  (1U << (4 * (155 - 152)));
    v  &= ~(0xfU << (4 * (159 - 152)));
    v  |=  (1U << (4 * (159 - 152)));
    writel(v, base + 0x430);
    v = readl(base + 0x440);
    v  &= ~(0xfU << (4 * (160 - 160)));
    v  |=  (1U << (4 * (160 - 160)));
    writel(v, base + 0x440);
    iounmap(base);
    pr_info("cannon_audio_pinmux: audio pins set\n");
    return 0;
}
static void __exit cannon_pinmux_exit(void) {}
module_init(cannon_pinmux_init);
module_exit(cannon_pinmux_exit);
MODULE_DESCRIPTION("Cannon audio pinmux setup");
MODULE_LICENSE("GPL");