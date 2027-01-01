// One offline coordinator plus up to three helpers, shared across all windows.
#include <charconv>
#include <condition_variable>
#include <functional>
#include <sched.h>
#include "cpu_list.inc"

class SpleeterWorkers {
    std::array<int,4> cpus{-1,-1,-1,-1};
    cpu_set_t inherited{};
    bool restore=false, closing=false;
    std::vector<std::thread> helpers;
    std::mutex mutex;
    std::condition_variable start, finished;
    using Task=std::function<void(unsigned)>;
    const Task *task=nullptr;
    std::array<std::exception_ptr,4> failures{};
    unsigned generation=0, pending=0;

    bool pin(unsigned lane) const {
        if(cpus[lane]<0)return false;
        cpu_set_t mask;
        CPU_ZERO(&mask);CPU_SET(cpus[lane],&mask);
        return sched_setaffinity(0,sizeof(mask),&mask)==0;
    }
    void execute(unsigned lane) noexcept {
        for(unsigned i=lane;i<4;i+=helpers.size()+1){
            try { (*task)(i); }
            catch(...) { failures[lane]=std::current_exception();break; }
        }
    }
    void worker(unsigned lane){
        pin(lane);
        unsigned seen=0;
        std::unique_lock<std::mutex> lock(mutex);
        for(;;){
            start.wait(lock,[&]{return closing || generation!=seen;});
            if(closing)return;
            seen=generation;
            lock.unlock();execute(lane);lock.lock();
            if(--pending==0)finished.notify_one();
        }
    }
public:
    int cpu_for_lane(unsigned lane) const {return cpus.at(lane);}
    SpleeterWorkers(){
        if(sched_getscheduler(0)==SCHED_OTHER && !sched_getaffinity(0,sizeof(inherited),&inherited)){
            unsigned n=0;
            for(int cpu=0;cpu<CPU_SETSIZE && n<4;++cpu)
                if(CPU_ISSET(cpu,&inherited))cpus[n++]=cpu;
#if defined(__arm__) || defined(__aarch64__)
            if(n==1 && cpus[0]==0){
                CpuList032 online("/sys/devices/system/cpu/online"),quiet("/sys/devices/system/cpu/nohz_full");
                if(!online.error && (!quiet.error || quiet.error==ENOENT)){
                    for(int i=1;i<4;++i)if(online.contains(i) && !quiet.contains(i))cpus[n++]=i;
                }
            }
#endif
        }
        helpers.reserve(3);
        try {
            for(unsigned lane=1;lane<4;++lane)helpers.emplace_back(&SpleeterWorkers::worker,this,lane);
        } catch(const std::system_error&){ /* The remaining lanes cover all four tasks. */ }
        restore=pin(0);
    }
    ~SpleeterWorkers(){
        {std::lock_guard<std::mutex> lock(mutex);closing=true;}
        start.notify_all();
        for(auto& thread:helpers)thread.join();
        if(restore)sched_setaffinity(0,sizeof(inherited),&inherited);
    }
    void run(const Task& work){
        {
            std::lock_guard<std::mutex> lock(mutex);
            failures={};task=&work;pending=helpers.size();++generation;
        }
        start.notify_all();execute(0);
        std::unique_lock<std::mutex> lock(mutex);
        finished.wait(lock,[&]{return pending==0;});
        task=nullptr;
        for(auto& failure:failures)if(failure)std::rethrow_exception(failure);
    }
};
