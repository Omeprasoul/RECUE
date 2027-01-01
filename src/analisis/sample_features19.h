#ifndef RECUE_SAMPLE_FEATURES19_H
#define RECUE_SAMPLE_FEATURES19_H
#include <stddef.h>
#include <stdint.h>
#include "interest013.h"
#include "tempo_pulse18.h"

#ifdef RC_ALPHA20
enum { RC19_FAMILIES=4, RC19_POOL=16, RC20_PASSAGES=8 };
#else
enum { RC19_FAMILIES=4, RC19_POOL=48 };
#endif
typedef struct { uint32_t frame; float strength; } Rf19Hit;
typedef struct { unsigned count; Rf19Hit hits[RC19_POOL]; } Rf19Family;
typedef struct {
#ifdef RC_ALPHA20
    Rf19Family region[RC20_PASSAGES][RC19_FAMILIES];
    unsigned passages;
    uint32_t last;
#else
    Rf19Family family[RC19_FAMILIES];
#endif
    unsigned ready, round;
} Rf19Choices;

/* Original interleaved stereo PCM, worker only. Publish the bank on success. */
int rc19_analyze(const float *pcm,size_t frames,unsigned rate,Rf19Choices *bank,
                 double *tempo,int *approx,RcuBpm017State *state,RcuTempoStop18 stop,void *context);
unsigned rc19_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16]);
#ifdef RC_ALPHA23
#ifdef RC_RC1
unsigned rc_mode_shuffle(const Rf19Choices *,const RcuInterest013 *,uint64_t,unsigned,unsigned,size_t[16],const size_t[16],unsigned,unsigned);
#endif
unsigned rc23_shuffle(const Rf19Choices *bank,const RcuInterest013 *attacks,uint64_t identity,
                      unsigned round,unsigned rate,size_t starts[16],const size_t favorites[16],unsigned kept);
#endif
#endif
