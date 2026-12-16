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
import fcntl, time
assert __debug__, 'run without -O'
assert open('/sys/class/graphics/fb0/name').read().strip()=='mediatekdrmfb'
dr=c.CDLL('libdrm.so.2',use_errno=True)
kms=os.open('/dev/dri/card0',os.O_RDWR)
class Res(c.Structure):
 _fields_=[('nf',I),('fbs',P),('nc',I),('crtcs',c.POINTER(U)),('nn',I),('conns',c.POINTER(U))]
class Conn(c.Structure):
 _fields_=[('info',U*8),('nm',I),('modes',P)]
res=fn(dr,'drmModeGetResources',c.POINTER(Res),I)(kms).contents
assert res.nc==res.nn==1
crtc=res.crtcs[0]
conn=U(res.conns[0])
co=fn(dr,'drmModeGetConnector',c.POINTER(Conn),I,U)(kms,conn).contents
assert co.nm==1 and co.info[4]==1
mode=co.modes
assert (c.c_ushort.from_address(mode+4).value,c.c_ushort.from_address(mode+14).value)==(1080,2340)
old=fn(dr,'drmModeGetCrtc',c.POINTER(U),I,U)(kms,crtc)[1]
assert old
bo=(U*8)(2352,1088,32)
fcntl.ioctl(kms,0xc02064b2,bo)
prime=I()
assert fn(dr,'drmPrimeHandleToFD',I,I,U,U,P)(kms,bo[4],os.O_RDWR|os.O_CLOEXEC,c.byref(prime))==0,c.get_errno()
fmt=0x34325258
attrs=(I*13)(0x3057,1080,0x3056,2340,0x3271,fmt,0x3272,prime.value,0x3273,0,0x3274,bo[5],0x3038)
get=fn(e,'eglGetProcAddress',P,S)
create=c.CFUNCTYPE(P,P,P,U,P,P)(get(b'eglCreateImageKHR'))
img=create(d,None,0x3270,None,attrs)
assert img,hex(fn(e,'eglGetError',U)())
c.CFUNCTYPE(None,U,P)(get(b'glEGLImageTargetRenderbufferStorageOES'))(0x8d41,img)
assert not gl('GetError',U)()
gl('FramebufferRenderbuffer',None,U,U,U,U)(0x8d40,0x8ce0,0x8d41,rb)
assert gl('CheckFramebufferStatus',U,U)(0x8d40)==0x8cd5
prog=gl('CreateProgram',U)()
for kind,src in [(0x8b31,b'attribute vec2 pos;void main(){gl_Position=vec4(pos,0.,1.);}'),(0x8b30,b'precision mediump float;void main(){gl_FragColor=vec4(0.18,1.,0.63,1.);} ')]:
 sh=gl('CreateShader',U,U)(kind)
 gl('ShaderSource',None,U,I,P,P)(sh,1,c.byref(S(src)),None)
 gl('CompileShader',None,U)(sh)
 ok=I();gl('GetShaderiv',None,U,U,P)(sh,0x8b81,c.byref(ok));assert ok.value
 gl('AttachShader',None,U,U)(prog,sh)
gl('BindAttribLocation',None,U,U,S)(prog,0,b'pos')
gl('LinkProgram',None,U)(prog);gl('GetProgramiv',None,U,U,P)(prog,0x8b82,c.byref(ok));assert ok.value
gl('UseProgram',None,U)(prog)
gl('Viewport',None,I,I,I,I)(0,0,1080,2340)
gl('ClearColor',None,F,F,F,F)(0.16,0.04,0.42,1);gl('Clear',None,U)(0x4000)
v=(F*6)(-.78,.27,.78,.27,0,-.33)
gl('VertexAttribPointer',None,U,I,U,U,I,P)(0,2,0x1406,0,0,v)
gl('EnableVertexAttribArray',None,U)(0);gl('DrawArrays',None,U,I,I)(4,0,3)
gl("Finish",None)()
assert not gl('GetError',U)()
fid=U()
rc=fn(dr,'drmModeAddFB2',I,I,U,U,U,P,P,P,P,U)(kms,1080,2340,fmt,(U*4)(bo[4]),(U*4)(bo[5]),(U*4)(),c.byref(fid),0)
assert rc==0,(rc,c.get_errno())
set_mode=fn(dr,'drmModeSetCrtc',I,I,U,U,U,U,P,I,P)
def present(f):
 rc=set_mode(kms,crtc,f,0,0,c.byref(conn),1,mode)
 assert rc==0,(rc,c.get_errno())
try:
 present(fid)
 assert fn(dr,'drmModeGetCrtc',c.POINTER(U),I,U)(kms,crtc)[1]==fid.value
 print('Panfrost DMA-BUF -> mediatekdrmfb',fid.value,'stride',bo[5],flush=True)
 time.sleep(10)
finally:
 present(old)
