// One ordered Lanczos-8 kernel per position, shared by all 2 or 8 channels.
struct StemTaps029 {
    size_t index[16];
    double weight[16], total = 0;
    unsigned count = 0;
    StemTaps029(double position, size_t frames) {
        if (!frames) return;
        const long base = (long)floor(position);
        for (int tap = -7; tap <= 8; ++tap) {
            const long at = base + tap;
            const double x = position - at;
            if (fabs(x) >= 8) continue;
            const double pi = 3.141592653589793;
            const double w = fabs(x)<1e-12 ? 1 : sin(pi*x)*sin(pi*x/8)/(pi*pi*x*x/8);
            index[count] = at < 0 ? 0 : std::min((size_t)at, frames-1);
            weight[count++] = w;
            total += w;
        }
    }
    template<class Read> float sample(Read read) const {
        double sum = 0;
        for (unsigned i=0; i<count; ++i) sum += weight[i]*read(index[i]);
        return total ? (float)(sum/total) : 0;
    }
};
