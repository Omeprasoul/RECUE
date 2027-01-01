// Exact phase matches reuse PRE 029 weights only within an unclamped interval.
#include "stems029_resample.hpp"
struct StemPhase030 {
    double fraction = -1;
    long base = 0;
    StemTaps029 kernel{0,0};
};
struct StemKernelView030 {
    const StemTaps029 &kernel;
    long shift;
    template<class Read> float sample(Read read) const {
        return kernel.sample([&](size_t i){ return read((size_t)((long)i+shift)); });
    }
};
struct StemPhaseCache030 {
    std::vector<StemPhase030> slot;
    StemTaps029 direct{0,0};
    size_t hits=0, builds=0;
    explicit StemPhaseCache030(unsigned slots):slot(slots){}
    StemKernelView030 get(double pos,size_t frames,size_t absolute) {
        const long base=(long)floor(pos);
        if(slot.empty() || base<16 || base+16>=(long)frames){
            ++builds;
            direct=StemTaps029(pos,frames);
            return {direct,0};
        }
        auto &entry=slot[absolute%slot.size()];
        const double fraction=pos-base;
        if(entry.fraction!=fraction){
            ++builds;
            entry.kernel=StemTaps029(pos,frames);
            entry.fraction=fraction;
            entry.base=base;
        } else ++hits;
        return {entry.kernel,base-entry.base};
    }
};
