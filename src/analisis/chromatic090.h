#ifndef RCU_CHROMATIC090_H
#define RCU_CHROMATIC090_H
#include "waveform.h"
typedef struct RcuChroma090 RcuChroma090;
 
unsigned rcu_chroma090_class(const RcuWavePeak *peak);
unsigned rcu_chroma090_glyph(float amplitude,unsigned colour);
uint32_t rcu_chroma090_rgb(unsigned colour);
unsigned rcu_chroma090_index(uint32_t identity);
RcuChroma090 *rcu_chroma090_create(const RcuWaveform *wave);
void rcu_chroma090_destroy(RcuChroma090 *cache);
/* Constant-time immutable lookup; permitted during cue creation in render. */
uint32_t rcu_chroma090_at(const RcuChroma090 *cache,size_t frame);
size_t rcu_chroma090_bytes(const RcuChroma090 *cache);
#ifdef RC_CONGA8
size_t rcu_visual_parts8(const RcuWaveform*,const RcuChroma090*,const RcuWavePeak**,const unsigned char**);
int rcu_visual_restore8(const float*,size_t,unsigned,const void*,size_t,RcuWaveform**,RcuChroma090**);
#endif
#endif
