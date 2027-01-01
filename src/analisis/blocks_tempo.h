#ifndef BLOCKS_TEMPO_H
#define BLOCKS_TEMPO_H
enum { BLOCKS_TEMPO_BINS=681 };
typedef struct { double score[BLOCKS_TEMPO_BINS]; int periodic; } BlocksTempoEvidence;
#ifdef __cplusplus
extern "C" {
#endif
double blocks_pulse(const float*,unsigned,unsigned,int (*)(void*),void*,BlocksTempoEvidence*);
double blocks_meter(const float*,unsigned,unsigned,double,const BlocksTempoEvidence*,int (*)(void*),void*);
#ifdef __cplusplus
}
#endif
#endif
