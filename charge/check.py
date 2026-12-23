"""Compile the actual decision functions with stubbed register and sensor I/O."""
from pathlib import Path as P
import subprocess
limits=P('limits.inc').read_text().split('/* Polling')[0]
limits=limits[:limits.index('static int data_state')]+'static int data_state(void){return data;}\n'+limits[limits.index('static void check_supply'):]
guard=P('guard.inc').read_text()
decide=guard[guard.index('static bool low_samples_qualified'):guard.index('static void monitor(struct work_struct *work)\n{')]
code='''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
typedef unsigned long long u64;
#define USB_BASE_MA 500
#define GUARD_HOT_STOP 430
#define GUARD_HOT_RESTART 410
#define CHARGE_AICR_REG 0x98
#define BIT(x) (1u<<(x))
#define READ_ONCE(x) (x)
#define module_param(a,b,c)
#define MODULE_PARM_DESC(a,b)
#define USB_STATE_CONFIGURED 7
int data=7;
#define min(a,b) ((a)<(b)?(a):(b))
#define pr_info(...)
#define pr_warn_ratelimited(...)
enum {POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_TEMP, POWER_SUPPLY_PROP_VOLTAGE_NOW, POWER_SUPPLY_PROP_CURRENT_NOW, POWER_SUPPLY_PROP_CAPACITY};
int values[]={1,250,3800000,300000,49}, bat,usb;
int sensor(int s,int p,int *v){*v=values[p];return 0;}
int cc=0,power=8,det=128,type=48;
int tcpc_read(int a){return a==0x1d?cc:power;}
int regs[256]={[0]=0x53,[0x12]=0x1b,[0xe0]=128,[0x16]=10,[0x13]=0x22,[0x17]=0x10};
int get_reg(int a){return a==0x22?det:a==0x27?type:regs[a];}
int transfer(int a,int v){regs[a]=v;return 0;}
struct chip_state {int ctrl,stat,path,pwr,timer,aicr,ichg,cv;};
#define pr_info_ratelimited(...)
''' +guard[guard.index('static bool same_path'):guard.index('#include "limits.inc"')]+'''
int change_enable(struct chip_state *st,bool on){regs[0x12]=st->ctrl=(st->ctrl&~1)|on;return 0;}
u64 low_since,last_low_sample,last_tick,active_seconds,clock_sec;
int owned,holding,fault,rest_pct,thermal_inhibit;
u64 ktime_get_seconds(void){return clock_sec;}
''' + limits+decide+'''
int main(void){
 struct chip_state s={.ctrl=0x1b,.pwr=128,.timer=2,.aicr=0x22,.ichg=0x10,.cv=0x5a};
 pm_registered=true;
 regs[0xe0]=0xa0;assert(same_path(&s));
 regs[0xe0]=0xc0;assert(!same_path(&s));
 regs[0xe0]=0x90;assert(!same_path(&s));
 regs[0xe0]=0;assert(!same_path(&s));
 regs[0xe0]=128;
 for(clock_sec=1;clock_sec<=610;clock_sec++)assert(!decide(&s,clock_sec)&&s.ctrl==27&&s.aicr==34);
 rated_1a=true;
 for(int i=0;i<12;i++){
  int old=s.aicr>>2;
  assert(!decide(&s,610));
  assert((s.aicr>>2)<=old+2);
 }
 assert(s.aicr==74 && s.ichg==36);
 regs[0xe0]=192;s.pwr|=64;assert(!decide(&s,610)&&!rated_1a&&mivr_latched&&s.aicr==34&&s.ichg==16);
 regs[0xe0]=0;s.pwr=0;values[0]=0;assert(!decide(&s,610)&&!mivr_latched);
 regs[0xe0]=128;s.pwr=128;values[0]=1;assert(!decide(&s,610)&&s.aicr==34);
 regs[0x16]=12;
 rated_1500ma=true;
 for(int i=0;i<24;i++){
  int old=s.aicr>>2;
  assert(!decide(&s,610) && (s.aicr>>2)<=old+2 && (s.ichg>>2)<=14);
 }
 assert(s.aicr==114 && s.ichg==56);
 regs[0xe0]=192;s.pwr=192;assert(!decide(&s,610)&&!rated_1500ma&&mivr_latched&&s.aicr==34&&s.ichg==16);
 regs[0xe0]=0;s.pwr=0;values[0]=0;assert(!decide(&s,610)&&!mivr_latched);
 regs[0xe0]=128;s.pwr=128;values[0]=1;
 rated_1500ma=true;cc=0x11;assert(!decide(&s,610)&&!rated_1500ma&&s.aicr==34);cc=0;
 rated_1500ma=true;data=0;assert(!decide(&s,610)&&!rated_1500ma&&s.aicr==34);
 rated_1a=true;data=0;assert(!decide(&s,610)&&!rated_1a&&s.aicr==34);
 dedicated_1500ma=true;type=32;
 assert(!decide(&s,610)&&s.aicr==34);
 data=7;
 for(int i=0;i<24;i++)assert(!decide(&s,610));
 assert(s.aicr==90 && s.ichg==44);
 regs[0xe0]=192;s.pwr=192;assert(!decide(&s,610)&&mivr_latched&&s.aicr==34);
 regs[0xe0]=128;s.pwr=128;assert(!decide(&s,610)&&source_budget()==500);
 regs[0xe0]=0;s.pwr=0;values[0]=0;assert(!decide(&s,610)&&!mivr_latched);
 regs[0xe0]=128;s.pwr=128;values[0]=1;
 values[4]=90;assert(!decide(&s,611)&&s.ctrl==26&&holding);
 values[4]=81;assert(!decide(&s,612)&&s.ctrl==26);
 values[4]=80;
 for(clock_sec=613;clock_sec<673;clock_sec++)assert(!decide(&s,clock_sec)&&s.ctrl==26);
 assert(!decide(&s,673)&&s.ctrl==27);
 assert(dedicated_1500ma && source_budget()==1200);
 for(int i=0;i<24;i++)assert(!decide(&s,673));
 assert(s.aicr==90 && s.ichg==44);
 data=0;assert(!decide(&s,673)&&s.aicr==34);
 dedicated_1500ma=false;type=48;
 puts("PASS persistent SDP policy, MIVR lockout, detach, hold and resume");
 values[1]=430;assert(decide(&s,674)==-ERANGE&&s.ctrl==26);
 power=12;cc=0x11;assert(source_budget()==500);
 cc=0x12;assert(source_budget()==1500);
 cc=0x1c;assert(source_budget()==2000);
 cc=0x13;power=8;assert(source_budget()==500);
 power=12;cc=0x1f;assert(source_budget()==500);
 cc=0x11;type=64;assert(source_budget()==1500);
 det=0;assert(source_budget()==500);
 assert(!apply_budget(&s,2000)&&s.aicr==154&&s.ichg==56);
 assert(!apply_budget(&s,500)&&s.aicr==34&&s.ichg==16);
 values[1]=250;values[4]=75;det=128;type=48;cc=0x13;power=12;
 holding=owned=fault=0;s.ctrl=regs[0x12]=27;
 for(int i=0;i<25;i++){
  int old=s.aicr>>2;
  assert(!decide(&s,700));
  assert((s.aicr>>2)<=old+2);
 }
 assert(s.aicr==154&&s.ichg==56);
 values[2]=4100000;assert(!decide(&s,701)&&s.aicr==74&&s.ichg==36);
 values[2]=4200000;assert(!decide(&s,702)&&s.aicr==34&&s.ichg==16);
 for(int i=0;i<120;i++){
  values[2]=i%2?4195000:4201000;
  assert(!decide(&s,703+i)&&s.aicr==34&&s.ichg==16);
 }
 values[2]=4050000;
 for(int i=0;i<29;i++)assert(!decide(&s,823+i)&&s.aicr==34);
 for(int i=0;i<20;i++)assert(!decide(&s,852+i));
 assert(s.aicr==74&&s.ichg==36);
 values[2]=3980000;
 for(int i=0;i<29;i++)assert(!decide(&s,872+i)&&s.aicr==74);
 for(int i=0;i<20;i++)assert(!decide(&s,901+i));
 assert(s.aicr==154&&s.ichg==56);
 cc=0;power=8;assert(!decide(&s,922)&&s.aicr==34&&s.ichg==16);
 puts("PASS 1.5A attachment, 2A Type-C ramp, 1.5A charge cap, 4.2 V oscillation, two recovery bands, source loss");
 puts("PASS hysteresis, thermal cutoff, steady charge, port limits, preserved low bits");
 {
  struct chip_state m = { .path = 0, .ctrl = 0x1b,
   .aicr = 0x22, .cv = 0x5a, .ichg = 0x10, .pwr = 0xa0 };
  regs[0] = 0x53; regs[0x11] = 0; regs[0x12] = 0x1b;
  regs[0x13] = 0x22; regs[0x17] = 0x10; regs[0xe0] = 0xc0;
  mivr_latched = false; rated_1500ma = true; source_ma = 1500;
  assert(apply_budget(&m, 1500) == -ERANGE);
  assert(mivr_latched && !rated_1500ma && source_ma == 500);
  puts("PASS MIVR budget failure falls back to 500 mA");
 }
}
'''
from tempfile import TemporaryDirectory
with TemporaryDirectory() as tmp:
    binary = P(tmp) / 'check'
    subprocess.run(['clang', '-x', 'c', '-', '-o', binary],
                   input=code, text=True, check=True)
    subprocess.run([binary], check=True)
