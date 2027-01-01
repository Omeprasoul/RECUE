/* The loaded recording: interleaved stereo floating-point PCM. */
#ifndef RECUE_MUESTRA_H
#define RECUE_MUESTRA_H
#include <stddef.h>
#include <stdint.h>

struct Variantes;
struct Analisis;
struct RcuStems010;
struct RcuWaveform;

/* A prepared stems mix: the whole PCM of the recording with each part at its gain. */
typedef struct Mezcla {
    struct Mezcla *siguiente;   /* retired: waiting until nobody reads it */
    uint32_t serie;             /* different in every mix and never 0: whoever is playing knows from it that the mix changed */
    /* Its waveform, for drawing: NULL until the stems worker finishes it, with the mix already playing
     * (READY NO WAVE meanwhile, as in 0.5.1). It is set once and dies with the mix. */
    struct RcuWaveform *onda;
    float pcm[];
} Mezcla;

enum { REVISION_NADA, REVISION_EN_CURSO, REVISION_SIN_PULSO };

enum { MUESTRA_RUTA = 1024, MUESTRA_FICHERO = 7 };

typedef struct Muestra {
    unsigned frames, rate;
    size_t bytes;
    char ruta[MUESTRA_RUTA];    /* where it was read from: this is the path saved with the project */
    uint64_t epoca;             /* different on every load: a reused address does not fool the engine */
    uint32_t del_navegador;     /* opened from BROWSER (new material), not when restoring a project */
    double bpm;                 /* detected source tempo; 0 if unknown */
    struct Variantes *variantes;
    struct Analisis *analisis;  /* what the analysis extracted from it; the load leaves it here */
    uint32_t revision;          /* Re-detect BPM on this recording (REVISION_*) */
    uint32_t retenida;          /* exports that have it pinned: once retired, it is not freed until they release it */
    uint64_t fichero[MUESTRA_FICHERO];  /* the file it was read from, as it was then (exporta_fichero); zeros if unknown */
    /* Stems (stems.h). The parts and the gains belong to the stems worker; the mix is read by whoever is playing. */
    struct RcuStems010 *partes; /* the four separated parts, or NULL if it has not been separated */
    uint64_t partes_de;         /* the identity under which they were saved in the working folder */
    Mezcla *mezcla;             /* the mix that plays, or NULL: the loaded audio plays */
    Mezcla *mezclas_viejas;     /* retired ones that an export might have been reading */
    float ganancias[4];         /* those of the mix that plays; all four at 1 with no mix */
    struct Muestra *siguiente;  /* queue of retired ones, waiting for the worker to free them */
    float pcm[];
} Muestra;

/* The definitive PCM of the recording: what plays. It is the only place through which the engine, the variants
 * and the export reach the pads' audio, so what is exported comes from the same point as what is
 * heard. It is the stems mix if one is set and, if not, the loaded audio. (The analysis does not go through
 * here: it always looks at the loaded audio.) One read, with no waits or locks: fit for the audio thread. */
static inline const float *muestra_pcm(const Muestra *m)
{
    const Mezcla *mezcla = __atomic_load_n(&m->mezcla, __ATOMIC_ACQUIRE);
    return mezcla ? mezcla->pcm : m->pcm;
}

/* The same for whoever is playing, with the mix's serial (0 if the loaded audio plays). The engine reads it
 * once per block: a mix change never lands mid-block, and on seeing it the engine fades (motor.c). */
static inline const float *muestra_pcm_serie(const Muestra *m, uint32_t *serie)
{
    const Mezcla *mezcla = __atomic_load_n(&m->mezcla, __ATOMIC_ACQUIRE);
    *serie = mezcla ? mezcla->serie : 0;
    return mezcla ? mezcla->pcm : m->pcm;
}

/* What a long read asks and reports to whoever requested it. */
typedef struct {
    void *contexto;
    int (*parar)(void *contexto);
    /* MP3 only: phase 1, frames counted (total unknown); phase 2, frames decoded out of `total`. */
    void (*avance)(void *contexto, unsigned fase, unsigned frames, unsigned total);
} Carga;

/* Reads an audio file by its extension: WAV (16-, 24- or 32-bit PCM, or 32-bit float; mono or
 * stereo) or MP3. With `segundos`, only that much of the beginning (the browser preview).
 * Leaves the human-readable result in `motivo`. Returns NULL if it cannot. */
Muestra *muestra_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos, const Carga *aviso);
Muestra *wav_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos);
Muestra *mp3_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos, const Carga *aviso);
Muestra *muestra_reserva(unsigned frames, unsigned rate);
void muestra_libera(Muestra *m);

/* Colour of the slice that starts at that sample: a lookup into what the analysis left, with no allocation or waiting. */
uint32_t muestra_color(const Muestra *m, size_t frame);

#endif
