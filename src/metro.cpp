// Meter reading with the Beat This (small0) model. Re-detect BPM uses it
// when the acoustic pulse of the recording is not periodic.
//
// Ported from the RE:CUE 0.5.1 sources (the meter reading and the model
// loading) with their arithmetic as is. ONNX Runtime and the models
// are looked up next to the library: ../Runtime/<architecture>/ and ../Models/.
// Runs in a worker, never on the audio thread.
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
extern "C" {
#include "analisis/blocks_tempo.h"
#include "analisis/sha040.h"
}

#if defined(__arm__)
#define ARQUITECTURA "arm32"
#elif defined(__aarch64__)
#define ARQUITECTURA "arm64"
#else
#define ARQUITECTURA "nativo"
#endif

namespace {
typedef int (*Parar)(void *);
struct Cancelled{};
void check(Parar cancel,void *ctx){if(cancel && cancel(ctx))throw Cancelled{};}

struct Runtime {
 void *handle=nullptr;
 Runtime(){
  Dl_info info{};
  if(!dladdr((void*)&blocks_meter,&info))throw std::runtime_error("plugin location");
  std::string file(info.dli_fname);
  file=file.substr(0,file.find_last_of('/'))+"/../Runtime/" ARQUITECTURA "/libonnxruntime.so";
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
                  const char *digest,Parar stop,void *ctx){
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

void blocks_runtime(){static Runtime runtime;}

std::vector<int> beat_peaks(const Ort::Value& logits,size_t n,size_t border){
 const float *x=logits.GetTensorData<float>()+border;
 std::vector<int> peaks;
 for(size_t i=3;i+3<n;i++){
  if(!(x[i]>0) || x[i]!=*std::max_element(x+i-3,x+i+4))continue;
  if(peaks.empty() || (int)i-peaks.back()>1)peaks.push_back((int)i);
 }
 return peaks;
}

struct MeterReading {double bpm=0;unsigned compound=0,bars=0;};
MeterReading meter_section(Ort::Session& frontend,Ort::Session& tracker,Ort::MemoryInfo& memory,
                           const float *pcm,unsigned start,unsigned length,unsigned rate){
 size_t n=(uint64_t)length*22050/rate;
 std::vector<float> audio(n);
 double left=0,right=0,mono=0;
 for(unsigned j=0;j<length;j+=8){
  const float *pair=pcm+2*(size_t)(start+j);
  left+=pair[0]*pair[0];right+=pair[1]*pair[1];mono+=.25*(pair[0]+pair[1])*(pair[0]+pair[1]);
 }
 const bool cancel=mono<.01*(left+right);
 for(size_t j=0;j<n;j++){
  double source=(double)j*rate/22050;
  size_t first=(size_t)source,last=std::min(first+1,(size_t)length-1);
  const float *a=pcm+2*(start+first),*b=pcm+2*(start+last);
  float l=a[0]+(source-first)*(b[0]-a[0]),r=a[1]+(source-first)*(b[1]-a[1]);
  audio[j]=cancel?(left>=right?l:r):.5f*(l+r);
 }
 int64_t shape[]={1,(int64_t)n};
 auto input=Ort::Value::CreateTensor<float>(memory,audio.data(),n,shape,2);
 const char *wave="audio",*mel="mel",*outputs[]={"beat_logits","downbeat_logits"};
 auto features=frontend.Run(Ort::RunOptions{nullptr},&wave,&input,1,&mel,1);
 size_t rows=features[0].GetTensorTypeAndShapeInfo().GetElementCount()/128;
 const auto *data=features[0].GetTensorData<float>();
 constexpr size_t border=6;
 std::vector<float> padded((rows+2*border)*128);
 std::copy(data,data+rows*128,padded.begin()+border*128);
 int64_t dims[]={1,(int64_t)(rows+2*border),128};
 auto framed=Ort::Value::CreateTensor<float>(memory,padded.data(),padded.size(),dims,3);
 auto logits=tracker.Run(Ort::RunOptions{nullptr},&mel,&framed,1,outputs,2);
 auto beats=beat_peaks(logits[0],rows,border),down=beat_peaks(logits[1],rows,border);
 MeterReading result;
 if(beats.size()<6 || down.size()<2)return result;
 std::vector<int> intervals;
 for(size_t j=2;j<beats.size();j++)intervals.push_back(beats[j]-beats[j-2]);
 std::sort(intervals.begin(),intervals.end());
 double period=.5*(intervals[intervals.size()/2]+intervals[(intervals.size()-1)/2]);
 unsigned regular=0;for(int d:intervals)regular+=fabs(d-period)<period*.18;
 if(regular*2<intervals.size())return result;
 result.bpm=6000./period;
 int last=-1;
 for(int bar:down){
  auto closest=std::min_element(beats.begin(),beats.end(),[bar](int a,int b){return abs(a-bar)<abs(b-bar);});
  if(abs(*closest-bar)>4)continue;
  int index=(int)(closest-beats.begin());
  if(last>=0 && index>last){result.bars++;result.compound+=index-last==6;}
  last=index;
 }
 return result;
}
}

// Returns the tempo the model backs, `acoustic` if it confirms it, or 0 if
// there is no agreement, it was interrupted or the model could not be read.
extern "C" double blocks_meter(const float *pcm,unsigned frames,unsigned rate,double acoustic,const BlocksTempoEvidence *evidence,
                                int (*stop)(void *),void *ctx){
 if(!(acoustic>0) || !rate || frames/rate<8)return 0;
 try{
  blocks_runtime();
  Dl_info info{};if(!dladdr((void*)&blocks_meter,&info))return 0;
  std::string folder(info.dli_fname);folder=folder.substr(0,folder.find_last_of('/'))+"/../Models/";
  Ort::Env env(ORT_LOGGING_LEVEL_ERROR,"Blocks tempo");
  Ort::SessionOptions opts;opts.SetIntraOpNumThreads(2);opts.SetInterOpNumThreads(1);
  auto frontend=load(env,opts,folder+"logmel.onnx","f5afa499f5a42b05ea89a214561170cd4b76f92d67d3227f7c9833e8d79bbb43",stop,ctx);
  auto model=load(env,opts,folder+"beat_this_small0.onnx","53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a",stop,ctx);
  auto memory=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
  std::vector<double> readings;
  unsigned length=std::min(frames,16u*rate),previous=frames;
  for(double fraction:{.2,.5,.8}){
   check(stop,ctx);
   unsigned start=(unsigned)std::clamp(fraction*frames-length*.5,0.,(double)(frames-length));
   if(start==previous)continue;
   previous=start;
   auto section=meter_section(frontend,model,memory,pcm,start,length,rate);
   if(section.bpm<35 || section.bpm>240)continue;
   if(section.bars>=2 && section.compound*2>section.bars && fabs(log(section.bpm/(3*acoustic)))<.10)
    section.bpm/=3;
   readings.push_back(section.bpm);
   if(readings.size()==2 && fabs(log(readings[0]/acoustic))<.075 &&
      fabs(log(readings[1]/acoustic))<.075 && fabs(log(readings[0]/readings[1]))<.09)
    return acoustic;
  }
  size_t required=frames<=length?1:2;
  std::vector<double> best;
  for(double center:readings){
   std::vector<double> cluster;
   for(double bpm:readings)if(fabs(log(bpm/center))<.09)cluster.push_back(bpm);
   if(cluster.size()>best.size())best=std::move(cluster);
  }
  if(best.size()<required)return 0;
  std::sort(best.begin(),best.end());
  double beat=.5*(best[best.size()/2]+best[(best.size()-1)/2]);
  if(fabs(log(beat/acoustic))<.09)return acoustic;
  const double peak=*std::max_element(evidence->score,evidence->score+BLOCKS_TEMPO_BINS);
  double support=0,tempo=0;
  for(int i=1;i<BLOCKS_TEMPO_BINS-1;i++){
   double bpm=35.+.25*i,score=evidence->score[i];
   if(fabs(log(bpm/beat))>.09 || score<.25*peak || score<=support ||
      score<evidence->score[i-1] || score<evidence->score[i+1])continue;
   tempo=bpm;support=score;
  }
  return tempo;
 }catch(const Cancelled&){return 0;}
 catch(const std::exception&){return 0;}     // without the model or without ONNX Runtime there is no reading
}
