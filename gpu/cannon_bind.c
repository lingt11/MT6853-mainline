// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/clk-provider.h>
#include <linux/clkdev.h>
#include "gpu.inc"

static int overlay;
static struct clk_hw *hw;
static struct clk_lookup *lookup;
static int __init bind_gpu(void)
{
 struct device_node *np;
 void __iomem *r;
 int err;
 u32 v;
 if(!of_machine_is_compatible("xiaomi,cannon")||!of_machine_is_compatible("mediatek,mt6853")) return -ENODEV;
 np=of_find_node_by_path("/gpu@13000000");
 if(!np) return -ENODEV;
 err=of_device_is_available(np)?-EBUSY:0;
 of_node_put(np);
 if(err) return err;
 r=ioremap(0x10006000,4096);
 if(!r) return -ENOMEM;
 v=readl(r+0x16c)&readl(r+0x170);
 iounmap(r);
 if((v&0xbc)!=0xbc) return -EHOSTDOWN;
 r=ioremap(0x13fbf000,4096);
 if(!r) return -ENOMEM;
 v=readl(r);
 iounmap(r);
 if(v&1) return -EHOSTDOWN;
 r=ioremap(0x13000000,4096);
 if(!r) return -ENOMEM;
 v=readl(r);
 iounmap(r);
 if(v!=0x90930000) return -ENODEV;
 hw=clk_hw_register_fixed_rate(NULL,"cannon-mfg390",NULL,0,390000000);
 if(IS_ERR(hw)) return PTR_ERR(hw);
 lookup=clkdev_hw_create(hw,NULL,"13000000.gpu");
 if(!lookup){clk_hw_unregister_fixed_rate(hw);return -ENOMEM;}
 err=of_overlay_fdt_apply(gpu_dtbo,sizeof(gpu_dtbo),&overlay,NULL);
 if(err){
  if(overlay && of_overlay_remove(&overlay)) return 0;
  clkdev_drop(lookup);
  clk_hw_unregister_fixed_rate(hw);
 }
 return err;
}
/* Keep the clock and overlay alive until reboot. */
module_init(bind_gpu);
MODULE_DESCRIPTION("Cannon MT6853 G57 Panfrost binding");
MODULE_LICENSE("GPL");
