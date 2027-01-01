// Import a pre-existing, complete separation only on a cache miss. The
// canonical store never points at the transport volume during playback.
extern "C" void rc8_drop_index(const char *path){
    struct stat st;if(!stat(path,&st))StemData027::release_receipt(st);
}
extern "C" RcuStems010 *rc8_import_stream(FILE *input,const char *target,uint64_t identity,
                                        size_t frames,unsigned rate,RcuStemCancel010 stop,void *ctx,off_t offset){
    if(!input)return nullptr;
    struct stat st{};
    if(fseeko(input,offset,SEEK_SET) || fstat(fileno(input),&st) || !S_ISREG(st.st_mode))return nullptr;
    st.st_size-=offset;
    if(
       st.st_size<(off_t)(44+32ull*frames) || st.st_size>(off_t)(44+36ull*frames))return nullptr;
    char tmp[1200];
    if(snprintf(tmp,sizeof(tmp),"%s.XXXXXX",target)>=(int)sizeof(tmp))return nullptr;
    int fd=mkstemp(tmp);
    if(fd<0)return nullptr;
    try{
        std::vector<char> buf(262144);
        for(off_t left=st.st_size;left>0;){
            check(stop,ctx);
            size_t n=std::min<off_t>(left,buf.size());
            if(fread(buf.data(),1,n,input)!=n)throw StemCacheError027();
            write7(fd,buf.data(),n);left-=n;
        }
        if(fgetc(input)!=EOF || ferror(input))throw StemCacheError027();
#ifndef RC_CONGA11
        if(fsync(fd))throw StemCacheError027();
#endif
        int rc=close(fd);fd=-1;if(rc)throw StemCacheError027();
        std::unique_ptr<RcuStems010> set(rcu_stems010_cache_load(tmp,identity,frames,rate,stop,ctx));
        if(!set)throw StemCacheError027();
        set->data.path=target;
        check(stop,ctx);
        if(rename(tmp,target))throw StemCacheError027();
        return set.release();
    }catch(...){if(fd>=0)close(fd);unlink(tmp);return nullptr;}
}
extern "C" RcuStems010 *rc8_import_cache(const char *source,const char *target,uint64_t identity,
                                        size_t frames,unsigned rate,RcuStemCancel010 stop,void *ctx){
    if(!source || !target || !strcmp(source,target))return nullptr;
    std::unique_ptr<FILE,decltype(&fclose)> input(fopen(source,"rb"),fclose);
    return rc8_import_stream(input.get(),target,identity,frames,rate,stop,ctx,0);
}
