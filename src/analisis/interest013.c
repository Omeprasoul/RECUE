#include "interest013.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
typedef struct Feature013 {double rms,score;} Feature013;
int rcu_interest013(const RcuWaveform*w,size_t frames,unsigned rate,RcuInterest013*out)
{
 if(!out)return -1;memset(out,0,sizeof(*out));
 if(!w || frames<2 || frames>UINT32_MAX || rate<8000 || rate>192000)return -1;
 size_t hop=rate/200;if(!hop)hop=1;
 if(frames/hop>65535)hop=frames/65535+(frames%65535!=0);
 size_t n=frames/hop+(frames%hop!=0);
 Feature013*f=calloc(n,sizeof(*f));if(!f)return -1;
 double peak=0,previous[3]={0},previousLoudness=0;
 for(size_t i=0;i<n;i++){
  size_t a=i*hop,b=a+hop;if(b>frames)b=frames;RcuWavePeak p;
  if(rcu_wave_query(w,a,b,&p)){free(f);return -1;}
  double energy=p.square/(b-a);f[i].rms=sqrt(energy);
  if(f[i].rms>peak)peak=f[i].rms;
  /* Positive log-band growth: stereo energies preserve anti-phase attacks.
   * Reuse the immutable waveform cache, never a repaint/audio-thread FFT. */
  for(unsigned k=0;k<3;k++){
   double v=log1p(10000*p.energy[k]/(b-a));
   if(v>previous[k])f[i].score+=(v-previous[k])/3;
   previous[k]=v;
  }
  /* Partial cached spectral leaves can anticipate a boundary. True PCM RMS
   * growth keeps an attack audible even when its band rise leaked backward. */
  double loudness=log1p(10000*energy);
  f[i].score=.5*(f[i].score+fmax(0,loudness-previousLoudness));previousLoudness=loudness;
 }
 if(peak<.001){free(f);return 0;}
 size_t radius=(size_t)(rate*.1/hop);if(radius<2)radius=2;
 size_t separation=(size_t)(rate*.07);if(separation<1)separation=1;
 /* Repeated strongest-first selection, bounded 16*n work, no candidate array.
  * Adaptive mean and local maxima reject steady backgrounds; NMS avoids doubles. */
 for(unsigned slot=0;slot<16;slot++){
  size_t best=n,bestFrame=0;double strength=0;
  for(size_t i=0;i<n;i++){
   double score=f[i].score;if(score<=strength || score<.08 || f[i].rms<fmax(.001,peak*.01))continue;
   double floor=fmax(.001,peak*.01);
   if((i && f[i-1].rms>=floor && score<f[i-1].score) || (i+1<n && f[i+1].rms>=floor && score<=f[i+1].score))continue;
   size_t a=i>radius?i-radius:0,b=i+radius+1;if(b>n)b=n;
   double average=0;for(size_t j=a;j<b;j++)average+=f[j].score;
   if(score<average/(b-a)*1.6+.04)continue;
   size_t back=(size_t)(rate*.03/hop),j=i;
   while(j && i-j<back && f[j-1].rms<f[j].rms)--j;
   size_t at=j*hop;
   int close=0;for(unsigned j=0;j<out->count;j++){
    size_t other=out->frame[j];if((at>other?at-other:other-at)<separation){close=1;break;}
   }
   if(!close){best=i;bestFrame=at;strength=score;}
  }
  if(best==n)break;
  size_t at=bestFrame;
  if(at>=frames-1)continue;
  unsigned pos=out->count++;
  out->frame[pos]=at;out->strength[pos]=(float)strength;
  f[best].score=0; /* avoid a repeated winner after backtracking */
 }
 for(unsigned i=1;i<out->count;i++){
  size_t at=out->frame[i];float score=out->strength[i];unsigned j=i;
  while(j && out->frame[j-1]>at){out->frame[j]=out->frame[j-1];out->strength[j]=out->strength[j-1];--j;}
  out->frame[j]=at;out->strength[j]=score;
 }
 free(f);return 0;
}
