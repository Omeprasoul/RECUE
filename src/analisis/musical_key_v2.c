#include "musical_key_v2.h"
#include "fft_radix2.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

 


enum { KEY_N=16384,KEY_WINDOWS=96,KEY_PEAKS=80 };
typedef struct {double hz,note,weight;} KeyPeak;
typedef struct {unsigned count;KeyPeak peaks[KEY_PEAKS];} KeyFrame;
static const float profiles[2][12]={
 {6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f},
 {6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f}
};
static int peak_order(const void *a,const void *b)
{
 const KeyPeak *x=a,*y=b;
 if(x->weight!=y->weight)return x->weight<y->weight?-1:1;
 return x->hz<y->hz?-1:x->hz>y->hz;
}
int rcu_musical_key_v2(const float *pcm,size_t frames,unsigned rate,RcuMusicalKey *out)
{
 if(!out)return -1;
 if(frames>SIZE_MAX/(2*sizeof(float)))return -1;
 if(pcm){
  uintptr_t a=(uintptr_t)pcm,b=(uintptr_t)out;size_t bytes=frames*2*sizeof(float);
  if(a>UINTPTR_MAX-bytes || b>UINTPTR_MAX-sizeof(*out) ||
     (bytes && a<b+sizeof(*out) && b<a+bytes))return -1;
 }
 memset(out,0,sizeof(*out));out->root=-1;
 if(!pcm || rate<8000 || rate>192000)return -1;
 if(frames<KEY_N || frames<(size_t)rate/2)return 0;
 float *z=malloc(2*KEY_N*sizeof(float)),*power=malloc((KEY_N/2+1)*sizeof(float));
 float *window=malloc(KEY_N*sizeof(float));KeyFrame *observations=calloc(KEY_WINDOWS,sizeof(KeyFrame));
 if(!z || !power || !window || !observations){free(z);free(power);free(window);free(observations);return -2;}
 rcu20_hann(KEY_N,window);
 size_t windows=1+(frames-KEY_N)/(KEY_N/2);if(windows>KEY_WINDOWS)windows=KEY_WINDOWS;
 double tuning_real=0,tuning_imag=0,tuning_total=0;
 int status=0;
 for(size_t frame=0;frame<windows;frame++){
  size_t start=windows>1?(size_t)((long double)(frames-KEY_N)*frame/(windows-1)):0;
  double energy=0;memset(power,0,(KEY_N/2+1)*sizeof(float));
  for(unsigned channel=0;channel<2;channel++){
   for(size_t i=0;i<KEY_N;i++){
    float value=pcm[2*(start+i)+channel];if(!isfinite(value)){status=-1;goto finish;}
    energy+=(double)value*value*.5;z[2*i]=value*window[i];z[2*i+1]=0;
   }
   if(!rcu20_reference_fft(z,KEY_N)){status=-1;goto finish;}
   for(size_t i=0;i<=KEY_N/2;i++){
    float value=z[2*i]*z[2*i]+z[2*i+1]*z[2*i+1];
    if(!isfinite(value)){status=-1;goto finish;}power[i]+=.5f*value;
   }
  }
  if(energy/KEY_N<1e-9)continue;
  float maximum=0;for(size_t k=0;k<=KEY_N/2;k++)if(power[k]>maximum)maximum=power[k];
  KeyFrame *observation=&observations[frame];
  for(size_t k=2;k<KEY_N/2;k++){
   double hz=(double)k*rate/KEY_N;
   if(hz<27.5 || hz>5000 || power[k]<=power[k-1] || power[k]<power[k+1] || power[k]<=maximum*.0001f)continue;
   double a=log(fmax(power[k-1],1e-30)),b=log(fmax(power[k],1e-30)),c=log(fmax(power[k+1],1e-30));
   double denominator=a-2*b+c,offset=denominator!=0?.5*(a-c)/denominator:0;
   if(offset<-.5)offset=-.5;
   if(offset>.5)offset=.5;
   hz=(k+offset)*rate/KEY_N;KeyPeak peak={hz,69+12*log2(hz/440.),sqrt(power[k])};
   if(observation->count<KEY_PEAKS)observation->peaks[observation->count++]=peak;
   else {
    unsigned smallest=0;for(unsigned p=1;p<KEY_PEAKS;p++)if(observation->peaks[p].weight<observation->peaks[smallest].weight)smallest=p;
    if(peak.weight>observation->peaks[smallest].weight)observation->peaks[smallest]=peak;
   }
  }
  qsort(observation->peaks,observation->count,sizeof(KeyPeak),peak_order);
  for(unsigned p=0;p<observation->count;p++){
   KeyPeak peak=observation->peaks[p];
   if(peak.hz>=80 && peak.hz<2000){
    double phase=6.2831853071795864769*peak.note;
    tuning_real+=peak.weight*cos(phase);tuning_imag+=peak.weight*sin(phase);tuning_total+=peak.weight;
   }
  }
 }
 {
 double tuning=0;
 if(tuning_total>0 && hypot(tuning_real,tuning_imag)/tuning_total>.3)tuning=atan2(tuning_imag,tuning_real)/6.2831853071795864769;
 double chroma[12]={0},tonal_sum=0;
 for(size_t frame=0;frame<windows;frame++){
  const KeyFrame *observation=&observations[frame];double weight_sum=0,tonal_weight=0;
  for(unsigned p=0;p<observation->count;p++){
   KeyPeak peak=observation->peaks[p];double weight=peak.weight;
   for(unsigned harmonic=2;harmonic<=6;harmonic++){
    int related=0;
    for(unsigned q=0;q<observation->count;q++){
     KeyPeak lower=observation->peaks[q];
     if(lower.weight>peak.weight*.25 && fabs(12*log2(lower.hz*harmonic/peak.hz))<.15){related=1;break;}
    }
    if(related){weight/=harmonic;break;}
   }
   double note=peak.note-tuning;long nearest=lround(note);
   double distance=fabs(note-nearest);if(distance>.5)distance=.5;
   double cosine=cos(3.14159265358979323846*distance),accepted=weight*cosine*cosine;
   chroma[(nearest%12+12)%12]+=accepted;weight_sum+=weight;tonal_weight+=accepted;
  }
  if(weight_sum>0){out->frames++;tonal_sum+=tonal_weight/weight_sum;}
 }
 if(!out->frames)goto finish;
 out->tonal_fraction=(float)(tonal_sum/out->frames);
 float maximum=0;double mean=0;
 for(unsigned pc=0;pc<12;pc++){
  out->chroma[pc]=(float)(chroma[pc]/out->frames);mean+=out->chroma[pc]/12.;
  if(out->chroma[pc]>maximum)maximum=out->chroma[pc];
 }
 int distinct=0;for(unsigned pc=0;pc<12;pc++)distinct+=out->chroma[pc]>maximum*.12f;
 float best=-2,second=-2;int root=-1,minor=0;
 for(int mode=0;mode<2;mode++)for(int tonic=0;tonic<12;tonic++){
  double profile_mean=0,xy=0,xx=0,yy=0;
  for(int pc=0;pc<12;pc++)profile_mean+=profiles[mode][pc]/12.;
  for(int pc=0;pc<12;pc++){
   double x=out->chroma[pc]-mean,y=profiles[mode][(pc-tonic+12)%12]-profile_mean;
   xy+=x*y;xx+=x*x;yy+=y*y;
  }
  float score=xx>0?(float)(xy/sqrt(xx*yy)):0;
  if(score>best){second=best;best=score;root=tonic;minor=mode;}else if(score>second)second=score;
 }
 out->correlation=best;out->margin=best-second;
 if(distinct>=4 && out->frames>=2 && out->tonal_fraction>=.65f && best>=.65f && best-second>=.06f){out->root=root;out->minor=minor;}
 }
finish:
 free(z);free(power);free(window);free(observations);return status;
}
