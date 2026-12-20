// SPDX-License-Identifier: GPL-2.0-only
/* 1280x720 S5K3L6 / GM1ST packed Bayer to RGB. One instance per recorder. */
typedef unsigned char u8;
typedef unsigned short u16;
#define W 1280
#define H 720
static u16 plane[W*H], previous[W*H];
static u8 table[3][1024];
static int initialized, red=175, blue=185, scale=100;
extern double pow(double, double);

static int clamp(int x,int lo,int hi) {return x<lo?lo:x>hi?hi:x;}
static int smooth(int old,int target) {return initialized?(7*old+target+4)/8:target;}

void develop(const u8 *raw,u8 *rgb,int mode)
{
	const int bars = mode == 1, grbg = mode != 0;
	int sums[4]={0}, count=0;
	for(int i=0;i<W*H;i+=4,raw+=5) {
		for(int k=0;k<4;k++) {
			int v=(raw[k]<<2)|((raw[4]>>(k*2))&3);
			int old=previous[i+k];
			if(initialized && !bars && (unsigned)(v-old+10)<=20)
				v=(v+old+1)/2;
			previous[i+k]=plane[i+k]=v;
		}
	}
	for(int y=0;y<H;y+=8)
		for(int x=0;x<W;x+=8) {
			u16 *p=plane+y*W+x;
			sums[0]+=p[0]; sums[1]+=p[1]; sums[2]+=p[W]; sums[3]+=p[W+1];
			count++;
		}
	int base=bars?0:64;
	int g=(sums[0]+sums[3])/(count*2)-base;
	int r=sums[grbg?1:2]/count-base, b=sums[grbg?2:1]/count-base;
	if(!bars && g>6) {
		red=smooth(red,clamp(g*100/clamp(r,1,1023),110,245));
		blue=smooth(blue,clamp(g*100/clamp(b,1,1023),110,245));
	}
	scale=smooth(scale,clamp(17000/clamp(g,1,1023),90,300));
	int gains[3]={red,100,blue};
	for(int c=0;c<3;c++)
		for(int v=0;v<1024;v++) {
			double t=(v-base)*gains[c]*scale/9600000.0;
			if(mode==2 && t>0.55) {
				double d=t-0.55;
				t=0.55+0.45*d/(0.45+d);
			}
			table[c][v]=bars?v>>2:t<=0?0:t>=1?255:(int)(255*pow(t,0.48)+0.5);
		}
	initialized=1;
	for(int y=0;y<H;y++) {
		int up=y?-W:W, down=y==H-1?-W:W;
		for(int x=0;x<W;x++) {
			int l=x?-1:1,h=x==W-1?-1:1;
			u16 *p=plane+y*W+x;
			int a=(p[l]+p[h]+1)/2, b=(p[up]+p[down]+1)/2;
			int diag=(p[up+l]+p[up+h]+p[down+l]+p[down+h]+2)/4;
			int green=((x^y)&1)?(a+b+1)/2:*p;
			int first=(x&1)?((y&1)?b:*p):((y&1)?diag:a);
			int second=(x&1)?((y&1)?a:diag):((y&1)?*p:b);
			*rgb++=table[0][grbg?first:second];
			*rgb++=table[1][green];
			*rgb++=table[2][grbg?second:first];
		}
	}
}
