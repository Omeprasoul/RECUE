/* A cache carries the ordered FNV digest of its 256 KiB slab digests.
   The build tag separates this format from the single-stream Conga 2 hash.
   Each worker reads disjoint PCM, retaining the finite-value check. */
struct CacheSlabs3 {
    const RcuStems010 &set;
    size_t base;
    static constexpr size_t floats = 65536;
    uint64_t digest[32];
    bool finite[32];

    static void run(void *ptr,int tile,int) {
        auto &batch=*static_cast<CacheSlabs3*>(ptr);
        size_t start=batch.base+tile*floats;
        size_t count=std::min(floats,batch.set.data.size()-start);
        const float *pcm=batch.set.data.data()+start;
        bool valid=true;
        for(size_t i=0;i<count;++i) valid &= std::isfinite(pcm[i]);
        batch.finite[tile]=valid;
        batch.digest[tile]=hash010(pcm,count*sizeof(float));
    }
};

static uint64_t stem_checksum027(const RcuStems010 &set,RcuStemCancel010 cancel,void *ctx) {
    CacheSlabs3 batch{set};
    uint64_t hash=14695981039346656037ull;
    for(size_t start=0;start<set.data.size();start+=32*CacheSlabs3::floats) {
        check(cancel,ctx);
        batch.base=start;
        int tiles=std::min<size_t>(32,(set.data.size()-start+CacheSlabs3::floats-1)/CacheSlabs3::floats);
        for(int tile=0;tile<tiles;++tile)CacheSlabs3::run(&batch,tile,0);
        for(int i=0;i<tiles;++i) if(!batch.finite[i]) throw std::runtime_error("nonfinite stem");
        hash=hash010(batch.digest,tiles*sizeof(uint64_t),hash);
    }
    return hash;
}
