import time
import ctypes as c,sys,threading,random,struct,os
from pathlib import Path
phone=sys.argv[1]=='phone'
card=0 if phone else int(sys.argv[1])
base=Path('/proc/asound/card%d'%card)
if phone:
 assert 'UAC2Gadget' in (base/'id').read_text()
else:
 assert (base/'usbid').read_text().strip()=='1d6b:0104'
 assert 'Cannon ACM + UAC2' in (base/'stream0').read_text()
lib=c.CDLL('libasound.so.2')
def check(n):
 if n<0:raise RuntimeError(n)
 return n
def pattern(seed):
 r=random.Random(seed)
 return b''.join(struct.pack('<hh',r.randrange(-2,3),r.randrange(-2,3)) for _ in range(480))
buf=pattern(int(phone)); expected=pattern(int(not phone))
handles=[]
for i in (0,1):
 h=c.c_void_p()
 check(lib.snd_pcm_open(c.byref(h),f'hw:{card},0'.encode(),i,1))
 check(lib.snd_pcm_nonblock(h,1))
 check(lib.snd_pcm_set_params(h,2,3,2,48000,0,100000))
 handles.append(h)
check(lib.snd_pcm_start(handles[1]))
results=[]
def run(i):
 h=handles[i];data=c.create_string_buffer(buf,1920);frames=0;errors=0;received=bytearray()
 fn=lib.snd_pcm_readi if i else lib.snd_pcm_writei
 deadline=time.monotonic()+4
 while time.monotonic()<deadline:
  offset=0 if i else frames%480
  rc=fn(h,c.byref(data,offset*4),480-offset)
  if rc in (-11,0):time.sleep(.002);continue
  if rc<0:
   print('err',i,rc)
   errors+=1
   if errors>10:break
   check(lib.snd_pcm_recover(h,rc,1));continue
  frames+=rc
  if i:received.extend(data.raw[:4*rc])
 count=received.count(expected) if i else 0
 print(sys.argv[1],'rx' if i else 'tx','frames',frames,'recoveries',errors,'matched_10ms_blocks' if i else '',count if i else '',flush=True)
 results.append(count>300 if i else frames>=96000)
 lib.snd_pcm_drop(h);lib.snd_pcm_close(h)
t=threading.Thread(target=run,args=(0,));t.start();run(1);t.join()
assert results==[True,True],results
