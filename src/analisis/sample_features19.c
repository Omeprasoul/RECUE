#include "sample_features19.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { FFT=1024, PLAN=4096, FLUX=5, BANDS=8, NOTES=12, SHAPE=BANDS+NOTES };
typedef struct { float re,im; } Complex19;
typedef struct {
    Complex19 roots[PLAN/2],work[PLAN];
    float window[FFT],previous[FFT/2+1];
    int8_t band[FFT/2+1],flux[FFT/2+1],note[FFT/2+1];
    unsigned counts[FLUX];
} Plan19;
typedef struct { float flux[FLUX],shape[SHAPE],level,low,high,onset; } Row19;

static void init_plan(Plan19 *p,unsigned rate){
    const unsigned edges[BANDS+1]={30,100,200,450,1000,2200,4500,8500,16000};
    const unsigned flux_edges[FLUX+1]={35,160,450,1500,4500,14000};
    const double tau=6.283185307179586;
    for(unsigned i=0;i<PLAN/2;i++){
        p->roots[i].re=cos(tau*i/PLAN);p->roots[i].im=-sin(tau*i/PLAN);
    }
    for(unsigned i=0;i<FFT;i++)p->window[i]=.5-.5*cos(tau*i/(FFT-1));
    for(unsigned i=0;i<=FFT/2;i++){
        double hz=(double)i*rate/FFT;
        p->band[i]=p->flux[i]=p->note[i]=-1;
        for(unsigned j=0;j<BANDS;j++)if(hz>=edges[j] && hz<edges[j+1])p->band[i]=j;
        for(unsigned j=0;j<FLUX;j++)if(hz>=flux_edges[j] && hz<flux_edges[j+1]){
            p->flux[i]=j;p->counts[j]++;
        }
        if(hz>=75 && hz<3800)p->note[i]=(int)floor(69.5+12*log2(hz/440))%12;
    }
}

static void transform(Plan19 *p,unsigned n){
    Complex19 *a=p->work;
    for(unsigned i=1,j=0;i<n;i++){
        unsigned b=n>>1;while(j&b){j^=b;b>>=1;}j^=b;
        if(i<j){Complex19 swap=a[i];a[i]=a[j];a[j]=swap;}
    }
    for(unsigned width=2;width<=n;width*=2)
        for(unsigned base=0;base<n;base+=width)for(unsigned j=0;j<width/2;j++){
            Complex19 w=p->roots[j*(PLAN/width)],b=a[base+j+width/2],v=a[base+j];
            float re=w.re*b.re-w.im*b.im,im=w.re*b.im+w.im*b.re;
            a[base+j]=(Complex19){v.re+re,v.im+im};
            a[base+j+width/2]=(Complex19){v.re-re,v.im-im};
        }
}

static void describe(Plan19 *p,const float *pcm,size_t frames,size_t center,Row19 *row){
    double energy=0;
    for(unsigned i=0;i<FFT;i++){
        size_t at=center+i-FFT/2;
        float l=0,r=0;
        if(at<frames){l=pcm[2*at];r=pcm[2*at+1];}
        energy+=(double)l*l+(double)r*r;
        p->work[i]=(Complex19){l*p->window[i],r*p->window[i]};
    }
    row->level=sqrt(energy/(2*FFT));
    transform(p,FFT);
    float magnitude[FFT/2+1];
    for(unsigned i=0;i<=FFT/2;i++){
        /* Two real channels packed in one complex FFT. Mirror-bin powers
         * give their mean power even for opposite stereo polarity. */
        Complex19 a=p->work[i],b=p->work[(FFT-i)%FFT];
        double power=.25*((double)a.re*a.re+(double)a.im*a.im+(double)b.re*b.re+(double)b.im*b.im);
        float mag=sqrt(power);
        magnitude[i]=mag;
        int f=p->flux[i],k=p->band[i];
        if(f>=0){
            float v=log1p(5.*mag);
            if(v>p->previous[i])row->flux[f]+=v-p->previous[i];
            p->previous[i]=v;
        }
        if(k>=0)row->shape[k]+=(float)(power/(FFT*FFT*.25));
    }
    for(unsigned i=1;i<FFT/2;i++)if(p->note[i]>=0){
        float peak=magnitude[i]-.5f*(magnitude[i-1]+magnitude[i+1]);
        if(peak>0)row->shape[BANDS+p->note[i]]+=peak/(FFT*.5f);
    }
    for(unsigned j=0;j<FLUX;j++){
        if(p->counts[j])row->flux[j]/=p->counts[j];
        row->onset+=row->flux[j];
    }
    row->low=sqrt(row->shape[0]+row->shape[1]);
    row->high=sqrt(row->shape[5]+row->shape[6]+row->shape[7]);
}

static int float_order(const void *a,const void *b){
    float x=*(const float*)a,y=*(const float*)b;
    return (x>y)-(x<y);
}
static float median(float *work,unsigned count){
    qsort(work,count,sizeof(*work),float_order);
    return .5f*(work[count/2]+work[(count-1)/2]);
}
static int stopping(RcuTempoStop18 stop,void *ctx){return stop && stop(ctx);}

#include "tempo_regions19.inc"
#include "cue_candidates19.inc"

int rc19_analyze(const float *pcm,size_t frames,unsigned rate,Rf19Choices *bank,
                 double *tempo,int *approx,RcuBpm017State *state,RcuTempoStop18 stop,void *ctx){
    if(!pcm || !bank || !frames || frames>UINT32_MAX || frames>SIZE_MAX/(2*sizeof(float)) ||
       rate<8000 || rate>192000 || (tempo && (!approx || !state)))return -1;
    unsigned hop=(rate+50)/100;
    unsigned n=(unsigned)((frames-1)/hop+1);
    Row19 *rows=calloc(n,sizeof(*rows));Plan19 *p=calloc(1,sizeof(*p));
    int ok=0;
    if(rows && p){
        init_plan(p,rate);
        for(unsigned i=0;i<n;i++){
            if(!(i%32) && stopping(stop,ctx))goto done;
            describe(p,pcm,frames,(size_t)i*hop,rows+i);
        }
        Rf19Choices choices={0};
        if(!collect_cues19(rows,n,hop,rate,&choices,stop,ctx))goto done;
        if(tempo && !review_regions19(p,rows,n,(double)rate/hop,tempo,approx,state,stop,ctx))goto done;
        choices.ready=1;*bank=choices;ok=1;
    }
done:
    free(p);free(rows);return ok?0:-1;
}

#include "blocks_pulse.h"
