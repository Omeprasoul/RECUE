#include "tempo_pulse18.h"
#include "fft_radix2.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { HZ=200, BANDS=4, ROWS=32*HZ, LAGS=4802 };
typedef struct {
    float attack[BANDS][ROWS];
    float fft[32768];
    double correlations[LAGS];
    double weight[LAGS];
    unsigned intervals[304];
    unsigned interval_count;
} Scratch;

/* Keep left and right energy separate through filtering. A centred or
 * phase-inverted drum hit has the same energy as either channel alone. */
static int attacks(Scratch *s,const float *pcm,size_t origin,unsigned rows,unsigned rate,
                   RcuTempoStop18 stop,void *context)
{
    const unsigned cutoff[3]={160,650,2500};
    double a[3],memory[2][3]={{0}},previous[BANDS]={0};
    double block[BANDS]={0},sum[BANDS]={0},squares[BANDS]={0};
    unsigned blocks=0;
    for(unsigned b=0;b<3;b++)a[b]=1-exp(-6.283185307179586*cutoff[b]/rate);
    for(unsigned t=0;t<rows;t++){
        if(!(t%50) && stop && stop(context))return -1;
        size_t first=(size_t)t*rate/HZ, end=(size_t)(t+1)*rate/HZ;
        double energy[BANDS]={0};
        for(size_t i=first;i<end;i++)for(unsigned ch=0;ch<2;ch++){
            double sample=pcm[2*(origin+i)+ch],lower=0;
            for(unsigned b=0;b<3;b++){
                memory[ch][b]+=a[b]*(sample-memory[ch][b]);
                double band=memory[ch][b]-lower;
                lower=memory[ch][b];energy[b]+=band*band;
            }
            double band=sample-lower;energy[3]+=band*band;
        }
        for(unsigned b=0;b<BANDS;b++){
            block[b]+=energy[b];
            double level=log1p(10000.*energy[b]/(end-first));
            double change=t>3?level-previous[b]:0;
            s->attack[b][t]=(float)fmax(0.,change);
            previous[b]=level;
        }
        if((t+1)%20==0){
            for(unsigned b=0;b<BANDS;b++){
                if(t>=39){sum[b]+=block[b];squares[b]+=block[b]*block[b];}
                block[b]=0;
            }
            if(t>=39)blocks++;
        }
    }
    /* A stationary pitched note can beat against the 5 ms envelope clock.
     * Discard bands without macroscopic energy modulation before correlation. */
    for(unsigned b=0;b<BANDS;b++)
        if(!blocks || squares[b]*blocks<=sum[b]*sum[b]*(1.+.06*.06))
            memset(s->attack[b],0,rows*sizeof(float));
    return 0;
}

static void count_attacks(Scratch *s,unsigned rows)
{
    float *flux=s->fft;
    double sum=0;float high=0;
    for(unsigned t=0;t<rows;t++){
        float value=0;
        for(unsigned b=0;b<BANDS;b++)value+=s->attack[b][t];
        flux[t]=value;sum+=value;if(high<value)high=value;
    }
    double threshold=fmax(3.*sum/rows,.12*high);
    unsigned last=0;
    for(unsigned t=4;t+1<rows;t++){
        if(flux[t]<=threshold || flux[t]<flux[t-1] || flux[t]<=flux[t+1])continue;
        if(last && t-last<18)continue;
        if(last){
            unsigned delta=t-last;
            s->interval_count++;
            if(delta<304)s->intervals[delta]++;
        }
        last=t;
    }
}

static void correlate(Scratch *s,unsigned rows,unsigned band)
{
    unsigned n=2;while(n<2*rows)n*=2;
    memset(s->fft,0,2*n*sizeof(float));
    double mean=0;
    for(unsigned i=0;i<rows;i++)mean+=s->attack[band][i];
    mean/=rows;
    if(mean<.003)return;
    for(unsigned i=0;i<rows;i++)s->fft[2*i]=(float)(s->attack[band][i]-mean);
    rcu20_reference_fft(s->fft,n);
    for(unsigned i=0;i<n;i++){
        float re=s->fft[2*i],im=s->fft[2*i+1];
        s->fft[2*i]=re*re+im*im;s->fft[2*i+1]=0;
    }
    /* A real even power spectrum has the same forward and inverse real part
     * apart from scaling, cancelled by the zero-lag normalization. */
    rcu20_reference_fft(s->fft,n);
    double norm=s->fft[0];
    if(!(norm>0))return;
    unsigned last=rows/2;
    if(last>=LAGS)last=LAGS-1;
    for(unsigned lag=1;lag<=last;lag++){
        s->correlations[lag]+=s->fft[2*lag]/norm*rows/(rows-lag);
        s->weight[lag]++;
    }
}

