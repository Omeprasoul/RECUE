#ifndef RCU_MUSICAL_KEY_V2_H
#define RCU_MUSICAL_KEY_V2_H
#include "musical_key.h"
/* Independent revised frontend; existing result ABI and conservative gates.
 * Call only during sample analysis, outside the audio callback. PCM/result must
 * be disjoint; alias/overflow errors return without writing either region. */
int rcu_musical_key_v2(const float *stereo,size_t frames,unsigned rate,RcuMusicalKey *result);
#endif
