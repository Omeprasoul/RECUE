#ifndef PCM_REGIONS8_H
#define PCM_REGIONS8_H
#include <stddef.h>
/* Offline source. Absolute stereo frame coordinates, exactly count frames. */
typedef int (*RcuReadFrames8)(void *owner,size_t first,size_t count,float *stereo);
typedef int (*RcuWriteFrames8)(void *owner,size_t first,size_t count,const float *stereo);
#endif
