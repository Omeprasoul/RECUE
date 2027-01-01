#ifndef RCU_MUSICAL_KEY_H
#define RCU_MUSICAL_KEY_H
#include <stddef.h>

 


typedef struct {
    int root, minor;
    float correlation, margin, tonal_fraction;
    unsigned frames;
    float chroma[12];
} RcuMusicalKey;
int rcu_musical_key(const float *stereo, size_t frames, unsigned rate, RcuMusicalKey *result);
const char *rcu_musical_key_name(int root, int minor);
#endif
