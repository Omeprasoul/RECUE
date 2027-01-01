/* Included by sample_features19.c. Rows run at approximately 100 Hz. */
enum { RC19_SPAN=1600, RC19_STEP=800, RC19_LAGS=610 };
typedef struct { float ac[RC19_LAGS]; unsigned first,length; } Region19;

static void region_ac(Plan19 *p,const Row19 *rows,unsigned n,Region19 *out){
    unsigned size=2;while(size<2*n)size*=2;
    for(unsigned b=0;b<FLUX;b++){
        double mean=0;for(unsigned i=0;i<n;i++)mean+=rows[i].flux[b];mean/=n;
        if(mean<.0005)continue;
        memset(p->work,0,size*sizeof(*p->work));
        for(unsigned i=0;i<n;i++)p->work[i].re=(float)(rows[i].flux[b]-mean);
        transform(p,size);
        for(unsigned j=0;j<size;j++){
            Complex19 a=p->work[j];p->work[j]=(Complex19){a.re*a.re+a.im*a.im,0};
        }
        transform(p,size);
        double zero=p->work[0].re;if(zero<=1.e-12)continue;
        for(unsigned j=1;j<RC19_LAGS && j<n;j++)out->ac[j]+=p->work[j].re/(zero*FLUX);
    }
}
static double local_support(const Region19 *r,double bpm,double hz){
    double sum=0;
    for(unsigned beat=1;beat<=4;beat*=2){
        double pos=beat*60*hz/bpm;unsigned i=(unsigned)pos;
        if(i+1<RC19_LAGS)sum+=r->ac[i]+(pos-i)*(r->ac[i+1]-r->ac[i]);
    }
    return sum/3;
}

/* Preserve an unambiguous fast (or slow) pulse when nearly all attacks
 * are isolated and their inter-onset intervals agree. */
static double regular_train(const Row19 *r,unsigned n,double hz){
    double sum=0,peak=0;unsigned hist[161]={0},last=0,count=0;
    for(unsigned i=0;i<n;i++){sum+=r[i].onset;peak=fmax(peak,r[i].onset);}
    double floor=fmax(peak*.15,3*sum/n);
    for(unsigned i=3;i+1<n;i++)if(r[i].onset>floor && r[i].onset>=r[i-1].onset &&
        r[i].onset>r[i+1].onset && (!last || i-last>=9)){
        unsigned d=i-last;if(last){count++;if(d<=160)hist[d]++;}last=i;
    }
    if(count<4)return 0;
    for(unsigned i=24;i<=151;i++){
        unsigned c=hist[i-1]+hist[i]+hist[i+1];
        if(c>=.9*count)return 60*hz*c/((i-1.)*hist[i-1]+i*hist[i]+(i+1.)*hist[i+1]);
    }
    return 0;
}

static double grid_fit(const Row19 *r,unsigned n,double hz,double candidate){
    double best=-1,winner=candidate;
    for(double bpm=candidate*.96;bpm<=candidate*1.04;bpm+=.20){
        double phase=0,step=bpm*24/(60*hz);
        float bins[24][FLUX]={{0}};unsigned count[24]={0};
        for(unsigned t=0;t<n;t++){
            unsigned j=(unsigned)phase;count[j]++;
            for(unsigned k=0;k<FLUX;k++)bins[j][k]+=r[t].flux[k];
            phase+=step;if(phase>=24)phase-=24;
        }
        for(unsigned j=0;j<24;j++)if(count[j])
            for(unsigned k=0;k<FLUX;k++)bins[j][k]/=count[j];
        double support=0;
        for(unsigned k=0;k<FLUX;k++){
            double peak=0,sum=0;
            for(unsigned j=0;j<24;j++){
                double v=bins[(j+23)%24][k]+bins[j][k]+bins[(j+1)%24][k];
                peak=fmax(peak,v);sum+=v;
            }
            if(sum>.001)support+=peak/(sum/24);
        }
        if(support>best){best=support;winner=bpm;}
    }
    return winner;
}

/* Three isolated drum hits can produce strong correlations at several
 * subdivisions. Require two agreeing intervals before assigning them a BPM.
 * A sustained passage goes through the full regional analysis. */
