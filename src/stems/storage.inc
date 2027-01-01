#include "parts_disk7.inc"
struct RcuStems010 {
 size_t frames;
 unsigned rate;
 StemData027 data;
 RcuStems010(size_t n,unsigned hz,bool in_memory):frames(n),rate(hz),data(n*8,in_memory){}
};

#include "parts_cache3.inc"
static void publish027(RcuStems010 &set,const char *path,uint64_t identity,RcuStemCancel010 cancel,void *ctx){
 const uint64_t frames=set.frames,model=0xb9de4956452b3c7aull,hash=set.data.digest();
 const uint32_t rate=set.rate;
 unsigned char header[stem_header027];
 memcpy(header,set.data.streaming()?"SPL4B2B1":"SPL4B2C1",8);memcpy(header+8,&frames,8);memcpy(header+16,&rate,4);
 memcpy(header+20,&model,8);memcpy(header+28,&identity,8);memcpy(header+36,&hash,8);
 check(cancel,ctx);
 set.data.publish(path,header,cancel,ctx);
}
extern "C" void rcu_stems010_destroy(RcuStems010 *s){delete s;}
extern "C" const float *rcu_stems010_source(const RcuStems010 *s,unsigned stem){return s && stem<4 && !s->data.streaming()?s->data.data()+(size_t)stem*s->frames*2:nullptr;}
extern "C" size_t rcu_stems010_frames(const RcuStems010 *s){return s?s->frames:0;}
extern "C" unsigned rcu_stems010_rate(const RcuStems010 *s){return s?s->rate:0;}
extern "C" size_t rcu_stems010_bytes(const RcuStems010 *s){return s?sizeof(*s)+(s->data.streaming()?s->data.buffer_bytes():s->data.size()*sizeof(float)):0;}
extern "C" void rcu_stems010_gains(unsigned on,unsigned solo,const float levels[4],float gains[4]){
 if(!gains)return;
 for(unsigned s=0;s<4;s++)gains[s]=(on&(1u<<s)) && (!solo || (solo&(1u<<s))) && levels && std::isfinite(levels[s])?std::max(0.f,std::min(1.f,levels[s])):0;
}
static uint64_t hash010(const void *p,size_t n,uint64_t h){
 const unsigned char *b=(const unsigned char*)p;for(size_t i=0;i<n;i++)h=(h^b[i])*1099511628211ull;return h;
}
extern "C" unsigned long long rcu_stems010_identity(const float *pcm,size_t n,unsigned rate){
 if(!pcm || n>SIZE_MAX/8)return 0;uint64_t frames=n,h=hash010(&frames,8);h=hash010(&rate,4,h);return hash010(pcm,n*8,h);
}
extern "C" RcuStems010 *rcu_stems010_cache_load(const char *path,unsigned long long identity,size_t frames,unsigned rate,RcuStemCancel010 cancel,void *ctx){
 if(!path || !frames || rate<8000 || rate>192000 || frames>16000000u)return nullptr;
 try{
  std::unique_ptr<FILE,decltype(&fclose)> f(fopen(path,"rb"),fclose);if(!f)return nullptr;
  char magic[8];uint64_t n,model,id,hash;uint32_t sr;
  if(fread(magic,1,8,f.get())!=8 || (memcmp(magic,"SPL4B2B1",8) && memcmp(magic,"SPL4B2C1",8)) || fread(&n,8,1,f.get())!=1 || fread(&sr,4,1,f.get())!=1 ||
   fread(&model,8,1,f.get())!=1 || fread(&id,8,1,f.get())!=1 || fread(&hash,8,1,f.get())!=1 ||
   n!=frames || sr!=rate || model!=0xb9de4956452b3c7aull || id!=identity)return nullptr;
  std::unique_ptr<RcuStems010> s(new RcuStems010(frames,rate,false));
  s->data.reopen(path,rate,!memcmp(magic,"SPL4B2B1",8),hash,cancel,ctx,dup(fileno(f.get())));
  return s.release();
 }catch(...){return nullptr;}
}
extern "C" int rcu_stems010_cache_save(const char *path,unsigned long long identity,const RcuStems010 *s,RcuStemCancel010 cancel,void *ctx){
 if(!path || !s)return -1;
 uint64_t checked_hash;
 try {checked_hash=s->data.streaming()?s->data.digest():stem_checksum027(*s,cancel,ctx);} catch (...) {return -1;}
 std::string tmp=std::string(path)+".XXXXXX";std::vector<char> name(tmp.begin(),tmp.end());name.push_back(0);
 int fd=mkstemp(name.data());if(fd<0)return -1;FILE *f=fdopen(fd,"wb");if(!f){close(fd);unlink(name.data());return -1;}
 uint64_t n=s->frames,model=0xb9de4956452b3c7aull,id=identity,hash=checked_hash;uint32_t rate=s->rate;
 bool ok=fwrite("SPL4B2C1",1,8,f)==8 && fwrite(&n,8,1,f)==1 && fwrite(&rate,4,1,f)==1 && fwrite(&model,8,1,f)==1 &&
 fwrite(&id,8,1,f)==1 && fwrite(&hash,8,1,f)==1;
 for(size_t i=0;ok && i<s->data.size();i+=65536){if(cancel && cancel(ctx)){ok=false;break;}size_t n=std::min((size_t)65536,s->data.size()-i);float tmp[65536];
   try{size_t j=0;while(j<n){
    size_t at=i+j,span=2*s->frames,k=std::min(n-j,span-at%span);
    s->data.read(at/span,(at%span)/2,k/2,tmp+j);j+=k;
   }ok=fwrite(tmp,4,n,f)==n;}catch(...){ok=false;}}
 if(fclose(f))ok=false;if(ok && !rename(name.data(),path))return 0;unlink(name.data());return -1;
}

extern "C" const char *rc7_cache_path(const RcuStems010*s){return s?s->data.path.c_str():nullptr;}
extern "C" int rc7_read_pcm(const RcuStems010*s,unsigned stem,size_t first,size_t n,float*dst){
 if(!s || !dst)return 0;
 try{s->data.read(stem,first,n,dst);return 1;}catch(...){return 0;}
}

extern "C" int rc8_mix_window(const RcuStems010 *s,const float *g,size_t f,size_t n,float *pcm){
 try{s->data.mix_window(g,f,n,pcm);return 1;}catch(...){return 0;}
}
extern "C" size_t rc8_plane_bytes(const RcuStems010 *s){return s?s->data.plane_bytes():0;}
extern "C" void rc8_trim_planes(const RcuStems010 *s,int low){s->data.trim_planes(low);}
