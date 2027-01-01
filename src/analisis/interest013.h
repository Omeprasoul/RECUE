#ifndef RCU_INTEREST013_H
#define RCU_INTEREST013_H
#include "waveform.h"
#define RCU_INTEREST013_MAX 16
 

typedef struct RcuInterest013 {unsigned count;size_t frame[16];float strength[16];} RcuInterest013;
int rcu_interest013(const RcuWaveform*,size_t frames,unsigned rate,RcuInterest013*);
#endif
