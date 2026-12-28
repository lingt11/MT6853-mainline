// SPDX-License-Identifier: GPL-2.0-only
/* One-shot MT6853 bring-up for the cannon v10 image. Reset by reboot. */
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/delay.h>

static bool enable;
module_param(enable,bool,0400);
static const phys_addr_t addr[] = {0x10006000,0x10001000,0x10215000,
 0x10000000,0x1000c000,0x10026000,0x13fbf000,0x13000000};
static void __iomem *p[ARRAY_SIZE(addr)];
static int check_rails(void)
{
 static const u16 checks[][3] = {
  {8,0xffff,0x5930},{0x1708,1,1},{0x1726,127,56},{0x1728,1,1},
  {0x1f2e,1,1},{0x1f32,1,1},{0x1f36,0x7f00,0x2800}
 };
 void __iomem *q=p[5];
 unsigned int i,v;
 if (!(readl(q+0xca8)&BIT(15))) return -EBUSY;
 for(i=0;i<ARRAY_SIZE(checks);i++){
  if(readl_poll_timeout(q+0xca8,v,!(v&14),10,1000)) return -EBUSY;
  writel(checks[i][0],q+0xc80);
  if(readl_poll_timeout(q+0xca8,v,(v&14)==12,10,1000)) return -ETIMEDOUT;
  v=readl(q+0xc94)&0xffff;
  writel(1,q+0xca4);
  if((v&checks[i][1])!=checks[i][2]){
   pr_err("cannon-power: PMIC %x=%x mismatch\n",checks[i][0],v);
   return -ERANGE;
  }
 }
 return 0;
}
static int wait_mask(void __iomem *r,u32 mask,u32 expect)
{
 u32 v;
 return readl_poll_timeout(r,v,(v&mask)==expect,5,10000);
}
static int domain(int id)
{
 void __iomem *r=p[0]+0x308+4*id;
 u32 bit=BIT(id+2);
 writel(readl(r)|4,r);
 writel(readl(r)|8,r);
 if(wait_mask(p[0]+0x16c,bit,bit)||wait_mask(p[0]+0x170,bit,bit)) return -ETIMEDOUT;
 writel(readl(r)&~16U,r);
 writel(readl(r)&~2U,r);
 writel(readl(r)|1,r);
 writel(readl(r)&~256U,r);
 if(wait_mask(r,4096,0)) return -ETIMEDOUT;
 if(id==1){
  if((readl(p[2]+0x4c)&0x1800)!=0x1800) return -EIO;
  writel(0x600000,p[1]+0x2a4);
  writel(0x80,p[1]+0x718);
  writel(0x200000,p[1]+0x2ac);
  writel(0x60,p[1]+0x718);
  if(wait_mask(p[1]+0x724,0xe0,0)||wait_mask(p[1]+0x228,0x600000,0)||
     wait_mask(p[1]+0x258,0x200000,0)) return -ETIMEDOUT;
 }
 pr_info("cannon-power: MFG%d on con=%x\n",id,readl(r));
 return 0;
}
static int __init start_mfg(void)
{
 static const int ids[]={0,1,2,3,5};
 struct device_node *np;
 int i,err=-ENOMEM;
 u32 id;
 if(!of_machine_is_compatible("xiaomi,cannon")||!of_machine_is_compatible("mediatek,mt6853")) return -ENODEV;
 np=of_find_node_by_path("/gpu@13000000");
 if(!np) return -ENODEV;
 err=of_device_is_available(np) && of_find_property(np, "clocks", NULL) ? 0 : -ENODEV;
 of_node_put(np);
 if(err) return err;
 for(i=0;i<ARRAY_SIZE(p);i++){
  p[i]=ioremap(addr[i],4096);
  if(!p[i]){err=-ENOMEM;goto out;}
 }
 err=check_rails();
 if(err) goto out;
 err=-EBUSY;
 if(((readl(p[0]+0x16c)|readl(p[0]+0x170))&0xbc)||
    (readl(p[2]+0x4c)&0x1800)!=0x1800||
    (readl(p[4]+0x26c)&0x73fffff)!=0x31e0000||
    !(readl(p[4]+0x268)&1)||(readl(p[3]+0x50)&0x70000)!=0x30000) goto out;
 for(i=0;i<ARRAY_SIZE(ids);i++)
  if(readl(p[0]+0x308+4*ids[i])!=0x1112) goto out;
 pr_info("cannon-power: preflight OK 750/750mV, PLL 390MHz, enable=%d\n",enable);
 err=0;
 if(!enable) goto out;
 writel(BIT(18),p[3]+0x54);
 err=wait_mask(p[3]+0x50,BIT(18),BIT(18));
 if(err) goto out;
 for(i=0;i<ARRAY_SIZE(ids);i++){
  err=domain(ids[i]);
  if(err) goto out;
 }
 if((readl(p[0]+0x16c)&readl(p[0]+0x170)&0xbc)!=0xbc){err=-EIO;goto out;}
 writel(1,p[6]+8);
 err=wait_mask(p[6],1,0);
 if(err) goto out;
 udelay(10);
 id=readl(p[7]);
 pr_info("cannon-power: GPU_ID=%08x SHADER_PRESENT=%08x\n",id,readl(p[7]+0x100));
 if((id>>16)!=0x9093) err=-ENODEV;
out:
 if(err) pr_err("cannon-power: stopped %d step %d\n",err,i);
 for(i=0;i<ARRAY_SIZE(p);i++) if(p[i]) iounmap(p[i]);
 return err;
}
static void __exit done_mfg(void){}
module_init(start_mfg);
module_exit(done_mfg);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 cannon fixed frequency GPU initialisation");
