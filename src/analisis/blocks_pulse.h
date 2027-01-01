/* Offline source-pulse review. PCM is interleaved stereo. Zero means that the
 * bands or the sections did not support a pulse. No filename or initial BPM
 * is supplied. */
#ifndef BLOCKS_PULSE_H
#define BLOCKS_PULSE_H
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "blocks_tempo.h"

enum { PULSE_BANDS=4, PULSE_FEATURES=6, PULSE_GRID=BLOCKS_TEMPO_BINS };
typedef struct { float onset[PULSE_FEATURES]; } BlocksOnsets;

double blocks_pulse(const float *pcm, unsigned frames, unsigned rate,
                    int (*stop)(void *), void *context, BlocksTempoEvidence *result)
{
    memset(result,0,sizeof(*result));
    if(!pcm || rate<8000 || rate>192000 || frames/rate<8)return 0;
    unsigned hop=(rate+50)/100, count=frames/hop;
    BlocksOnsets *row=calloc(count,sizeof(*row));
    if(!row)return 0;
    const double edges[]={30,150,500,2000,6000};
    double coeff[5], filter[2][5]={{0}}, previous[PULSE_BANDS]={0};
    for(unsigned k=0;k<5;k++)coeff[k]=1-exp(-6.283185307179586*edges[k]/rate);
    for(unsigned t=0;t<count;t++){
        if(!(t%128) && stop && stop(context)){free(row);return 0;}
        double energy[PULSE_BANDS]={0};
        for(unsigned j=0;j<hop;j++)for(unsigned c=0;c<2;c++){
            float input=pcm[((size_t)t*hop+j)*2+c];
            for(unsigned k=0;k<5;k++)filter[c][k]+=coeff[k]*(input-filter[c][k]);
            for(unsigned k=0;k<PULSE_BANDS;k++){
                double v=filter[c][k+1]-filter[c][k];
                energy[k]+=v*v;
            }
        }
        for(unsigned k=0;k<PULSE_BANDS;k++){
            double level=log1p(1500*sqrt(energy[k]/(2*hop)));
            row[t].onset[k]=(float)fmax(0.,level-previous[k]);
            if(k<2)row[t].onset[k+4]=(float)level;
            previous[k]=level;
        }
    }
    /* The existing Blocks FFT measures modulation onsets and bass accents
     * on overlapping 20-second windows. The last window ends at EOF. */
    Plan19 *plan=calloc(1,sizeof(*plan));
    if(!plan){free(row);return 0;}
    init_plan(plan,rate);
    double scores[PULSE_GRID]={0};
    unsigned sections=0, width=count<2000?count:2000;
    for(unsigned start=0;;){
        if(stop && stop(context)){free(row);free(plan);return 0;}
        double evidence[4][PULSE_GRID]={{0}};
        for(unsigned k=0;k<PULSE_FEATURES;k++){
            double average=0;
            for(unsigned j=0;j<width;j++)average+=row[start+j].onset[k];
            average/=width;
            memset(plan->work,0,sizeof(plan->work));
            /* Average successive 10ms frames; the modulation FFT runs at 50Hz. */
            for(unsigned j=0;j+1<width;j+=2){
                double taper=.5-.5*cos(6.283185307179586*j/(width-1));
                plan->work[j/2].re=(float)(taper*(.5*(row[start+j].onset[k]+row[start+j+1].onset[k])-average));
            }
            transform(plan,PLAN);
            float spectrum[PLAN/2+1];
            double hzbin=60.*rate/(2.*hop*PLAN), peak=0;
            for(unsigned j=0;j<=PLAN/2;j++){
                spectrum[j]=hypotf(plan->work[j].re,plan->work[j].im);
                if(j*hzbin>=35 && j*hzbin<=550)peak=fmax(peak,spectrum[j]);
            }
            if(peak<.0001)continue;
            for(unsigned h=1;h<=4;h++)for(unsigned i=0;i<PULSE_GRID;i++){
                double bin=(35.+.25*i)*h/hzbin;
                const double scales[]={1,.90,1.10,.83,1.17};
                double prominence=0;
                for(unsigned n=0;n<5;n++){
                    double pos=bin*scales[n];
                    unsigned at=(unsigned)pos;
                    double val=spectrum[at]+(pos-at)*(spectrum[at+1]-spectrum[at]);
                    prominence+=(n?-.25:1.)*val;
                }
                evidence[h-1][i]+=fmax(0,fmin(1,prominence/peak))/PULSE_FEATURES;
            }
        }
        for(unsigned i=0;i<PULSE_GRID;i++){
            double accent=evidence[0][i],binary=evidence[1][i],ternary=evidence[2][i];
            scores[i]+=pow(accent,.4)*(.12+fmax(binary,ternary)+.35*fmin(binary,ternary)+.2*evidence[3][i]);
        }
        sections++;
        if(start+width==count)break;
        start=start+width/2+width<count?start+width/2:count-width;
    }
    free(plan);
    memcpy(result->score,scores,sizeof(scores));
    unsigned best=0;
    for(unsigned i=1;i<PULSE_GRID;i++)if(scores[i]>scores[best])best=i;
    if(scores[best]/sections<.085){free(row);return 0;}
    /* Require a separate, locally maximal pulse accent before interpreting a
     * faster peak as subdivision. Equal clicks alone supply no such peak. */
    unsigned pulse=best;
    double support=0,fast=35.+.25*best;
    for(unsigned i=1;i<best;i++){
        double ratio=fast/(35.+.25*i);
        if(fabs(ratio-2)>.045 && fabs(ratio-3)>.07)continue;
        if(scores[i]<.80*scores[best] || scores[i]<scores[i-1] || scores[i]<scores[i+1])continue;
        if(scores[i]>support){pulse=i;support=scores[i];}
    }
    double bpm=35.+.25*pulse;
    /* A click track can be perfectly periodic without learned downbeats.
     * Verify the selected lag over the full track in independent onset bands. */
    double lag=60.*rate/(hop*bpm);
    unsigned whole=(unsigned)lag, matches=0;
    for(unsigned k=0;k<PULSE_BANDS;k++){
        double aa=0,bb=0,ab=0;
        /* Remove frame-boundary jitter before comparing narrow transients. */
        for(unsigned j=whole+3;j+2<count;j++){
            double a=0,b=0;
            for(int d=-2;d<=2;d++){
                double weight=3-abs(d);
                a+=weight*row[j+d].onset[k];
                b+=weight*(row[j+d-whole].onset[k]*(1-(lag-whole))+
                           row[j+d-whole-1].onset[k]*(lag-whole));
            }
            aa+=a*a;bb+=b*b;ab+=a*b;
        }
        if(aa>1e-6 && bb>1e-6 && ab>.93*sqrt(aa*bb))matches++;
    }
    result->periodic=matches>=3;
    free(row);return bpm;
}
#endif
