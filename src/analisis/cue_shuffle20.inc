/* Draw from audible events across the sample. Passage and detector usage
 * affect the odds within a draw only. The saved project owns the final cues. */
#if defined(RC_RC1)
unsigned rc_mode_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                         unsigned round,unsigned rate,size_t starts[16],const size_t favorites[16],unsigned kept,unsigned mode){
#elif defined(RC_ALPHA23)
unsigned rc23_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16],const size_t favorites[16],unsigned kept){
#else
unsigned rc19_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16]){
#endif
    typedef struct {uint32_t frame;unsigned region,family;double weight;} Choice;
    Choice choices[RC20_PASSAGES*RC19_FAMILIES*RC19_POOL+16];
    double odds[sizeof(choices)/sizeof(choices[0])];
    unsigned offered[RC20_PASSAGES]={0},used[RC20_PASSAGES]={0},types[RC19_FAMILIES]={0},count=0;
    unsigned passages=bank->passages?bank->passages:1;
    for(unsigned r=0;r<passages;r++)for(unsigned k=0;k<RC19_FAMILIES;k++){
#ifdef RC_RC1
        if(mode && mode!=k+1)continue;
#endif
        const Rf19Family *f=&bank->region[r][k];
        float peak=0;for(unsigned i=0;i<f->count;i++)peak=fmaxf(peak,f->hits[i].strength);
        for(unsigned i=0;i<f->count;i++){
            const Rf19Hit h=f->hits[i];
            choices[count++]=(Choice){h.frame,r,k,.35+.65*sqrt(h.strength/peak)};
            offered[r]++;
        }
    }
#ifdef RC_RC1
    if(mode<=1)
#endif
    for(unsigned i=0;i<attacks->count && i<16;i++){
        uint32_t frame=(uint32_t)attacks->frame[i];
        unsigned r=(uint64_t)frame*passages/((uint64_t)bank->last+1);
        if(r>=passages)r=passages-1;
        choices[count++]=(Choice){frame,r,0,.8};offered[r]++;
    }
    uint32_t seed=(uint32_t)(identity^(identity>>32))^(round*0x9e3779b9u);if(!seed)seed=1;
    for(unsigned i=0;i<count;i++)choices[i].weight/=sqrt(offered[choices[i].region]);
    memset(starts,0,16*sizeof(*starts));
    unsigned slots=0;
    unsigned capacity=16;
#ifdef RC_ALPHA23
    capacity-=kept;
    for(unsigned i=0;i<count;i++)for(unsigned j=0;j<kept;j++)
        if(fabs((double)choices[i].frame-favorites[j])<=.075*rate)choices[i].weight=0;
#endif
    for(;slots<capacity;slots++){
        double total=0;
        for(unsigned i=0;i<count;i++){
            Choice *v=choices+i;
            odds[i]=v->weight/((1.+used[v->region])*(1.+used[v->region])*(1.+.18*types[v->family]));
            total+=odds[i];
        }
        if(!(total>0))break;
        double target=total*((double)random19(&seed)/4294967296.);
        unsigned pick=0;while(pick+1<count && target>=odds[pick])target-=odds[pick++];
        Choice selected=choices[pick];
        starts[slots]=selected.frame;used[selected.region]++;types[selected.family]++;
        for(unsigned i=0;i<count;i++){
            double gap=fabs((double)choices[i].frame-selected.frame)/rate;
            if(gap<=.075)choices[i].weight=0;
            else if(gap<.5)choices[i].weight*=.3+1.4*gap;
        }
    }
    for(unsigned i=1;i<slots;i++){
        size_t frame=starts[i];unsigned j=i;
        while(j && starts[j-1]>frame){starts[j]=starts[j-1];j--;}
        starts[j]=frame;
    }
    return (1u<<slots)-1;
}
#ifdef RC_RC1
unsigned rc23_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16],const size_t favorites[16],unsigned kept){
    return rc_mode_shuffle(bank,attacks,identity,round,rate,starts,favorites,kept,0);
}
#endif
#ifdef RC_ALPHA23
unsigned rc19_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16]){
    return rc23_shuffle(bank,attacks,identity,round,rate,starts,NULL,0);
}
#endif
