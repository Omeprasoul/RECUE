#ifndef RCU_WAVEFORM_H
#define RCU_WAVEFORM_H
#include <stddef.h>
#include <stdint.h>
 

typedef struct RcuWaveform RcuWaveform;
#ifdef RC_CONGA8
#include "pcm_regions8.h"
RcuWaveform *rcu_wave_create_regions(RcuReadFrames8,void*,size_t,unsigned);
#endif
typedef struct RcuWavePeak {
    float minimum,maximum;
    double energy[3],square;
} RcuWavePeak;
RcuWaveform *rcu_wave_create(const float *stereo,size_t frames,unsigned rate);
void rcu_wave_destroy(RcuWaveform *wave);
size_t rcu_wave_bytes(const RcuWaveform *wave);
size_t rcu_wave_stride(const RcuWaveform *wave);
/* Half-open frame range; exact min/max and sum of stereo mean squares.
 * Spectral energy at partial leaf edges is fractionally weighted: documented
 * temporal smoothing, not an exact per-frame spectral measurement. */
int rcu_wave_query(const RcuWaveform *wave,size_t begin,size_t end,RcuWavePeak *peak);
#ifdef RC_CONGA13
/* One render worker, one immutable source, one viewport. */
typedef struct RcuWaveWindow13 {
    size_t first,count;
    float pcm[512*2];
} RcuWaveWindow13;
int rcu_wave_query_window13(const RcuWaveform*,size_t,size_t,RcuWavePeak*,RcuWaveWindow13*);
#ifdef RC_ALPHA17
/* Display only. The caller consumes extrema and band energies, never RMS. */
int rcu_wave_display17(const RcuWaveform*,size_t,size_t,RcuWavePeak*);
#endif
#endif
unsigned rcu_wave_color(const RcuWavePeak *peak);
unsigned rcu_wave_glyph(float amplitude,unsigned color);
float rcu_wave_atlas_value(unsigned code,unsigned frames);
int rcu_wave_column(double source_frame,double begin,double span,unsigned columns,unsigned *column);
void rcu_wave_window(size_t frames,unsigned zoom,double pan,double *begin,double *span);
/* Explicit independent source of cue/pad identity colors. No automatic spectral
 * or key assignment. All16 remain provisional neutral in this development. */
typedef struct RcuCueColor {uint32_t rgb;unsigned available;} RcuCueColor;
RcuCueColor rcu_wave_cue_color(unsigned pad);
#endif
