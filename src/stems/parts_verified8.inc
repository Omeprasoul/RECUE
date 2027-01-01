// Four index receipts shared by instances in this process. A duplicated file
// descriptor pins inode identity against reuse. PCM never enters the receipt.
struct IndexReceipt {
    int fd=-1;
    struct stat identity{};
    uint64_t digest=0;
    unsigned rate=0;
    size_t frames=0;
    bool blocked=false;
    std::vector<Block> blocks;
    ~IndexReceipt(){if(fd>=0)close(fd);}
};
static bool same_revision(const struct stat &a,const struct stat &b){
    return a.st_dev==b.st_dev && a.st_ino==b.st_ino && a.st_size==b.st_size &&
        a.st_mtim.tv_sec==b.st_mtim.tv_sec && a.st_mtim.tv_nsec==b.st_mtim.tv_nsec &&
        a.st_ctim.tv_sec==b.st_ctim.tv_sec && a.st_ctim.tv_nsec==b.st_ctim.tv_nsec;
}
static std::mutex &receipt_mutex(){static std::mutex lock;return lock;}
static IndexReceipt *receipts(){static IndexReceipt entries[4];return entries;}
public:
static void release_receipt(const struct stat &st){
    std::lock_guard<std::mutex> guard(receipt_mutex());
    for(unsigned i=0;i<4;i++){
        auto &entry=receipts()[i];
        if(entry.fd>=0 && entry.identity.st_dev==st.st_dev && entry.identity.st_ino==st.st_ino){
            close(entry.fd);entry.fd=-1;entry.blocks.clear();
        }
    }
}
private:
bool verified_index(const struct stat &st,uint64_t digest,unsigned rate,bool blocked,bool remember){
    static unsigned cursor=0;
    std::lock_guard<std::mutex> guard(receipt_mutex());
    auto entries=receipts();
    for(unsigned i=0;i<4;i++){
        auto &entry=entries[i];
        if(entry.fd<0 || !same_revision(entry.identity,st) || entry.digest!=digest ||
           entry.rate!=rate || entry.frames!=frames || entry.blocked!=blocked)continue;
        if(!remember)index=entry.blocks;
        return true;
    }
    if(!remember)return false;
    auto &entry=entries[cursor++%4];
    if(entry.fd>=0)close(entry.fd);
    entry.fd=-1;
    entry.blocks=index;
    entry.identity=st;entry.digest=digest;entry.rate=rate;entry.frames=frames;entry.blocked=blocked;
    entry.fd=syscall(SYS_fcntl,fd,F_DUPFD_CLOEXEC,0);
    return entry.fd>=0;
}
