#ifndef RECUE_TEMPO_PULSE18_H
#define RECUE_TEMPO_PULSE18_H
#include <stddef.h>
#include "tempo_estado.h"
typedef struct {
    double bpm, score, previous_score;
    unsigned windows;
} RcuPulse18;
/* Offline stereo PCM. A zero estimate means insufficient rhythmic evidence. */
typedef int (*RcuTempoStop18)(void *);
int rcu_pulse18(const float *pcm,size_t frames,unsigned rate,double previous,RcuPulse18 *result,
                RcuTempoStop18 stop,void *context);
int rcu_review_tempo18(const float *pcm,size_t frames,unsigned rate,double *bpm,
                       int *approximate,RcuBpm017State *state,RcuTempoStop18 stop,void *context);
#endif
