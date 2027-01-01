#include "waveform.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct RcuWaveform {
    const float *pcm;
#ifdef RC_CONGA8
    RcuReadFrames8 read;
    void *owner;
#endif
    size_t frames,stride,leaves,bytes;
    unsigned rate;
    RcuWavePeak nodes[];
};
static RcuWavePeak empty_peak(void)
{
    RcuWavePeak result={INFINITY,-INFINITY,{0,0,0},0};return result;
}
static void combine(RcuWavePeak *out,const RcuWavePeak *value)
{
    if(value->minimum<out->minimum)out->minimum=value->minimum;
    if(value->maximum>out->maximum)out->maximum=value->maximum;
    for(unsigned k=0;k<3;k++)out->energy[k]+=value->energy[k];
    out->square+=value->square;
}
#ifdef RC_CONGA8
static RcuWaveform *build_wave(const float *pcm,size_t frames,unsigned rate,RcuReadFrames8 read,void *owner)
#else
RcuWaveform *rcu_wave_create(const float *pcm,size_t frames,unsigned rate)
#endif
{
#ifdef RC_CONGA8
    if(!pcm && !read)return NULL;
#else
    if(!pcm)return NULL;
#endif
    if(!frames || frames>UINT32_MAX || frames>SIZE_MAX/(2*sizeof(float)) || rate<8000 || rate>192000)return NULL;
    size_t stride=frames/32768+(frames%32768!=0);if(stride<64)stride=64;
    size_t count=frames/stride+(frames%stride!=0),leaves=1;
    while(leaves<count)leaves*=2;
    size_t bytes=sizeof(RcuWaveform)+2*leaves*sizeof(RcuWavePeak);
    RcuWaveform *wave=malloc(bytes);if(!wave)return NULL;
    wave->pcm=pcm;wave->frames=frames;wave->stride=stride;wave->leaves=leaves;wave->bytes=bytes;wave->rate=rate;
#ifdef RC_CONGA8
    wave->read=read;wave->owner=owner;
    float buffer[4096*2];
#endif
    for(size_t n=0;n<2*leaves;n++)wave->nodes[n]=empty_peak();
    /* Own complementary one-pole crossover representation, 200/2500Hz.
     * Separate channels preserve anti-phase stereo energy. No FFT at repaint. */
    double coefficient[2]={1-exp(-6.2831853071795864769*200/rate),1-exp(-6.2831853071795864769*2500/rate)};
    double low[2]={0},upper[2]={0};
    for(size_t frame=0;frame<frames;frame++){
        size_t local=frame;
#ifdef RC_CONGA8
        if(read){
            local=frame%4096;
            size_t n=frames-frame;
            if(!local && !read(owner,frame,n<4096?n:4096,buffer)){free(wave);return NULL;}
            pcm=buffer;
        }
#endif
        RcuWavePeak *node=&wave->nodes[leaves+frame/stride];
        for(unsigned ch=0;ch<2;ch++){
            float sample=pcm[2*local+ch];if(!isfinite(sample)){free(wave);return NULL;}
            if(sample<node->minimum)node->minimum=sample;
            if(sample>node->maximum)node->maximum=sample;
            node->square+=(double)sample*sample*.5;
            low[ch]+=coefficient[0]*(sample-low[ch]);upper[ch]+=coefficient[1]*(sample-upper[ch]);
            double bands[3]={low[ch],upper[ch]-low[ch],sample-upper[ch]};
            for(unsigned k=0;k<3;k++)node->energy[k]+=bands[k]*bands[k]*.5;
        }
    }
    for(size_t n=leaves-1;n;n--){wave->nodes[n]=wave->nodes[2*n];combine(&wave->nodes[n],&wave->nodes[2*n+1]);}
    return wave;
}
void rcu_wave_destroy(RcuWaveform *wave){free(wave);}
#ifdef RC_CONGA8
RcuWaveform *rcu_wave_create(const float *pcm,size_t frames,unsigned rate){return build_wave(pcm,frames,rate,NULL,NULL);}
RcuWaveform *rcu_wave_create_regions(RcuReadFrames8 read,void *owner,size_t frames,unsigned rate){return build_wave(NULL,frames,rate,read,owner);}
#endif
size_t rcu_wave_bytes(const RcuWaveform *wave){return wave?wave->bytes:0;}
size_t rcu_wave_stride(const RcuWaveform *wave){return wave?wave->stride:0;}
static int partial(const RcuWaveform *wave,size_t a,size_t b,RcuWavePeak *out
#ifdef RC_CONGA13
                   ,RcuWaveWindow13 *window
#endif
#ifdef RC_ALPHA17
                   ,int display_only
#endif
                   )
{
    if(a==b)return 0;
    size_t leaf=a/wave->stride,start=leaf*wave->stride;
    size_t count=wave->frames-start;if(count>wave->stride)count=wave->stride;
    const RcuWavePeak *node=&wave->nodes[wave->leaves+leaf];
#ifdef RC_ALPHA17
    /* With no prior square sum this is also bit-exact for RMS readers. */
    if(b-a==count && (display_only || out->square==0)){
        combine(out,node);
        return 0;
    }
#endif
    for(unsigned k=0;k<3;k++)out->energy[k]+=node->energy[k]*((double)(b-a)/count);
    const float *pcm=wave->pcm;
#ifdef RC_ALPHA17
    if(display_only && pcm){
        float low=out->minimum,high=out->maximum;
        for(size_t i=2*a;i<2*b;++i){
            float value=pcm[i];
            if(value<low)low=value;
            if(value>high)high=value;
        }
        out->minimum=low;out->maximum=high;
        return 0;
    }
#endif
#ifdef RC_CONGA8
    float buffer[512*2];
#endif
    for(size_t frame=a;frame<b;frame++){
        size_t local=frame;
#ifdef RC_CONGA8
#ifdef RC_CONGA13
        if(window && wave->read){
            if(frame<window->first || frame-window->first>=window->count){
                size_t count=wave->frames-frame;
                if(count>512)count=512;
                if(!wave->read(wave->owner,frame,count,window->pcm))return -1;
                window->first=frame;window->count=count;
            }
            local=frame-window->first;pcm=window->pcm;
        }else
#endif
        if(wave->read){
            local=(frame-a)%512;
            if(!local && !wave->read(wave->owner,frame,b-frame<512?b-frame:512,buffer))return -1;
            pcm=buffer;
        }
#endif
        for(unsigned ch=0;ch<2;ch++){
        float sample=pcm[2*local+ch];
        if(sample<out->minimum)out->minimum=sample;
        if(sample>out->maximum)out->maximum=sample;
        out->square+=(double)sample*sample*.5;
        }
    }
    return 0;
}
#ifdef RC_ALPHA17
static inline int query17(const RcuWaveform *wave,size_t begin,size_t end,RcuWavePeak *out,
                          RcuWaveWindow13 *window,int display_only)
