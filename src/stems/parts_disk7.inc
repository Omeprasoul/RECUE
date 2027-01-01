/* Cache backing owned by one sample. The file remains open across rename or
 * replacement. Only offline consumers call read(). All offsets fit off_t on
 * the existing ARM32 sample geometry. */
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef RC_CONGA8
#include <mutex>
#include <sys/uio.h>
#endif

struct StemCacheError027 : std::exception {};
constexpr size_t stem_header027=44;
static constexpr unsigned chunk7=32768;
extern "C" int rc7_pressure(size_t);
extern "C" void rc7_memory(const char*,const char*,size_t,size_t,size_t,size_t,size_t);
static uint64_t now7(){
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return uint64_t(t.tv_sec)*1000000000+t.tv_nsec;
}
static void read7(int fd,void *dst,size_t bytes,size_t offset){
    auto *p=static_cast<unsigned char*>(dst);
    while(bytes){
        ssize_t n=pread(fd,p,bytes,(off_t)offset);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)throw StemCacheError027();
        p+=n;bytes-=n;offset+=n;
    }
}
static void write7(int fd,const void *src,size_t bytes){
    auto *p=static_cast<const unsigned char*>(src);
    while(bytes){
        ssize_t n=write(fd,p,bytes);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)throw StemCacheError027();
        p+=n;bytes-=n;
    }
}
static uint64_t hash010(const void*,size_t,uint64_t=14695981039346656037ull);

// The checksum is defined in canonical plane order in 256 KiB slabs. Only
// slabs crossing a plane boundary need staging when blocks arrive interleaved.
struct SlabHash7 {
    static constexpr size_t slab=262144;
    size_t plane;
    std::vector<uint64_t> hashes;
    struct Edge {size_t index;std::vector<unsigned char> bytes;};
    std::vector<Edge> edges;
    explicit SlabHash7(size_t frames):plane(frames*8),hashes((4*plane+slab-1)/slab,14695981039346656037ull){
        for(unsigned k=1;k<4;++k){
            size_t at=plane*k,index=at/slab;
            if(at%slab && (edges.empty() || edges.back().index!=index))
                edges.push_back({index,std::vector<unsigned char>(std::min(slab,4*plane-index*slab))});
        }
    }
    void add(unsigned stem,size_t first,const float *pcm,size_t n){
        size_t at=stem*plane+first*8,left=n*8;
        auto *p=reinterpret_cast<const unsigned char*>(pcm);
        while(left){
            size_t i=at/slab,off=at%slab,part=std::min(left,slab-off);
            bool split=false;
            for(auto &e:edges)if(e.index==i){memcpy(e.bytes.data()+off,p,part);split=true;break;}
            if(!split)hashes[i]=hash010(p,part,hashes[i]);
            at+=part;p+=part;left-=part;
        }
    }
    uint64_t finish(){
        for(auto &e:edges)hashes[e.index]=hash010(e.bytes.data(),e.bytes.size());
        return hash010(hashes.data(),hashes.size()*sizeof(uint64_t));
    }
};

