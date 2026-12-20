// SPDX-License-Identifier: GPL-2.0-only
/* One-shot MT6853 bring-up for the cannon v10 image. Reset by reboot. */
#include <linux/io.h>
#include <linux/device.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include "cannon_kbase_cold_board.h"
#include <linux/delay.h>

static bool enable;
module_param(enable,bool,0400);
static const phys_addr_t addr[] = {0x10006000,0x10001000,0x10215000,
 0x10000000,0x1000c000,0x13fbf000,0x13000000};
static void __iomem *p[ARRAY_SIZE(addr)];
extern int cannon_pmic_read16(u16 reg);

static int check_rails(void)
{
 static const u16 checks[][3] = {
  {8,0xffff,0x5930},{0x1708,1,1},{0x1726,127,56},{0x1728,1,1},
  {0x1f2e,1,1},{0x1f32,1,1},{0x1f36,0x7f00,0x2800}
 };
 int (*pmic_read16)(u16);
 unsigned int i;
 int ret=0;

 /* The battery driver owns the transport and serializes PMIC commands. */
 pmic_read16=symbol_get(cannon_pmic_read16);
 if(!pmic_read16) return -ENODEV;
 for(i=0;i<ARRAY_SIZE(checks);i++){
  int v=pmic_read16(checks[i][0]);

  if(v<0){
   ret=v;
   break;
  }
  if((v&checks[i][1])!=checks[i][2]){
   pr_err("cannon-power: PMIC %x=%x mismatch\n",checks[i][0],v);
   ret=-ERANGE;
   break;
  }
 }
 symbol_put(cannon_pmic_read16);
 return ret;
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
#if IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST)
static bool cold_issued;
static int cold_result=-EHOSTDOWN;
static struct device_node *cold_node;

int cannon_power_cold_status(struct device *dev);
int cannon_power_cold_status(struct device *dev)
{
 if(!cold_issued || cold_result) return cold_result;
 if(dev && dev->of_node != cold_node) return -ENODEV;
 if(!p[0] || !p[1] || !p[3] || !p[4] || !p[5]) return -ENODEV;
 if((readl(p[0]+0x16c)&readl(p[0]+0x170)&0xbc)!=0xbc ||
    (readl(p[5])&1) ||
    (readl(p[4]+0x26c)&0x73fffff)!=0x31e0000 ||
    !(readl(p[4]+0x268)&1) ||
    (readl(p[3]+0x50)&0x70000)!=0x70000 ||
    (readl(p[1]+0x724)&0xe0) ||
    (readl(p[1]+0x228)&0x600000) ||
    (readl(p[1]+0x258)&0x200000)) return -EHOSTDOWN;
 return check_rails();
}
EXPORT_SYMBOL_GPL(cannon_power_cold_status);
#endif

static int __init start_mfg(void)
{
 static const int ids[]={0,1,2,3,5};
 struct device_node *np;
 int i,err=-ENOMEM;
 u32 id;
 if(!of_machine_is_compatible("xiaomi,cannon")||!of_machine_is_compatible("mediatek,mt6853")) return -ENODEV;
 np=of_find_node_by_path("/gpu@13000000");
 if(!np) return -ENODEV;
 err=cannon_kbase_board_select(np);
#if IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST)
 if(err>0){
  struct device_node *supplier;

  if(!enable){of_node_put(np);return -EINVAL;}
  err=cannon_kbase_board_supply(np,&supplier);
  if(err){of_node_put(np);return err;}
  of_node_put(supplier);
  cold_node=of_node_get(np);
 }
#endif
 of_node_put(np);
 if(err<0) return err;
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
#if IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST)
 /* A partial physical transition has no supported warm retry. */
 if(cold_node){
  if(!try_module_get(THIS_MODULE)){err=-EBUSY;goto out;}
  cold_issued=true;
 }
#endif
 writel(BIT(18),p[3]+0x54);
 err=wait_mask(p[3]+0x50,BIT(18),BIT(18));
 if(err) goto out;
 for(i=0;i<ARRAY_SIZE(ids);i++){
  err=domain(ids[i]);
  if(err) goto out;
 }
 if((readl(p[0]+0x16c)&readl(p[0]+0x170)&0xbc)!=0xbc){err=-EIO;goto out;}
 writel(1,p[5]+8);
 err=wait_mask(p[5],1,0);
 if(err) goto out;
 udelay(10);
 id=readl(p[6]);
 pr_info("cannon-power: GPU_ID=%08x SHADER_PRESENT=%08x\n",id,readl(p[6]+0x100));
 if((id>>16)!=0x9093) err=-ENODEV;
out:
 if(err) pr_err("cannon-power: stopped %d step %d\n",err,i);
#if IS_ENABLED(CONFIG_MALI_CANNON_COLD_TEST)
 if(cold_issued){
  /* Return module-init success to retain its state on unknown power.
   * The exported status still rejects setup and propagation on error.
   */
  cold_result=err;
  return 0;
 }
 of_node_put(cold_node);
 cold_node=NULL;
#endif
 for(i=0;i<ARRAY_SIZE(p);i++) if(p[i]) iounmap(p[i]);
 return err;
}
static void __exit done_mfg(void){}
module_init(start_mfg);
module_exit(done_mfg);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6853 cannon fixed frequency GPU initialisation");
