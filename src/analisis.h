/* Analysis of the recording: BPM, key, waveform, onsets and cut candidates.
 *
 * The algorithms are those of RE:CUE 0.5.1, ported as they are (src/analisis/).
 * Here they are only chained in the order of RE:CUE 0.5.1 and the result is saved.
 * It runs on a worker, never on the audio thread. */
#ifndef RECUE_ANALISIS_H
#define RECUE_ANALISIS_H
#include "analisis/marcas.h"
#include "analisis/chromatic090.h"
#include "analisis/musical_key_display.h"
#include "analisis/musical_key_v2.h"
#include "analisis/sample_features19.h"
#include <stddef.h>
#include <stdint.h>

typedef struct Analisis {
    uint64_t identidad;         /* fingerprint of the PCM: names the record and seeds the fallback of the draw */
    double bpm;                 /* source tempo; 0 if there is no beat */
    int32_t bpm_estado;         /* how it came out (RcuBpm017State) */
    int32_t bpm_aproximado;
    RcuMusicalKey tonalidad;
    int hay_ataques;
    RcuInterest013 ataques;     /* up to 16, with their strength */
    Rf19Choices candidatos;     /* what AUTODETECT can choose from, and its round number */
    RcuWaveform *onda;
    RcuChroma090 *croma;
} Analisis;

typedef int (*AnalisisParar)(void *);
/* How far the analysis of a load has got: 0 the tempo, 1 the key, 2 the waveform. */
typedef void (*AnalisisEtapa)(void *, int);

/* Analyses a recording that has just been read. With `ataques`, it also looks for the onsets
 * (normal load; they are not needed when restoring a project). Returns 0 if
 * it finished and -1 if `parar` interrupted it. */
int analisis_de_carga(const float *pcm, size_t frames, unsigned rate, int ataques, Analisis *a,
                      AnalisisParar parar, AnalisisEtapa etapa, void *contexto);
/* Deals out cuts: a new round among the candidates of the criterion `modo`
 * (DETECCION_*), respecting the `conservados` (frames of the starred pads).
 * Leaves in `mascara` which `puntos` are valid (there may be none) and returns 0;
 * returns -1 if there was no round: it was interrupted or memory ran out. */
int analisis_sortea(Analisis *a, const float *pcm, size_t frames, unsigned rate, unsigned modo,
                    const size_t conservados[16], unsigned n_conservados, size_t puntos[16], unsigned *mascara,
                    AnalisisParar parar, void *contexto);
const char *analisis_tonalidad(const Analisis *a);
void analisis_suelta(Analisis *a);

#endif
