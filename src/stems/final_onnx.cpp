// USE YOUR IMAGINATION - NAMASTEMS
// Offline CPU separator. The sampler sees a four-plane storage ABI.
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include "stems010.h"
#include <unsupported/Eigen/FFT>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include "spleeter_workers.hpp"
extern "C" {
#include "stems_runlog.h"
#include "sha040.h"
}
namespace {
struct Cancelled{};
void check(RcuStemCancel010 cancel,void *ctx){if(cancel && cancel(ctx))throw Cancelled{};}
}
#include "storage.inc"
#include "stems_import8.inc"
#include "stems030_phase.hpp"
extern "C" void rc6_bind_weights(void **) {}
extern "C" void rc6_release_weights(void **owner){if(owner)*owner=nullptr;}
extern "C" size_t rc7_retained_weights(int){return 0;}

namespace {
using Buffer=std::vector<float>;
using Planes=std::array<Buffer,4>; // interleaved stereo per source, public order
std::atomic_flag busy=ATOMIC_FLAG_INIT;

struct Runtime {
 void *handle=nullptr;
 Runtime(){
  Dl_info info{};
  if(!dladdr((void*)&busy,&info))throw std::runtime_error("plugin location");
  std::string file(info.dli_fname);
  file=file.substr(0,file.find_last_of('/'))+"/../Runtime/" FINAL_ARCH "/libonnxruntime.so";
  handle=dlopen(file.c_str(),RTLD_NOW|RTLD_LOCAL);
  if(!handle)throw std::runtime_error(dlerror());
  auto entry=reinterpret_cast<decltype(&OrtGetApiBase)>(dlsym(handle,"OrtGetApiBase"));
  auto api=entry?entry()->GetApi(ORT_API_VERSION):nullptr;
  if(!api){dlclose(handle);throw std::runtime_error("runtime version");}
  Ort::InitApi(api);
 }
 ~Runtime(){dlclose(handle);}
};

Ort::Session load(Ort::Env& env,const Ort::SessionOptions& opts,const std::string& path,
                  const char *digest,RcuStemCancel010 stop,void *ctx){
 int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC);
 if(fd<0)throw std::runtime_error("missing model");
 struct stat st{};
 if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>400000000){
  close(fd);throw std::runtime_error("model size");
 }
 const size_t size=st.st_size;
 void *bytes=mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0);close(fd);
 if(bytes==MAP_FAILED)throw std::bad_alloc();
 struct Mapping{void *p;size_t n;~Mapping(){munmap(p,n);}} mapped{bytes,size};
 sha40 hash;sha40_init(&hash);
 for(size_t pos=0;pos<size;pos+=1048576){
  check(stop,ctx);
  sha40_update(&hash,static_cast<char*>(bytes)+pos,std::min<size_t>(1048576,size-pos));
 }
 unsigned char sum[32];sha40_final(&hash,sum);
 char hex[65];for(int i=0;i<32;i++)snprintf(hex+2*i,3,"%02x",sum[i]);
 if(strcmp(hex,digest))throw std::runtime_error("model digest");
 return Ort::Session(env,bytes,size,opts);
}

