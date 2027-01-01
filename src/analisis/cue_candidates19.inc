typedef struct {
    float low,high,change,active;
    double sum_low,sum_high;
#ifdef RC_ALPHA20
    double sum_onset;
#endif
} CueRow19;

/* Bound the retained data per sample. Closely spaced maxima of the same
 * detector compete on acoustic strength before any random selection. */
static void offer19(Rf19Family *f,uint32_t frame,float strength,unsigned gap){
    if(!(strength>0))return;
    for(unsigned j=0;j<f->count;j++){
        uint32_t other=f->hits[j].frame;
        if((frame>=other?frame-other:other-frame)<gap && f->hits[j].strength>=strength)return;
    }
    for(unsigned j=0;j<f->count;){
        uint32_t other=f->hits[j].frame;
        if((frame>=other?frame-other:other-frame)<gap)f->hits[j]=f->hits[--f->count];
        else j++;
    }
    unsigned slot=f->count;
    if(slot==RC19_POOL){
        slot=0;
        for(unsigned j=1;j<f->count;j++)if(f->hits[j].strength<f->hits[slot].strength)slot=j;
        if(f->hits[slot].strength>=strength)return;
    }else f->count++;
    f->hits[slot]=(Rf19Hit){frame,strength};
}

static void add_shape(double *sum,const Row19 *r,double weight){
    for(unsigned j=0;j<SHAPE;j++)sum[j]+=weight*r->shape[j];
    sum[SHAPE]+=weight;
}
static void structural_curve(Row19 *r,CueRow19 *c,unsigned n,unsigned span){
    if(n<=2*span)return;
    double left[SHAPE+1]={0},right[SHAPE+1]={0};
    for(unsigned i=0;i<span;i++){
        add_shape(left,r+i,c[i].active);
        add_shape(right,r+i+span,c[i+span].active);
    }
    for(unsigned i=span;i<n-span;i++){
        double d=0;
        if(left[SHAPE]>.26*span && right[SHAPE]>.26*span)
            for(unsigned k=0;k<SHAPE;k++){
                double diff=left[k]/left[SHAPE]-right[k]/right[SHAPE];d+=diff*diff;
            }
        c[i].change*=sqrt(d);
        add_shape(left,r+i-span,-c[i-span].active);add_shape(left,r+i,c[i].active);
        add_shape(right,r+i,-c[i].active);add_shape(right,r+i+span,c[i+span].active);
    }
}
static int collect_cues19(Row19 *r,unsigned n,unsigned hop,unsigned rate,Rf19Choices *bank,
                          RcuTempoStop18 stop,void *ctx){
#ifdef RC_ALPHA20
    bank->last=(n-1)*hop;
    bank->passages=1+(unsigned)fmin(RC20_PASSAGES-1,bank->last/(8.*rate));
#endif
    if(n<3)return 1;
    CueRow19 *c=calloc((size_t)n+1,sizeof(*c));float *values=calloc(n,sizeof(float));
    if(!c || !values){free(c);free(values);return 0;}
    for(unsigned i=0;i<n;i++)values[i]=r[i].level;
    qsort(values,n,sizeof(*values),float_order);
    double scale=fmax(.001,fmax(values[(size_t)n*95/100],values[n-1]*.03));
    unsigned blocks=n/20;int steady=0;
    if(blocks>=5 && values[n/2]>.15*values[n-1]){
        steady=1;
        for(unsigned band=0;band<3;band++){
            for(unsigned j=0;j<blocks;j++){
                double sum=0;for(unsigned i=j*20;i<j*20+20;i++)
                    sum+=band==0?r[i].level:band==1?sqrt(r[i].shape[3]+r[i].shape[4]):r[i].high;
                values[j]=sum/20;
            }
            qsort(values,blocks,sizeof(*values),float_order);
            if(values[blocks*9/10]-values[blocks/10]>.18*fmax(.0001,values[blocks/2]))steady=0;
        }
    }
    for(unsigned i=0;i<n;i++){
        c[i+1].sum_low=c[i].sum_low+r[i].low;
        c[i+1].sum_high=c[i].sum_high+r[i].high;
#ifdef RC_ALPHA20
        c[i+1].sum_onset=c[i].sum_onset+r[i].onset;
#endif
    }
    for(unsigned i=0;i<n;i++){
        if(!(i%256) && stopping(stop,ctx)){free(c);free(values);return 0;}
        unsigned pre=i>10?i-10:0,end=i+10<n?i+10:n;
        unsigned back=i>2?i-2:0;
        double before=(c[i].sum_low-c[pre].sum_low)/(i>pre?i-pre:1);
        double after=(c[end].sum_low-c[i].sum_low)/(end-i);
        double lift=log1p(12*r[i].low/scale)-log1p(12*r[back].low/scale);
        if(!steady && lift>0 && after>1.45*before && r[i].low>.12*r[i].level)
            c[i].low=lift*sqrt((after-before)/scale);
        double brightness=log1p(30*r[i].high/scale)-log1p(30*r[back].high/scale);
        if(!steady && brightness>0 && r[i].level>.008*scale){
            unsigned a=i>65?i-65:0,b=i+66<n?i+66:n;
            float peak=0,local=0;
            for(unsigned j=a;j<b;j+=2)peak=fmaxf(peak,r[j].level);
            for(unsigned j=i>4?i-4:0;j<n && j<=i+4;j++)local=fmaxf(local,r[j].level);
            double quiet=1-local/fmax(.00001,peak);
            unsigned left=i>6?i-6:0,right=i+6<n?i+6:n;
            double delta=(c[right].sum_high-c[i].sum_high)/(right-i)-
                         (c[i].sum_high-c[left].sum_high)/(i>left?i-left:1);
            if(quiet>.20 && delta>0)c[i].high=brightness*sqrt(delta/scale)*quiet;
        }
        c[i].active=(float)fmax(0,fmin(1,(r[i].level/scale-.06)/.20));
        c[i].change=1;
        double spectral=0,harmonic=0;
        for(unsigned k=0;k<BANDS;k++){
            r[i].shape[k]=log1p(8*sqrt(r[i].shape[k])/scale);
            spectral+=r[i].shape[k]*r[i].shape[k];
        }
        for(unsigned k=BANDS;k<SHAPE;k++)harmonic+=r[i].shape[k]*r[i].shape[k];
        double a=1/fmax(.3,sqrt(spectral)),b=.72/fmax(.16*scale,sqrt(harmonic));
        for(unsigned k=0;k<SHAPE;k++)r[i].shape[k]*=k<BANDS?a:b;
    }
    structural_curve(r,c,n,80);structural_curve(r,c,n,210);
    unsigned live=0;
    for(unsigned i=0;i<n;i++){
        c[i].change=(i>=210 && n-i>210)?sqrt(c[i].change):0;
        if(c[i].change>0)values[live++]=c[i].change;
    }
    float threshold=.17f;
    if(live){
        float mid=median(values,live);
        for(unsigned j=0;j<live;j++)values[j]=fabsf(values[j]-mid);
        threshold=fmaxf(threshold,mid+1.5f*median(values,live));
    }
    for(unsigned i=1;i+1<n;i++){
#ifdef RC_ALPHA20
        unsigned region=(uint64_t)i*bank->passages/n;
        Rf19Family *family=bank->region[region];
        unsigned a=i>65?i-65:0,b=i+66<n?i+66:n;
        double mean=(c[b].sum_onset-c[a].sum_onset)/(b-a);
        /* Contrast with the surrounding passage. Sparse material must also
           clear an absolute flux floor to suppress numerical noise. */
        if(!steady && r[i].onset>fmax(.015,2.2*mean) && r[i].onset>=r[i-1].onset &&
           r[i].onset>r[i+1].onset && r[i].level>.0004)
            offer19(family,i*hop,r[i].onset/(.025+mean),rate*.095);
#else
        Rf19Family *family=bank->family;
#endif
        if(c[i].low>.025 && c[i].low>=c[i-1].low && c[i].low>c[i+1].low)
            offer19(family+1,i*hop,c[i].low,rate*.23);
        if(c[i].high>.03 && c[i].high>=c[i-1].high && c[i].high>c[i+1].high)
            offer19(family+2,i*hop,c[i].high,rate*.14);
        if(c[i].change>threshold && c[i].change>=c[i-1].change && c[i].change>c[i+1].change){
            unsigned at=i;float best=0;
            for(unsigned j=i-12;j<=i+12;j++)if(r[j].onset>=r[j-1].onset && r[j].onset>r[j+1].onset){
                float v=r[j].onset*(1-.35*fabs((double)i-j)/12);
                if(v>best){best=v;at=j;}
            }
            offer19(family+3,at*hop,c[i].change,rate*1.8);
        }
    }
    free(c);free(values);return 1;
}