static double score(const Scratch *s,double bpm)
{
    if(!(bpm>0))return 0;
    const unsigned beats[]={1,2,4,8,16};
    const double weights[]={1,1.15,1.1,.95,.8};
    double sum=0,total=0;
    for(unsigned i=0;i<5;i++){
        double position=(60.*HZ*beats[i])/bpm;
        if(position>=LAGS-1)break;
        unsigned lag=(unsigned)position;
        if(!s->weight[lag+1])break;
        double fraction=position-lag;
        sum+=weights[i]*(s->correlations[lag]+fraction*(s->correlations[lag+1]-s->correlations[lag]));
        total+=weights[i];
    }
    return total?sum/total:0;
}

int rcu_pulse18(const float *pcm,size_t frames,unsigned rate,double previous,RcuPulse18 *result,
                RcuTempoStop18 stop,void *context)
{
    *result=(RcuPulse18){0};
    if(!pcm || rate<8000 || rate>192000 || frames<rate)return 0;
    size_t maxspan=32*(size_t)rate, span=frames<maxspan?frames:maxspan;
    unsigned rows=(unsigned)(span*HZ/rate);
    unsigned sections=1+(unsigned)((frames-1)/maxspan);
    if(sections>4)sections=4;
    Scratch *s=calloc(1,sizeof(*s));if(!s)return -1;
    for(unsigned k=0;k<sections;k++){
        size_t origin=sections==1?0:(size_t)((unsigned long long)(frames-span)*k/(sections-1));
        if(attacks(s,pcm,origin,rows,rate,stop,context)){free(s);return -1;}
        count_attacks(s,rows);
        for(unsigned b=0;b<BANDS;b++){
            if(stop && stop(context)){free(s);return -1;}
            correlate(s,rows,b);
        }
    }
    for(unsigned lag=1;lag<LAGS;lag++)
        if(s->weight[lag])s->correlations[lag]/=s->weight[lag];
    /* A real beat falls between two envelope frames. Widen needle-like
     * correlations before interpolation so exact integer multiples cannot
     * win simply because they land on a frame boundary. */
    double left=s->correlations[0];
    for(unsigned lag=1;lag+1<LAGS;lag++){
        double center=s->correlations[lag],right=s->correlations[lag+1];
        s->correlations[lag]=.5*center+.25*(left+right);
        left=center;
    }
    double best=0;
    for(unsigned tick=40*20;tick<=240*20;tick++){
        double bpm=tick/20.,value=score(s,bpm);
        /* A slow multiple and its subdivisions can repeat equally well.
         * Use a broad tactus prior only for ranking comparable peaks. */
        double distance=log2(bpm/108.);
        double rank=value/(1+.18*distance*distance);
        if(rank>best){best=rank;result->bpm=bpm;result->score=value;}
    }
    if(result->bpm && s->interval_count>=5){
        /* An isolated train of attacks identifies its fundamental even when
         * a two- or three-beat repeat is just as periodic. */
        for(unsigned lag=50;lag<=300;lag++){
            unsigned count=s->intervals[lag-1]+s->intervals[lag]+s->intervals[lag+1];
            if((double)count < .9*s->interval_count)continue;
            double bpm=60.*HZ*count/((lag-1.)*s->intervals[lag-1]+lag*s->intervals[lag]+(lag+1.)*s->intervals[lag+1]);
            double value=score(s,bpm);
            if(value>.65*result->score){result->bpm=bpm;result->score=value;break;}
        }
    }
    result->windows=s->weight[HZ/2]?sections:0;
    result->previous_score=score(s,previous);
    if(result->score<.085 || !s->weight[HZ/2])result->bpm=0;
    free(s);return 0;
}

int rcu_review_tempo18(const float *pcm,size_t frames,unsigned rate,double *bpm,
                       int *approximate,RcuBpm017State *state,RcuTempoStop18 stop,void *context)
{
    RcuPulse18 pulse;
    if(rcu_pulse18(pcm,frames,rate,*bpm,&pulse,stop,context))return -1;
    if(pulse.bpm>0){
        int disagrees=!(*bpm>0) || fabs(*bpm-pulse.bpm)>.015*pulse.bpm;
        if(disagrees && (!(*bpm>0) || pulse.score>.05+1.5*pulse.previous_score)){
            *bpm=pulse.bpm;*approximate=1;*state=RCU_BPM017_REGIONAL;
        }
    }else if(!pulse.windows && *state==RCU_BPM017_REGIONAL){
        /* Periodic leakage from a stationary note can fool a short-lag
         * flux detector. It must not be persisted as musical tempo. */
        *bpm=0;*approximate=0;*state=RCU_BPM017_NO_PATH;
    }
    return 0;
}