static int sparse_tempo19(const Row19 *rows,unsigned n,double hz,double *bpm){
    double peak=0;for(unsigned i=0;i<n;i++)peak=fmax(peak,rows[i].level);
    double gate=fmax(.0002,.035*peak);
    unsigned starts[4]={0},count=0,last=0;
    for(unsigned i=0;i<n;i++)if(rows[i].level>=gate){
        if(!count || i-last>hz*.08){
            if(count==4)return 0;
            starts[count++]=i;
        }
        last=i;
        if(i-starts[count-1]>.45*hz)return 0;
    }
    *bpm=0;
    if(count>=3){
        double mean=(double)(starts[count-1]-starts[0])/(count-1);
        for(unsigned j=1;j<count;j++)if(fabs(starts[j]-starts[j-1]-mean)>.06*mean)return 1;
        double t=60*hz/mean;if(t>=40 && t<=240)*bpm=t;
    }
    return 1;
}

static int review_regions19(Plan19 *p,const Row19 *rows,unsigned n,double hz,
                            double *tempo,int *approx,RcuBpm017State *state,RcuTempoStop18 stop,void *ctx){
    double sparse;
    if(sparse_tempo19(rows,n,hz,&sparse)){
        *tempo=sparse;*approx=sparse>0;*state=sparse>0?RCU_BPM017_REGIONAL:RCU_BPM017_NO_PATH;
        return 1;
    }
    if(n<100)return 1;
    double train=regular_train(rows,n,hz);
    if(train>=40 && train<=240){
        if(!(*tempo>0) || fabs(*tempo-train)>.015*train){
            *tempo=train;*approx=1;*state=RCU_BPM017_REGIONAL;
        }
        return 1;
    }
    unsigned max=n<=RC19_SPAN?1:1+(n-RC19_SPAN+RC19_STEP-1)/RC19_STEP;
    Region19 *regions=calloc(max,sizeof(*regions));float *votes=calloc(max,sizeof(float));
    int ok=0;
    if(!regions || !votes)goto done;
    unsigned used=0;
    for(unsigned j=0;j<max;j++){
        unsigned a=j*RC19_STEP;
        if(n>RC19_SPAN && a>n-RC19_SPAN)a=n-RC19_SPAN;
        unsigned length=n<RC19_SPAN?n:RC19_SPAN;
        /* Remove silence and stationary sustains from the vote. */
        double sum=0,sum2=0,peak=0,bucket=0;unsigned blocks=0,attacks=0;
        for(unsigned t=0;t<length;t++){
            bucket+=rows[a+t].level;peak=fmax(peak,rows[a+t].onset);
            if(t%10==9){sum+=bucket;sum2+=bucket*bucket;blocks++;bucket=0;}
        }
        for(unsigned t=3;t+1<length;t++)
            if(rows[a+t].onset>fmax(.004,.10*peak) && rows[a+t].onset>rows[a+t-1].onset &&
               rows[a+t].onset>=rows[a+t+1].onset)attacks++;
        if(stopping(stop,ctx))goto done;
        if(attacks<4 || !blocks || sum2*blocks<=sum*sum*1.0025)continue;
        Region19 *reg=regions+used++;reg->first=a;reg->length=length;
        region_ac(p,rows+a,length,reg);
    }
    if(used){
        enum { TICKS=4001 };
        float curve[TICKS];unsigned strongest=0;
        for(unsigned t=0;t<TICKS;t++){
            if(!(t%128) && stopping(stop,ctx))goto done;
            double bpm=40+t*.05;
            for(unsigned j=0;j<used;j++)votes[j]=(float)local_support(regions+j,bpm,hz);
            curve[t]=median(votes,used);
            if(curve[t]>curve[strongest])strongest=t;
        }
        double base=40+.05*strongest,best=0,winner=0;
        for(unsigned octave=0;octave<5;octave++){
            const double ratios[]={.25,.5,1,2,4};double expected=base*ratios[octave];
            if(expected<39 || expected>248)continue;
            unsigned start=(unsigned)fmax(0,(expected*.966-40)*20);
            unsigned end=(unsigned)fmax(0,fmin(TICKS-1,(expected*1.0356-40)*20));
            if(start>end)continue;
            unsigned local=start;
            for(unsigned t=start+1;t<=end;t++)if(curve[t]>curve[local])local=t;
            double bpm=40+.05*local,distance=log2(bpm/100)/.65;
            double weight=curve[local]*exp(-.5*distance*distance);
            if(weight>best){best=weight;winner=bpm;}
        }
        if(winner && curve[strongest]>.016){
            for(unsigned j=0;j<used;j++){
                if(stopping(stop,ctx))goto done;
                votes[j]=(float)grid_fit(rows+regions[j].first,regions[j].length,hz,winner);
            }
            double measured=median(votes,used);
            if(!(*tempo>0) || fabs(*tempo-measured)>.015*measured){
                *tempo=measured;*approx=1;*state=RCU_BPM017_REGIONAL;
            }
        }
    }
    ok=1;
done:
    free(regions);free(votes);return ok;
}
