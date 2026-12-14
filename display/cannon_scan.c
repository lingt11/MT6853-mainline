// SPDX-License-Identifier: GPL-2.0-only
#define pr_fmt(fmt) "cannon-scan: " fmt
#include <linux/module.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/delay.h>
#define R(o) readl(a+(o))
static int __init scan(void)
{
 void __iomem *a;
 u32 p,q,g,h,i,j,l;
 if (!of_machine_is_compatible("xiaomi,cannon")) return -ENODEV;
 a=ioremap(0x10006000,4096);
 if (!a) return -ENOMEM;
 p=R(0x16c); q=R(0x170);
 pr_info("power=%x/%x con=%x\n",p,q,R(0x350));
 iounmap(a);
 if (!(p&q&BIT(20))) return 0;
 a=ioremap(0x14000000,0x14000);
 if (!a) return -ENOMEM;
 g=R(0x100); h=R(0x110);
 pr_info("gates=%x/%x\n",g,h);
 if (!(g&BIT(19)) && !(h&1))
  pr_info("dsi start=%x mode=%x ps=%x lines=%u\n",R(0x13000),R(0x13014),R(0x1301c),R(0x1302c));
 if (!(g&BIT(3))) {
  l=R(0x712c); udelay(100);
  pr_info("rdma=%x %x/%x pitch=%u addr=%x line=%u->%u\n",R(0x7010),R(0x7014),R(0x7018),R(0x702c),R(0x7f00),l,R(0x712c));
 }
 for(i=0;i<2;i++) {
  u32 b=0x5000+i*4096;
  if(g&BIT(2+i*2)) continue;
  pr_info("ovl%u en=%x src=%x\n",i,R(b+0xc),R(b+0x2c));
  for(j=0;j<(i?2:4);j++) if(R(b+0x2c)&BIT(j)){
   u32 k=b+j*0x20;
   pr_info("L%u ctl=%x size=%x addr=%x pitch=%x\n",j,R(k+0x30),R(k+0x38),R(b+0xf40+j*0x20),R(k+0x44));
  }
 }
 if (!(g&BIT(2)) && R(0x5f60)==0x7c854000 && R(0x5064)==4320) {
  void __iomem *fb=ioremap_wc(0x7c854000,4320*2340);
  if(fb) {
   pr_info("scanout corner=%08x center=%08x\n",readl(fb),readl(fb+1170*4320+540*4));
   iounmap(fb);
  }
 }
 iounmap(a);
 return 0;
}
static void __exit done(void){}
module_init(scan);module_exit(done);MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Cannon scanout check");