class Network {
 Ort::Env env{ORT_LOGGING_LEVEL_ERROR,"RECUE FINAL"};
 Ort::SessionOptions options;
 std::vector<Ort::Session> nets;
 Ort::MemoryInfo ram=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
 SpleeterWorkers team;
 std::array<Eigen::FFT<float>,4> transforms;
 Buffer hann=Buffer(4096);
 Planes estimates;
 std::array<float,1024> phase_gain{};
public:
 Ort::RunOptions run;
 template<class F> void ranges(size_t count,F&& fn){
  team.run([&](unsigned lane){fn(lane,count*lane/4,count*(lane+1)/4);});
 }
 static constexpr size_t length=512*1024-3072;
 Network(const std::string& model,RcuStemCancel010 stop,void *ctx){
  // Four independent U-Nets run concurrently. Each owns one compute lane.
  /* DEVIATION 1 of 3 from the 0.5.1 copy.
   * In 0.5.1 the four networks compute at the same time, each with one thread: SetIntraOpNumThreads(1). Here they
   * compute one after another (DEVIATION 2), each with four threads, so that only the tensors of one network are
   * in memory and not those of all four. The arithmetic does not change: the four parts come out bit-for-bit identical.
   * The three threads ONNX Runtime creates per network are spawned from the lanes and inherit their cores and priority.
   * It was three threads per network at first; it is four since the separation also uses
   * core 0 (stems_hilo.h). */
  options.SetIntraOpNumThreads(4);
  for(auto& transform:transforms)transform.SetFlag(Eigen::FFT<float>::HalfSpectrum);
  for(size_t j=0;j<hann.size();++j)hann[j]=.5-.5*std::cos(j*(2*3.141592653589793/4096));
  for(size_t phase=0;phase<phase_gain.size();++phase){
   for(int window=3;window>=0;--window){
    const float w=hann[window*1024+phase];
    phase_gain[phase]+=w*w;
   }
  }
  options.SetInterOpNumThreads(1);
  options.DisableCpuMemArena();
  options.DisableMemPattern();
  options.AddConfigEntry("session.intra_op.allow_spinning","0");
  const std::string dir=model.substr(0,model.find_last_of('/')+1);
  const char *names[]={"vocals.fp16.onnx","other.fp16.onnx","bass.fp16.onnx","drums.fp16.onnx"};
  const char *hashes[]={"db47148ab1c52709ce694893f532c91abfe3edc4d46238939570e036a22878ca",
    "3cc59116cb7195946ab9596d8ca25984d09c0f8a70db8cf85d063132f97bc61d","ba4c4949a27222492cca49859901a873b4b71461dc48c7c5a51f93d31eb11f55",
    "7ae4002e5633634674f74dc3356d5875b0da894d59ce0f60e844bb8f9cb8aa92"};
  for(unsigned s=0;s<4;++s)nets.emplace_back(nullptr);
  team.run([&](unsigned s){nets[s]=load(env,options,s?dir+names[s]:model,hashes[s],stop,ctx);});
 }
 Planes predict(Buffer& input,size_t valid,RcuStemCancel010 stop,void *ctx){
  /* DEVIATION 3 of 3: in 0.5.1 the four output planes are allocated here, before the networks
   * (for(auto& plane:out)plane.resize(2*valid);). Here they are allocated when needed, when the windows are summed,
   * and the input window is released as soon as its spectrum is done: about 21 MB less while the networks
   * compute. The arithmetic does not change. */
  Planes out;
  constexpr size_t fft=4096,hop=1024,pad=3072,bins=2049;
  const size_t count=(pad+valid+hop-1)/hop;
  std::vector<std::complex<float>> spec(2*count*bins);
  Buffer mag(2*512*1024);
  team.run([&](unsigned lane){
   Buffer frame(fft);
   for(size_t t=2*count*lane/4;t<2*count*(lane+1)/4;++t){
    check(stop,ctx);
    const size_t ch=t/count,f=t%count;
    for(size_t j=0;j<fft;++j){
     size_t i=f*hop+j;
     frame[j]=i>=pad && i<pad+valid?input[ch*length+i-pad]*hann[j]:0;
    }
    auto spectrum=spec.data()+t*bins;
    transforms[lane].fwd(spectrum,frame.data(),fft);
    for(size_t k=0;k<1024;++k)mag[(ch*512+f)*1024+k]=std::abs(spectrum[k]);
   }
  });
  Buffer().swap(input); /* DEVIATION 3: the caller does not read it again (it belongs to each window). */
  /* DEVIATION 2 of 3: in 0.5.1, team.run([&](unsigned stem){ ... }); the four networks at once. */
  auto infer=[&](unsigned stem){
   check(stop,ctx);
   std::array<int64_t,4> dims{2,1,512,1024};
   auto x=Ort::Value::CreateTensor<float>(ram,mag.data(),mag.size(),dims.data(),dims.size());
   const char *in="x",*name="y";
   auto& plane=estimates[stem];
   plane.resize(mag.size());
   auto y=Ort::Value::CreateTensor<float>(ram,plane.data(),plane.size(),dims.data(),dims.size());
   nets[stem].Run(run,&in,&x,1,&name,&y,1);
  }; /* DEVIATION 2: in 0.5.1, }); */
  for(unsigned stem=0;stem<4;++stem)infer(stem);
  team.run([&](unsigned lane){
   for(size_t t=2*count*lane/4;t<2*count*(lane+1)/4;++t){
    check(stop,ctx);
    const size_t offset=((t/count)*512+t%count)*1024;
    for(size_t k=offset;k<offset+1024;++k){
     float total=1e-10f;
     for(auto& v:estimates){float& a=v[k];a*=a;total+=a;}
     for(auto& v:estimates)v[k]=(v[k]+2.5e-11f)/total;
    }
   }
  });
  // Overlap-add in original frame order. Each worker owns a complete stem.
  for(auto& plane:out)plane.resize(2*valid); /* DEVIATION 3: in 0.5.1, on entering predict. */
  team.run([&](unsigned stem){
   Buffer frame(fft);
   std::vector<std::complex<float>> masked(bins);
   for(size_t ch=0;ch<2;++ch)for(size_t f=0;f<count;++f){
    check(stop,ctx);
    const auto *mask=estimates[stem].data()+(ch*512+f)*1024;
    float mean=0;for(size_t k=0;k<1024;++k)mean+=mask[k]/1024;
    auto spectrum=spec.data()+(ch*count+f)*bins;
    for(size_t k=0;k<bins;++k)masked[k]=spectrum[k]*(k<1024?mask[k]:mean);
    transforms[stem].inv(frame.data(),masked.data(),fft);
    for(size_t j=0;j<fft;++j){
     size_t i=f*hop+j;
     if(i>=pad && i<pad+valid)out[stem][2*(i-pad)+ch]+=frame[j]*hann[j];
    }
   }
   for(size_t i=0;i<valid;++i){
    float gain=phase_gain[i%hop];
    out[stem][2*i]/=gain;out[stem][2*i+1]/=gain;
   }
  });
  return out;
 }
};