class StemData027 {
    const size_t frames;
    std::vector<float> memory;
    struct Block {unsigned first,n,offset;};
    std::vector<Block> index;
    int fd=-1;
#ifdef RC_CONGA8
#include "parts_verified8.inc"
#include "stem_planes8.inc"
#endif
    std::vector<char> stage;
    struct Slot {std::vector<float> pcm;unsigned first=0,n=0;};
    std::vector<Slot> slots;
    size_t submitted_frames=0;
    int put=0,taken=0,stop=0,error=0;
    int outstanding_limit=1;
    bool started=false;
    pthread_t thread{};
    std::unique_ptr<SlabHash7> hash;
    uint64_t checksum=0,wait_ns=0,write_ns=0;
    static int load(const int &v){return __atomic_load_n(&v,__ATOMIC_ACQUIRE);}
    static void signal(int &word,int value){
        __atomic_store_n(&word,value,__ATOMIC_RELEASE);
        syscall(SYS_futex,&word,FUTEX_WAKE_PRIVATE,1,nullptr,nullptr,0);
    }
    static void wait(int &word,int v){
        struct timespec delay={0,10000000};
        syscall(SYS_futex,&word,FUTEX_WAIT_PRIVATE,v,&delay,nullptr,0);
    }
    static void *writer(void *arg){
        auto &d=*static_cast<StemData027*>(arg);
        try {
            unsigned offset=44;
            for(int i=0;;++i){
                while(!load(d.stop) && load(d.put)==i)wait(d.put,i);
                if(load(d.stop))break;
                Slot &slot=d.slots[i%d.slots.size()];
                auto begin=now7();
#ifdef RC_CONGA8
                struct iovec vec[5]={{&slot.n,4}};
                for(unsigned stem=0;stem<4;++stem)
                    vec[stem+1]={slot.pcm.data()+stem*chunk7*2,8u*slot.n};
                for(unsigned k=0;k<5;){
                    ssize_t done=writev(d.fd,vec+k,5-k);
                    if(done<0 && errno==EINTR)continue;
                    if(done<=0)throw StemCacheError027();
                    while(k<5 && (size_t)done>=vec[k].iov_len){done-=vec[k].iov_len;++k;}
                    if(done){
                        vec[k].iov_base=static_cast<char*>(vec[k].iov_base)+done;
                        vec[k].iov_len-=done;
                    }
                }
#else
                write7(d.fd,&slot.n,4);
#endif
                d.index.push_back({slot.first,slot.n,offset+4});
                for(unsigned stem=0;stem<4;++stem){
                    const float *p=slot.pcm.data()+stem*chunk7*2;
#ifndef RC_CONGA8
                    write7(d.fd,p,8*slot.n);
#endif
                    d.hash->add(stem,slot.first,p,slot.n);
                }
                offset+=4+32*slot.n;
                d.write_ns+=now7()-begin;
                signal(d.taken,i+1);
            }
        } catch(...){signal(d.error,1);}
        return nullptr;
    }
    void join(){
        if(started){
            signal(stop,1);
            syscall(SYS_futex,&put,FUTEX_WAKE_PRIVATE,1,nullptr,nullptr,0);
            pthread_join(thread,nullptr);
            started=false;
        }
    }
public:
    std::string path;
    StemData027(size_t samples,bool in_memory):frames(samples/8),memory(in_memory?samples:0){}
    ~StemData027(){join();if(fd>=0)close(fd);if(!stage.empty())unlink(stage.data());}
    size_t size() const{return frames*8;}
    size_t buffer_bytes() const{return slots.size()*chunk7*32;}
    void adapt(bool pressure){outstanding_limit=pressure?1:(int)slots.size();}
    bool streaming() const{return fd>=0;}
    float *data(){return memory.data();}
    const float *data() const{return memory.data();}
    float &operator[](size_t i){return memory[i];}
    uint64_t digest() const{return checksum;}
    void create_stream(const char *target){
        path=target;
        std::string name=path+".XXXXXX";
        stage.assign(name.begin(),name.end());stage.push_back(0);
        fd=mkstemp(stage.data());
        if(fd<0){stage.clear();throw StemCacheError027();}
        unsigned char header[44]={};write7(fd,header,44);
        slots.resize(rc7_pressure(frames*8)?1:2);
        outstanding_limit=slots.size();
        for(auto &slot:slots)slot.pcm.resize(chunk7*8);
        hash=std::make_unique<SlabHash7>(frames);
        if(pthread_create(&thread,nullptr,writer,this))throw StemCacheError027();
        started=true;
    }
    float *acquire(RcuStemCancel010 cancel,void *ctx){
        int i=load(put);
        uint64_t begin=0;
        for(;;){
            check(cancel,ctx);
            if(load(error))throw StemCacheError027();
            int done=load(taken);
            if(i-done<outstanding_limit)break;
            if(!begin)begin=now7();
            wait(taken,done);
        }
        if(begin)wait_ns+=now7()-begin;
        return slots[i%slots.size()].pcm.data();
    }
    void offer(size_t first,unsigned n){
        if(!n || n>chunk7 || first!=submitted_frames || first+n>frames)throw StemCacheError027();
        int i=load(put);
        auto &slot=slots[i%slots.size()];
        slot.first=first;slot.n=n;
        if(!first)rc5_first_region();
        submitted_frames+=n;signal(put,i+1);
    }
    void finish_stream(RcuStemCancel010 cancel,void *ctx){
        uint64_t begin=now7();
        for(;;){
            check(cancel,ctx);
            if(load(error))throw StemCacheError027();
            int done=load(taken);
            if(done==load(put))break;
            wait(taken,done);
        }
        join();
        if(submitted_frames!=frames)throw StemCacheError027();
        checksum=hash->finish();hash.reset();
        std::vector<Slot>().swap(slots);
        rc5_writer_times(write_ns,wait_ns,now7()-begin);
    }
    void publish(const char *target,const unsigned char (&header)[44],RcuStemCancel010 cancel,void *ctx){
        if(lseek(fd,0,SEEK_SET)!=0)throw StemCacheError027();
        write7(fd,header,sizeof(header));
#ifndef RC_CONGA11
        if(fsync(fd))throw StemCacheError027();
#endif
        check(cancel,ctx);
        struct stat before{},after{};
        if(fstat(fd,&before))throw StemCacheError027();
        int writer=fd;fd=-1;
        if(close(writer) || rename(stage.data(),target))throw StemCacheError027();
        stage.clear();
        fd=open(target,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
        if(fd<0 || fstat(fd,&after) || after.st_dev!=before.st_dev ||
           after.st_ino!=before.st_ino || after.st_size!=before.st_size)throw StemCacheError027();
    }
    void reopen(const char *target,unsigned rate,bool blocked,uint64_t expected,RcuStemCancel010 cancel,void *ctx,int owned){
        fd=owned; path=target; // same open file description as the validated header
        struct stat st;
        if(fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode))throw StemCacheError027();
        const uint64_t payload=44+32ull*frames;
        if(st.st_size<0 || (uint64_t)st.st_size<payload)throw StemCacheError027();
        const uint64_t extra=(uint64_t)st.st_size-payload;
        const uint64_t records=blocked?extra/4:1;
        if(blocked){
            // Both the C6 resampled emitter and C7 may split one output
            // interval. Bound metadata by their actual worst-case geometry.
            size_t max_blocks=3+frames/chunk7+frames/rate+frames/(2*rate+2);
            if(extra%4 || !records || records>max_blocks)throw StemCacheError027();
        }else if(extra)throw StemCacheError027();
#ifdef RC_CONGA8
        check(cancel,ctx);
        if(verified_index(st,expected,rate,blocked,false)){checksum=expected;return;}
#endif
        index.reserve(records);
        SlabHash7 verify(frames);
        std::vector<float> tmp(chunk7*2);
        size_t offset=44;
        for(size_t first=0;first<frames;){
            uint32_t length=frames;
            if(blocked){
                read7(fd,&length,4,offset);offset+=4;
                if(!length || length>chunk7 || length>frames-first)throw StemCacheError027();
            }
            if(offset+32ull*length>(uint64_t)st.st_size)throw StemCacheError027();
            if(index.size()>=records)throw StemCacheError027();
            index.push_back({(unsigned)first,length,(unsigned)offset});
            for(unsigned s=0;s<4;++s){
                for(unsigned j=0;j<length;){
                    check(cancel,ctx);
                    unsigned n=std::min(chunk7,length-j);
                    read7(fd,tmp.data(),8*n,offset);
#ifdef RC_ARM32_CACHE26
                    if(!cache_finite26(tmp.data(),2*n))throw StemCacheError027();
#else
                    for(unsigned k=0;k<2*n;++k)if(!std::isfinite(tmp[k]))throw StemCacheError027();
#endif
                    verify.add(s,first+j,tmp.data(),n);
                    offset+=8*n;j+=n;
                }
            }
            first+=length;
        }
        checksum=verify.finish();
        if(offset!=(size_t)st.st_size || checksum!=expected)throw StemCacheError027();
#ifdef RC_CONGA8
        struct stat end{};
        if(fstat(fd,&end) || !same_revision(st,end))throw StemCacheError027();
        verified_index(end,expected,rate,blocked,true);
#endif
    }
    void read(unsigned s,size_t first,size_t n,float *out) const{
        if(s>=4 || first>frames || n>frames-first)throw StemCacheError027();
        if(!streaming()){memcpy(out,data()+2*(s*frames+first),8*n);return;}
        auto it=std::upper_bound(index.begin(),index.end(),first,
            [](size_t f,const Block &b){return f<b.first;});
        if(it==index.begin())throw StemCacheError027();
        --it;
        while(n){
            if(it==index.end() || first<it->first || first>=size_t(it->first)+it->n)throw StemCacheError027();
            size_t inside=first-it->first,k=std::min(n,it->n-inside);
            read7(fd,out,k*8,it->offset+8*(s*it->n+inside));
            n-=k;first+=k;out+=2*k;++it;
        }
    }
};
