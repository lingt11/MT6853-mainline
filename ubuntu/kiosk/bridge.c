#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <stdint.h>
typedef void *P;
typedef unsigned int U;
typedef unsigned long X;
static P (*get)(const char*);
static P xd,vis;
static int depth;
extern P XOpenDisplay(const char*);
extern int XDefaultScreen(P),XDefaultDepth(P,int);
extern P XDefaultVisual(P,int);
extern X XVisualIDFromVisual(P);
extern int XGetGeometry(P,X,X*,int*,int*,U*,U*,U*,U*);
extern P XCreateImage(P,P,U,int,int,char*,U,U,int,int);
extern P XCreateGC(P,X,X,P);
extern int XPutImage(P,X,P,P,int,int,int,int,U,U),XDestroyImage(P),XFreeGC(P,P),XFlush(P);
static struct win{P s,gc,img;X w;U width,height;char *data;struct win*next;}*wins;
#define FUN(n,t,...) ((t(*)(__VA_ARGS__))get("egl"#n))
__attribute__((constructor)) static void init(void){
 P lib=dlopen("/usr/lib/aarch64-linux-gnu/libEGL.so.1",RTLD_NOW|RTLD_LOCAL);
 if(lib)get=dlsym(lib,"eglGetProcAddress");
}
P eglGetPlatformDisplay(U p,P x,const intptr_t *a){
 if(!xd){xd=XOpenDisplay(NULL);if(!xd)return NULL;int n=XDefaultScreen(xd);vis=XDefaultVisual(xd,n);depth=XDefaultDepth(xd,n);}
 return FUN(GetPlatformDisplay,P,U,P,P)(0x31dd,NULL,NULL);
}
P eglGetDisplay(P x){return eglGetPlatformDisplay(0,x,NULL);}
U eglGetConfigAttrib(P d,P c,int k,int *v){
 U ok=FUN(GetConfigAttrib,U,P,P,int,int*)(d,c,k,v);
 if(ok && k==0x3033 && (*v&1))*v|=4;
 if(ok && k==0x302e)*v=XVisualIDFromVisual(vis);
 if(ok && k==0x302f)*v=4;
 return ok;
}
U eglChooseConfig(P d,const int*a,P*out,int max,int*n){
 int tmp[129],i=0;
 if(a){for(;i<128 && a[i]!=0x3038;i+=2){
 tmp[i]=a[i];tmp[i+1]=a[i+1];
 if(a[i]==0x3033)tmp[i+1]=1;
 if(a[i]==0x302e||a[i]==0x302f)tmp[i+1]=-1;
 }tmp[i]=0x3038;}
 return FUN(ChooseConfig,U,P,const int*,P*,int,int*)(d,a?tmp:NULL,out,max,n);
}
P eglCreateWindowSurface(P d,P c,X w,const int*a){
 X root;int x,y;U width,height,b,dep;
 if(!XGetGeometry(xd,w,&root,&x,&y,&width,&height,&b,&dep)||!width||!height||width>4096||height>4096)return NULL;
 int at[]={0x3057,width,0x3056,height,0x3038};
 P s=FUN(CreatePbufferSurface,P,P,P,int*)(d,c,at);
 if(!s)return NULL;
 struct win*f=calloc(1,sizeof *f);if(!f)goto fail;
 f->s=s;f->w=w;f->width=width;f->height=height;f->data=calloc(width*height,4);
 if(!f->data)goto fail;
 f->img=XCreateImage(xd,vis,dep,2,0,f->data,width,height,32,4*width);
 if(!f->img)goto fail;
 f->gc=XCreateGC(xd,w,0,NULL);f->next=wins;wins=f;return s;
fail:
 if(f){free(f->data);free(f);} FUN(DestroySurface,U,P,P)(d,s);return NULL;
}
U eglDestroySurface(P d,P s){
 for(struct win**q=&wins;*q;q=&(*q)->next)if((*q)->s==s){
 struct win*f=*q;*q=f->next;XFreeGC(xd,f->gc);XDestroyImage(f->img);free(f);break;}
 return FUN(DestroySurface,U,P,P)(d,s);
}
U eglSwapBuffers(P d,P s){
 for(struct win*f=wins;f;f=f->next)if(f->s==s){
 void (*readpx)(int,int,int,int,U,U,P)=get("glReadPixels");
 void (*gi)(U,int*)=get("glGetIntegerv");void (*bind)(U,U)=get("glBindFramebuffer");
 void (*buf)(U,U)=get("glBindBuffer");void (*ps)(U,int)=get("glPixelStorei");
 int fb,pbo,params[4];U keys[]={0x0d05,0x0d02,0x0d03,0x0d04};
 gi(0x8caa,&fb);gi(0x88ed,&pbo);buf(0x88eb,0);
 for(int k=0;k<4;k++){gi(keys[k],params+k);ps(keys[k],k?0:4);}
 bind(0x8ca8,0);
 readpx(0,0,f->width,f->height,0x80e1,0x1401,f->data);
 bind(0x8ca8,fb);
 for(int k=0;k<4;k++)ps(keys[k],params[k]);
 buf(0x88eb,pbo);
 U size=f->width*4;char row[size];
 for(U y=0;y<f->height/2;y++){
 char*top=f->data+y*size,*bot=f->data+(f->height-1-y)*size;
 memcpy(row,top,size);memcpy(top,bot,size);memcpy(bot,row,size);}
 XPutImage(xd,f->w,f->gc,f->img,0,0,0,0,f->width,f->height);XFlush(xd);break;
 }
 return FUN(SwapBuffers,U,P,P)(d,s);
}
P eglGetProcAddress(const char*n){
#define WRAP(x) if(!strcmp(n,#x))return x
 WRAP(eglGetDisplay);WRAP(eglGetPlatformDisplay);WRAP(eglChooseConfig);WRAP(eglGetConfigAttrib);
 WRAP(eglCreateWindowSurface);WRAP(eglSwapBuffers);WRAP(eglDestroySurface);
 if(!strcmp(n,"eglGetPlatformDisplayEXT"))return eglGetPlatformDisplay;
 return get(n);
}