void separate(Network& net,RcuStems010& result,const float *pcm,const char *cache,
              RcuStemCancel010 stop,RcuStemProgress010 progress,void *ctx){
 const size_t frames=result.frames, total=(frames*44100ull+result.rate-1)/result.rate;
 const size_t length=Network::length,overlap=length/4,hop=length-overlap;
 std::vector<StemPhaseCache030> inputs(4,StemPhaseCache030(result.rate==48000?147:0));
 std::vector<StemPhaseCache030> outputs(4,StemPhaseCache030(result.rate==48000?160:0));
 std::atomic<bool> done{false};
 std::thread watcher([&]{while(!done.load()){if(stop && stop(ctx)){try{net.run.SetTerminate();}catch(...){}break;}usleep(16000);}});
 struct Join{std::atomic<bool>& done;std::thread& t;~Join(){done.store(true);t.join();}} join{done,watcher};
 Planes tail;
 for(size_t first=0;first<total;first+=hop){
  check(stop,ctx);
  const size_t valid=std::min(length,total-first);
  bool last=first+valid==total;
  Buffer x(2*length);
  net.ranges(valid,[&](unsigned lane,size_t a,size_t b){
   if(result.rate==44100){
    for(size_t i=a;i<b;++i)for(unsigned c=0;c<2;++c)x[c*length+i]=pcm[2*(first+i)+c];
   }else for(size_t i=a;i<b;++i){
    const size_t idx=first+i;
    auto kernel=inputs[lane].get(idx*(double)result.rate/44100,frames,idx);
    for(unsigned c=0;c<2;++c)x[c*length+i]=kernel.sample([&](size_t k){return pcm[2*k+c];});
   }
  });
  auto y=net.predict(x,valid,stop,ctx);
  if(first)for(unsigned s=0;s<4;s++)for(size_t i=0;i<std::min(overlap,valid);i++){
   float a=float(i+1)/(overlap+1);
   for(unsigned c=0;c<2;c++)y[s][2*i+c]=tail[s][2*i+c]*(1-a)+y[s][2*i+c]*a;
  }
  if(!last)for(unsigned s=0;s<4;s++)tail[s].assign(y[s].begin()+2*hop,y[s].end());
  const size_t end=last?frames:((first+hop)*(uint64_t)result.rate+44099)/44100;
  for(size_t f=(first*(uint64_t)result.rate+44099)/44100;f<end;){
   check(stop,ctx);
   unsigned n=std::min<size_t>(chunk7,end-f);
   float *block=cache?result.data.acquire(stop,ctx):nullptr;
   net.ranges(n,[&](unsigned lane,size_t a,size_t b){
    for(size_t j=a;j<b;++j){
     const double pos=(f+j)*44100.0/result.rate-first;
     const auto kernel=result.rate==44100 ? StemKernelView030{outputs[lane].direct,0} :
                                           outputs[lane].get(pos,valid,f+j);
    for(unsigned s=0;s<4;s++)for(unsigned c=0;c<2;c++){
     float v=result.rate==44100?y[s][2*(f+j-first)+c]:kernel.sample([&](size_t k){return y[s][2*k+c];});
     if(!std::isfinite(v))throw std::runtime_error("nonfinite stem");
     if(block)block[2*(s*chunk7+j)+c]=v;
     else result.data[2*(s*frames+f+j)+c]=v;
    }
   }
   });
   if(cache)result.data.offer(f,n);
   f+=n;
  }
  rc2_block_done();
  if(progress)progress(ctx,float(end)/frames);
  if(last)break;
 }
}
}


