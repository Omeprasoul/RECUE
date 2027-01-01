/* Offline-only. Capture the actual lists used by the scheduling decision. */
struct CpuList032 {
    char text[256]{};
    int error=0;
    explicit CpuList032(const char *path){
        FILE *file=fopen(path,"r");
        if(!file){error=errno;return;}
        if(!fgets(text,sizeof(text),file) && ferror(file))error=errno?errno:EIO;
        fclose(file);
        text[strcspn(text,"\r\n")]=0;
    }
    bool contains(int cpu) const {
        const char *p=text, *end=p+strlen(p);
        while(p<end){
            int a,b;
            auto first=std::from_chars(p,end,a);
            if(first.ec!=std::errc{})break;
            p=first.ptr;b=a;
            if(p<end && *p=='-'){
                auto last=std::from_chars(p+1,end,b);
                if(last.ec!=std::errc{})break;
                p=last.ptr;
            }
            if(cpu>=a && cpu<=b)return true;
            if(p==end || *p!=',')break;
            ++p;
        }
        return false;
    }
};