#define WAVE_PARTIAL(a,b) partial(wave,a,b,out,window,display_only)
#elif defined(RC_CONGA13)
int rcu_wave_query(const RcuWaveform *wave,size_t begin,size_t end,RcuWavePeak *out)
{
    return rcu_wave_query_window13(wave,begin,end,out,NULL);
}
int rcu_wave_query_window13(const RcuWaveform *wave,size_t begin,size_t end,RcuWavePeak *out,RcuWaveWindow13 *window)
#define WAVE_PARTIAL(a,b) partial(wave,a,b,out,window)
#else
int rcu_wave_query(const RcuWaveform *wave,size_t begin,size_t end,RcuWavePeak *out)
#define WAVE_PARTIAL(a,b) partial(wave,a,b,out)
#endif
{
    if(!wave || !out || begin>=end || end>wave->frames)return -1;
    *out=empty_peak();
    size_t first=begin/wave->stride,last=(end-1)/wave->stride;
    if(first==last)return WAVE_PARTIAL(begin,end);
    if(WAVE_PARTIAL(begin,(first+1)*wave->stride) || WAVE_PARTIAL(last*wave->stride,end))return -1;
    size_t a=wave->leaves+first+1,b=wave->leaves+last;
    while(a<b){
        if(a&1)combine(out,&wave->nodes[a++]);
        if(b&1)combine(out,&wave->nodes[--b]);
        a/=2;b/=2;
    }
    return 0;
}
#undef WAVE_PARTIAL
#ifdef RC_ALPHA17
int rcu_wave_query_window13(const RcuWaveform *w,size_t a,size_t b,RcuWavePeak *out,RcuWaveWindow13 *window){
    return query17(w,a,b,out,window,0);
}
int rcu_wave_query(const RcuWaveform *w,size_t a,size_t b,RcuWavePeak *out){
    return query17(w,a,b,out,NULL,0);
}
int rcu_wave_display17(const RcuWaveform *w,size_t a,size_t b,RcuWavePeak *out){
    return query17(w,a,b,out,NULL,1);
}
#endif
unsigned rcu_wave_color(const RcuWavePeak *peak)
{
    if(!peak)return 0;
    double largest=fmax(peak->energy[0],fmax(peak->energy[1],peak->energy[2]));
    if(!(largest>1e-20))return 0;
    unsigned color=0;
    for(unsigned k=0;k<3;k++)if(peak->energy[k]>=largest*.35)color|=1u<<k;
    return color;
}
unsigned rcu_wave_glyph(float amplitude,unsigned color)
{
    if(!(amplitude>0) || !isfinite(amplitude))return 0;
    if(amplitude>1)amplitude=1;
    unsigned height=(unsigned)ceilf(amplitude*31);if(height>31)height=31;
    return (color&7)*32+height;
}
float rcu_wave_atlas_value(unsigned code,unsigned frames)
{
    if(frames<2)return 0;
    if(code>=frames-1)return 1;
    /* Both floor and nearest frame selection resolve to this code. */
    return (float)(((double)code+.25)/(frames-1));
}
int rcu_wave_column(double frame,double begin,double span,unsigned columns,unsigned *column)
{
    if(!column || !columns || !isfinite(frame) || !isfinite(begin) || !isfinite(span) || span<=0 || frame<begin || frame>=begin+span)return 0;
    double x=floor((frame-begin)*columns/span);
    if(x<0 || x>=columns)return 0;
    *column=(unsigned)x;return 1;
}
void rcu_wave_window(size_t frames,unsigned zoom,double pan,double *begin,double *span)
{
    if(!begin || !span)return;
    if(!frames){*begin=*span=0;return;}
    if(zoom>16)zoom=16;
    double width=(double)frames/(1u<<zoom);
    double minimum=frames<208?frames:208;if(width<minimum)width=minimum;
    if(!isfinite(pan) || pan<0)pan=0;
    if(pan>1)pan=1;
    *span=width;*begin=pan*(frames-width);
}
RcuCueColor rcu_wave_cue_color(unsigned pad)
{
    RcuCueColor color={0x777b84u,0};(void)pad;return color;
}