extern "C" RcuStems010 *rcu_stems027_separate_cached(const float *pcm,size_t n,unsigned hz,
 const char *model,const char *cache,unsigned long long id,RcuStemCancel010 stop,
 RcuStemProgress010 progress,void *ctx,int *status){
 int local=-1;if(!status)status=&local;
 *status=-1;
 if(!pcm || !n || n>16000000 || hz<8000 || hz>192000 || !model)return nullptr;
 if(busy.test_and_set()){*status=-5;return nullptr;}
 struct Release{~Release(){busy.clear();}} release;
 try{
  for(size_t i=0;i<2*n;i++){if(!(i%65536))check(stop,ctx);if(!std::isfinite(pcm[i]))return nullptr;}
  static Runtime runtime;
  Network network(model,stop,ctx);
  auto result=std::make_unique<RcuStems010>(n,hz,!cache);
  if(cache)result->data.create_stream(cache);
  rc2_engine_begin();separate(network,*result,pcm,cache,stop,progress,ctx);rc2_engine_end();
  if(cache){result->data.finish_stream(stop,ctx);publish027(*result,cache,id,stop,ctx);}
  *status=0;return result.release();
 }catch(const Cancelled&){*status=-4;}
 catch(const StemCacheError027&){*status=-6;}
 catch(const std::bad_alloc&){*status=-2;}
 catch(const std::exception& e){*status=stop && stop(ctx)?-4:-3;fprintf(stderr,"FINAL separator: %s\n",e.what());}
 return nullptr;
}
extern "C" RcuStems010 *rcu_stems010_separate(const float *pcm,size_t n,unsigned hz,
 const char *model,RcuStemCancel010 stop,RcuStemProgress010 progress,void *ctx,int *status){
 return rcu_stems027_separate_cached(pcm,n,hz,model,nullptr,0,stop,progress,ctx,status);
}