static uint32_t random19(uint32_t *state){
    uint32_t x=*state;x^=x<<13;x^=x>>17;x^=x<<5;return *state=x;
}
#ifdef RC_ALPHA20
#include "cue_shuffle20.inc"
#else
unsigned rc19_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16]){
    Rf19Family groups[4];memcpy(groups,bank->family,sizeof(groups));
    groups[0].count=0;
    for(unsigned i=0;i<attacks->count && i<16;i++)
        offer19(groups,(uint32_t)attacks->frame[i],attacks->strength[i],rate*.075);
    unsigned order[4]={0,1,2,3},mask=0;
    for(unsigned i=1;i<4;i++)for(unsigned j=i;j && groups[order[j]].count<groups[order[j-1]].count;j--){
        unsigned t=order[j];order[j]=order[j-1];order[j-1]=t;
    }
    uint32_t seed=(uint32_t)(identity^(identity>>32))^(round*0x9e3779b9u);if(!seed)seed=1;
    memset(starts,0,16*sizeof(*starts));
    for(unsigned slot=0;slot<4;slot++)for(unsigned k=0;k<4;k++){
        unsigned row=order[k];Rf19Family *g=groups+row;
        double sum=0,weights[RC19_POOL];
        for(unsigned i=0;i<g->count;i++){
            Rf19Hit h=g->hits[i];double weight=(double)h.strength*h.strength;
            for(unsigned j=0;j<16;j++)if(mask&(1u<<j))
                if(fabs((double)starts[j]-h.frame)<=rate*.075){weight=0;break;}
            weights[i]=weight;sum+=weight;
        }
        if(sum<=0)continue;
        double target=((double)random19(&seed)/4294967296.)*sum;
        unsigned i=0;while(i+1<g->count && target>=weights[i])target-=weights[i++];
        unsigned pad=4*row+slot;starts[pad]=g->hits[i].frame;mask|=1u<<pad;
    }
    for(unsigned p=1;p<16;p++)if(mask&(1u<<p)){
        for(unsigned j=p;j%4 && starts[j]<starts[j-1];j--){
            size_t t=starts[j];starts[j]=starts[j-1];starts[j-1]=t;
        }
    }
    return mask;
}
#endif
