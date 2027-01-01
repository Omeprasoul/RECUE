/* Compile instead of waveform.c. Its implementation is included unchanged;
 * this adds read-only access to precomputed leaves without a PCM rescan. */
#include "waveform.c"
#include "chromatic090.h"
struct RcuChroma090 {size_t frames,stride,count;unsigned char classes[];};
static const uint32_t palette090[16]={
 0x777b84,0xe04949,0xe87b42,0xe5a440,0xd0b74e,0x9dbc51,0x58b663,0x51b99b,
 0x56bec9,0x589fdb,0x6695dd,0x9c77db,0xc566cf,0xda669d,0xd3d7dc,0xc38976
};
/* Prototypes in relative POWER, preserving ratios lost by the old .35 bits.
 * Band crossovers remain200/2500Hz; this is finer quantisation, not a new FFT. */
#ifndef RC_ALPHA25
static const double directions090[15][3]={
 {1,0,0},{1,.33,0},{1,.67,0},{1,1,0},{.5,1,0},{0,1,0},{0,1,.5},
 {0,1,1},{0,.5,1},{0,0,1},{.5,0,1},{1,0,1},{1,0,.5},{1,1,1},{1,.4,.3}
};
#else
static inline double squared25(double x){return x*x;}
#endif
unsigned rcu_chroma090_class(const RcuWavePeak *p)
{
 if(!p)return 0;
 double largest=0;
 for(unsigned k=0;k<3;k++){
  if(!isfinite(p->energy[k]) || p->energy[k]<0)return 0;
  if(p->energy[k]>largest)largest=p->energy[k];
 }
 if(!(largest>1e-20))return 0;
#ifdef RC_ALPHA17
 /* All palette candidates use the same normalized energy. Keep the original
  * binary64 divisions and the original order of distance accumulation. */
 double normalized[3];
 for(unsigned k=0;k<3;k++)normalized[k]=p->energy[k]/largest;
#endif
 unsigned best=1;double distance=INFINITY;
#ifdef RC_ALPHA25
 /* The fifteen palette directions share coordinates. Reuse their squared
  * differences and keep the original (x+y)+z evaluation and first-hit ties. */
 double x=normalized[0],y=normalized[1],z=normalized[2];
 double x0=squared25(x),xh=squared25(x-.5),x1=squared25(x-1);
 double y0=squared25(y),y1=squared25(y-1);
 double z0=squared25(z),zh=squared25(z-.5),z1=squared25(z-1);
 const double d[15]={
   (x1+y0)+z0,(x1+squared25(y-.33))+z0,(x1+squared25(y-.67))+z0,
   (x1+y1)+z0,(xh+y1)+z0,(x0+y1)+z0,(x0+y1)+zh,(x0+y1)+z1,
   (x0+squared25(y-.5))+z1,(x0+y0)+z1,(xh+y0)+z1,(x1+y0)+z1,
   (x1+y0)+zh,(x1+y1)+z1,(x1+squared25(y-.4))+squared25(z-.3)
 };
 for(unsigned c=0;c<15;c++)if(d[c]<distance){distance=d[c];best=c+1;}
#else
 for(unsigned c=0;c<15;c++){
  double d=0;
#ifdef RC_ALPHA17
  for(unsigned k=0;k<3;k++){double v=normalized[k]-directions090[c][k];d+=v*v;}
#else
  for(unsigned k=0;k<3;k++){double v=p->energy[k]/largest-directions090[c][k];d+=v*v;}
#endif
  if(d<distance){distance=d;best=c+1;}
 }
#endif
 return best;
}
unsigned rcu_chroma090_glyph(float a,unsigned c)
{
 if(!(a>0) || !isfinite(a))return 0;
 if(a>1)a=1;
 unsigned height=(unsigned)ceilf(a*31);if(height>31)height=31;
 return (c<16?c:0)*32+height;
}
uint32_t rcu_chroma090_rgb(unsigned c){return palette090[c<16?c:0];}
unsigned rcu_chroma090_index(uint32_t identity)
{
 if(!(identity&0x80000000u))return 0;
 for(unsigned c=1;c<16;c++)if((identity&0x00ffffffu)==palette090[c])return c;
 return 0;
}
RcuChroma090 *rcu_chroma090_create(const RcuWaveform *w)
{
 if(!w)return NULL;
 size_t n=w->frames/w->stride+(w->frames%w->stride!=0);
 if(!n || n>32768 || n>SIZE_MAX-sizeof(RcuChroma090))return NULL;
 RcuChroma090 *c=malloc(sizeof(*c)+n);if(!c)return NULL;
 c->frames=w->frames;c->stride=w->stride;c->count=n;
 /* Cue identity describes a short neighbourhood, not the phase of a single
  * 64-frame leaf. About32ms avoids unstable bass colours within one cycle.
  * Bounded build-time cache-only sums; lookup in render is still O(1). */
 size_t radius=(size_t)ceil(w->rate*.016/w->stride);
 for(size_t i=0;i<n;i++){
  const RcuWavePeak *centre=&w->nodes[w->leaves+i];RcuWavePeak p={0};
  size_t a=i>radius?i-radius:0,b=i+radius+1;if(b>n)b=n;
  if(centre->square>0)for(size_t j=a;j<b;j++)
   for(unsigned k=0;k<3;k++)p.energy[k]+=w->nodes[w->leaves+j].energy[k];
  c->classes[i]=(unsigned char)rcu_chroma090_class(&p);
 }
 return c;
}
void rcu_chroma090_destroy(RcuChroma090 *c){free(c);}
uint32_t rcu_chroma090_at(const RcuChroma090 *c,size_t frame)
{
 if(!c || frame>=c->frames)return 0;
 unsigned colour=c->classes[frame/c->stride];
 return colour?0x80000000u|palette090[colour]:0;
}
size_t rcu_chroma090_bytes(const RcuChroma090 *c){return c?sizeof(*c)+c->count:0;}
#ifdef RC_CONGA8
_Static_assert(sizeof(RcuWavePeak)==40 && offsetof(RcuWavePeak,energy)==8,"portable visual leaf");
size_t rcu_visual_parts8(const RcuWaveform *w,const RcuChroma090 *c,const RcuWavePeak **peaks,const unsigned char **classes){
 if(!w || !c || w->frames!=c->frames || w->stride!=c->stride)return 0;
 *peaks=w->nodes+w->leaves;*classes=c->classes;return c->count;
}
int rcu_visual_restore8(const float *pcm,size_t frames,unsigned rate,const void *bytes,size_t size,
                        RcuWaveform **out,RcuChroma090 **colors){
 if(!frames || frames>UINT32_MAX || !pcm || !bytes)return 0;
 size_t stride=frames/32768+(frames%32768!=0);if(stride<64)stride=64;
 size_t count=frames/stride+(frames%stride!=0),leaves=1;
 if(size!=count*(sizeof(RcuWavePeak)+1))return 0;
 while(leaves<count)leaves*=2;
 size_t total=sizeof(RcuWaveform)+2*leaves*sizeof(RcuWavePeak);
 RcuWaveform *w=malloc(total);RcuChroma090 *c=malloc(sizeof(*c)+count);
 if(!w || !c){free(w);free(c);return 0;}
 *w=(RcuWaveform){.pcm=pcm,.frames=frames,.stride=stride,.leaves=leaves,.bytes=total,.rate=rate};
 c->frames=frames;c->stride=stride;c->count=count;
 memcpy(w->nodes+leaves,bytes,count*sizeof(RcuWavePeak));
 memcpy(c->classes,(const char*)bytes+count*sizeof(RcuWavePeak),count);
 for(size_t i=0;i<count;i++){
  const RcuWavePeak *p=w->nodes+leaves+i;
  if(c->classes[i]>15 || !isfinite(p->minimum) || !isfinite(p->maximum) || p->minimum>p->maximum ||
     !isfinite(p->square) || p->square<0){free(w);free(c);return 0;}
  for(unsigned k=0;k<3;k++)if(!isfinite(p->energy[k]) || p->energy[k]<0){free(w);free(c);return 0;}
 }
 for(size_t i=count;i<leaves;i++)w->nodes[leaves+i]=empty_peak();
 for(size_t n=leaves-1;n;n--){w->nodes[n]=w->nodes[n*2];combine(&w->nodes[n],&w->nodes[n*2+1]);}
 *out=w;*colors=c;return 1;
}
#endif
