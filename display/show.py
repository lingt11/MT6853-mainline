import ctypes as c, os
os.environ['MESA_SHADER_CACHE_DISABLE']='true'
from ctypes import c_void_p as P,c_int as I,c_uint as U,c_float as F,c_char_p as S
def fn(lib,name,ret,*args):
 f=getattr(lib,name);f.argtypes=args;f.restype=ret;return f
gb=c.CDLL('libgbm.so.1');e=c.CDLL('libEGL.so.1');g=c.CDLL('libGLESv2.so.2')
fd=os.open('/dev/dri/renderD128',os.O_RDWR)
dev=fn(gb,'gbm_create_device',P,I)(fd);assert dev
d=fn(e,'eglGetPlatformDisplay',P,U,P,P)(0x31d7,dev,None);assert d
assert fn(e,'eglInitialize',U,P,P,P)(d,None,None)
cfg=P();n=I()
a=(I*13)(0x3033,1,0x3040,4,0x3024,8,0x3023,8,0x3022,8,0x3021,8,0x3038)
choose=fn(e,'eglChooseConfig',U,P,P,P,I,P)
if not (choose(d,a,c.byref(cfg),1,c.byref(n)) and n.value):
 a[1]=0
 assert choose(d,a,c.byref(cfg),1,c.byref(n)) and n.value
ctx=fn(e,'eglCreateContext',P,P,P,P,P)(d,cfg,None,(I*3)(0x3098,2,0x3038));assert ctx
assert fn(e,'eglMakeCurrent',U,P,P,P,P)(d,None,None,ctx)
def gl(name,ret,*args):return fn(g,'gl'+name,ret,*args)
gs=gl('GetString',S,U)
print(gs(0x1f00),gs(0x1f01),gs(0x1f02),flush=True)
assert b'Mali' in gs(0x1f01) and b'Panfrost' in gs(0x1f01)
fb=U();rb=U()
gl('GenFramebuffers',None,I,P)(1,c.byref(fb));gl('BindFramebuffer',None,U,U)(0x8d40,fb)
gl('GenRenderbuffers',None,I,P)(1,c.byref(rb));gl('BindRenderbuffer',None,U,U)(0x8d41,rb)
gl('RenderbufferStorage',None,U,U,I,I)(0x8d41,0x8058,1080,2340)
gl('FramebufferRenderbuffer',None,U,U,U,U)(0x8d40,0x8ce0,0x8d41,rb)
assert gl('CheckFramebufferStatus',U,U)(0x8d40)==0x8cd5
prog=gl('CreateProgram',U)()
for kind,src in [(0x8b31,b'attribute vec2 pos;void main(){gl_Position=vec4(pos,0.,1.);}'),(0x8b30,b'precision mediump float;void main(){gl_FragColor=vec4(1.,0.55,0.06,1.);} ')]:
 sh=gl('CreateShader',U,U)(kind)
 gl('ShaderSource',None,U,I,P,P)(sh,1,c.byref(S(src)),None)
 gl('CompileShader',None,U)(sh)
 ok=I();gl('GetShaderiv',None,U,U,P)(sh,0x8b81,c.byref(ok));assert ok.value
 gl('AttachShader',None,U,U)(prog,sh)
gl('BindAttribLocation',None,U,U,S)(prog,0,b'pos')
gl('LinkProgram',None,U)(prog);gl('GetProgramiv',None,U,U,P)(prog,0x8b82,c.byref(ok));assert ok.value
gl('UseProgram',None,U)(prog)
gl('Viewport',None,I,I,I,I)(0,0,1080,2340)
gl('ClearColor',None,F,F,F,F)(0.02,0.55,0.70,1);gl('Clear',None,U)(0x4000)
v=(F*6)(-.78,.27,.78,.27,0,-.33)
gl('VertexAttribPointer',None,U,I,U,U,I,P)(0,2,0x1406,0,0,v)
gl('EnableVertexAttribArray',None,U)(0);gl('DrawArrays',None,U,I,I)(4,0,3)
gl("Finish",None)()
def attr(k):return open('/sys/class/graphics/fb0/'+k).read().strip()
assert (attr('name'),attr('stride'),attr('virtual_size'),attr('bits_per_pixel'))==('simpledrmdrmfb','4320','1080,2340','32')
pix=(c.c_ubyte*(4320*2340))()
gl('ReadPixels',None,I,I,I,I,U,U,P)(0,0,1080,2340,0x1908,0x1401,pix)
assert not gl('GetError',U)()
buf=bytearray(pix)
buf[0::4],buf[2::4]=buf[2::4],buf[0::4]
mid=4320*1170+540*4
print('BGRA',list(buf[:4]),list(buf[mid:mid+4]))
assert buf[mid+2]>245 and buf[0]>150
with open('/dev/fb0','r+b',buffering=0) as fb:
 assert fb.write(buf)==len(buf)
 fb.seek(0)
 print('fb match',fb.read(len(buf))==buf)
