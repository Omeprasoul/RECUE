// The cache belongs to the immutable separated sample. Gain generations share
// these pages. Waveform scans and sequential warp reads bypass this cache.
struct PlanePage {
    size_t first=SIZE_MAX,count=0;
    std::vector<float> planes[4];
    uint64_t use=0;
};
mutable std::mutex plane_mutex;
mutable std::vector<PlanePage> plane_pages;
mutable uint64_t plane_clock=0;
mutable bool bypass_planes=false;
public:
void trim_planes(bool low) const{
    std::lock_guard<std::mutex> guard(plane_mutex);
    bypass_planes=low;
    if(low && !plane_pages.empty())std::vector<PlanePage>().swap(plane_pages);
}
size_t plane_bytes() const{
    std::lock_guard<std::mutex> guard(plane_mutex);
    size_t bytes=0;
    for(const auto &page:plane_pages)for(const auto &plane:page.planes)bytes+=plane.capacity()*sizeof(float);
    return bytes;
}
void mix_window(const float *gain,size_t first,size_t n,float *out) const{
    if(!n || n>16385 || first>frames || n>frames-first)throw StemCacheError027();
    std::lock_guard<std::mutex> guard(plane_mutex);
    if(bypass_planes){
        float part[4096*2];
        std::fill_n(out,2*n,0.f);
        for(unsigned s=0;s<4;++s)if(gain[s]){
            for(size_t j=0;j<n;j+=4096){
                size_t count=std::min<size_t>(4096,n-j);
                read(s,first+j,count,part);
                for(size_t k=0;k<2*count;++k)out[2*j+k]+=part[k]*gain[s];
            }
        }
        return;
    }
    if(plane_pages.empty())plane_pages.resize(rc7_pressure(frames*8)?17:34);
    PlanePage *page=&plane_pages.front();
    for(auto &item:plane_pages){
        if(item.first==first && item.count==n){page=&item;break;}
        if(item.use<page->use)page=&item;
    }
    if(page->first!=first || page->count!=n){
        page->first=first;page->count=n;
        for(auto &plane:page->planes)plane.clear();
    }
    page->use=++plane_clock;
    std::fill_n(out,2*n,0.f);
    for(unsigned stem=0;stem<4;++stem){
        if(!gain[stem])continue;
        auto &plane=page->planes[stem];
        if(plane.empty()){
            plane.resize(2*n);
            try{read(stem,first,n,plane.data());}catch(...){plane.clear();throw;}
        }
        for(size_t j=0;j<2*n;++j)out[j]+=plane[j]*gain[stem];
    }
}
private:
