#include "musical_key.h"
#include "fft_radix2.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Krumhansl-Kessler pitch-class profiles, independent musical model.
 * Peak extraction and acceptance gates are product heuristics. */
static const float profiles[2][12]={
    {6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f},
    {6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f}
};

const char *rcu_musical_key_name(int root,int minor)
{
    static const char *names[2][12]={
        {"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"},
        {"Cm","C#m","Dm","Ebm","Em","Fm","F#m","Gm","Abm","Am","Bbm","Bm"}
    };
    return root>=0 && root<12 && (minor==0 || minor==1)?names[minor][root]:"Pending";
}

int rcu_musical_key(const float *pcm,size_t frames,unsigned rate,RcuMusicalKey *out)
{
    enum {N=8192,MAX_FRAMES=96};
    if(!out)return -1;
    memset(out,0,sizeof(*out));out->root=-1;
    if(!pcm || frames>SIZE_MAX/(2*sizeof(float)) || rate<8000 || rate>192000)return -1;
    if(frames<N || frames<(size_t)rate/2)return 0;
    float *z=malloc(2*N*sizeof(float));
    float *power=malloc((N/2+1)*sizeof(float));
    float *window=malloc(N*sizeof(float));
    if(!z || !power || !window){free(z);free(power);free(window);return -2;}
    rcu20_hann(N,window);
    size_t windows=1+(frames-N)/(N/2);
    if(windows>MAX_FRAMES)windows=MAX_FRAMES;
    double accepted=0,total=0;
    for(size_t frame=0;frame<windows;frame++){
        size_t start=windows>1?(size_t)((long double)(frames-N)*frame/(windows-1)):0;
        double energy=0;
        for(size_t i=0;i<N;i++){
            float a=pcm[2*(start+i)],b=pcm[2*(start+i)+1];
            if(!isfinite(a) || !isfinite(b)){free(z);free(power);free(window);return -1;}
            float mono=.5f*a+.5f*b;
            energy+=(double)mono*mono;
            z[2*i]=mono*window[i];z[2*i+1]=0;
        }
        if(energy/N<1e-9)continue;
        if(!rcu20_reference_fft(z,N)){free(z);free(power);free(window);return -1;}
        float maximum=0;
        for(size_t i=0;i<=N/2;i++){
            power[i]=z[2*i]*z[2*i]+z[2*i+1]*z[2*i+1];
            if(!isfinite(power[i])){free(z);free(power);free(window);return -1;}
            if(power[i]>maximum)maximum=power[i];
        }
        double local[12]={0},frame_total=0,frame_accepted=0;
        for(size_t k=2;k<N/2;k++){
            double frequency=(double)k*rate/N;
            if(frequency<55 || frequency>4000 || power[k]<maximum*.001f ||
               power[k]<=power[k-1] || power[k]<power[k+1])continue;
            double left=log(fmax(power[k-1],1e-30)),center=log(fmax(power[k],1e-30));
            double right=log(fmax(power[k+1],1e-30));
            double denominator=left-2*center+right;
            double offset=denominator!=0?.5*(left-right)/denominator:0;
            if(fabs(offset)>.5)offset=0;
            frequency=(k+offset)*rate/N;
            double note=69+12*log2(frequency/440.);
            long nearest=lround(note);
            double weight=sqrt(power[k]);
            frame_total+=weight;
            if(fabs(note-nearest)>.35)continue;
            int pc=(int)((nearest%12+12)%12);
            local[pc]+=weight;
            frame_accepted+=weight;
        }
        if(frame_total>0){
            /* Normalize per frame so loud sections cannot dominate solely by gain. */
            for(int pc=0;pc<12;pc++)out->chroma[pc]+=(float)(local[pc]/frame_total);
            accepted+=frame_accepted/frame_total;total+=1;
            out->frames++;
        }
    }
    free(z);free(power);free(window);
    if(!out->frames)return 0;
    out->tonal_fraction=(float)(accepted/total);
    float maximum=0;
    double mean=0;
    for(int pc=0;pc<12;pc++){
        out->chroma[pc]/=out->frames;
        mean+=out->chroma[pc]/12.;
        if(out->chroma[pc]>maximum)maximum=out->chroma[pc];
    }
    int distinct=0;
    for(int pc=0;pc<12;pc++)distinct+=out->chroma[pc]>maximum*.12f;
    float best=-2,second=-2;int best_root=-1,best_mode=0;
    for(int mode=0;mode<2;mode++)for(int root=0;root<12;root++){
        double profile_mean=0,xy=0,xx=0,yy=0;
        for(int pc=0;pc<12;pc++)profile_mean+=profiles[mode][pc]/12.;
        for(int pc=0;pc<12;pc++){
            double x=out->chroma[pc]-mean;
            double y=profiles[mode][(pc-root+12)%12]-profile_mean;
            xy+=x*y;xx+=x*x;yy+=y*y;
        }
        float score=xx>0?(float)(xy/sqrt(xx*yy)):0;
        if(score>best){second=best;best=score;best_root=root;best_mode=mode;}
        else if(score>second)second=score;
    }
    out->correlation=best;out->margin=best-second;
    if(distinct>=4 && out->frames>=2 && out->tonal_fraction>=.65f && best>=.65f && best-second>=.06f){
        out->root=best_root;out->minor=best_mode;
    }
    return 0;
}
