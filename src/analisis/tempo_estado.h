#ifndef RECUE_TEMPO_ESTADO_H
#define RECUE_TEMPO_ESTADO_H
/* How the load tempo came out. The values are those of RE:CUE 0.5.1 and go into the saved analysis.
 * Without the beat tracker (removed by design) only RCU_BPM017_NO_PATH and
 * RCU_BPM017_REGIONAL occur; the rest are kept so as not to change the value of those two. */
typedef enum {
    RCU_BPM017_NONE, RCU_BPM017_MAP, RCU_BPM017_MEDIAN,
    RCU_BPM017_GRID_REPAIR, RCU_BPM017_RESAMPLED,
    RCU_BPM017_NO_PATH, RCU_BPM017_BAD_EVENTS, RCU_BPM017_RESOURCES,
    RCU_BPM017_ANALYSIS_ERROR, RCU_BPM017_REGIONAL
} RcuBpm017State;
#endif
