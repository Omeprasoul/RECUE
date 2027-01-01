/* Variants of a slice: its audio already stretched (TUNE, SYNC) or transposed (KEY).
 *
 * A worker prepares them and the engine only reads them. A variant is published
 * in its slot (16 pads plus the song playback) and grows ahead of
 * playback: `lista` says how many frames can already be read.
 */
#ifndef RECUE_VARIANTES_H
#define RECUE_VARIANTES_H
#include "estado.h"
#include "paginas.h"

typedef struct Variante {
    uint32_t referencias;       /* voices that are reading it */
    size_t inicio;              /* first source frame it covers */
    size_t frames_origen, frames, bytes;
    double relacion;            /* output duration / source duration */
    float start, end;           /* the recipe: range, semitones and ratio */
    int semitonos;
    unsigned ranuras;           /* slots that share it */
    uint32_t lista;             /* frames already written */
    void *cursor;               /* continuation of the stretch; worker only */
    Paginas *respaldo;          /* if it is long, its audio is on disk and `pcm` does not exist */
    struct Variante *siguiente;
    float pcm[];
} Variante;

typedef struct Variantes {
    Variante *ranura[RANURAS], *retiradas;
    size_t bytes, presupuesto;
    int resultado[RANURAS];
    /* The last recipe of each slot that could not be taken to disk (it does not fit, or there is no working
     * folder). It is not retried until the recipe changes. Worker only. */
    struct { float start, end; int semitonos; double relacion; } fallida[RANURAS];
    uint32_t fallidas;
} Variantes;

/* --- reading: no waits and no allocation, fit for the audio thread --- */
static inline Variante *variantes_receta(Variantes *v, unsigned ranura, float start, float end, int semitonos, double relacion)
{
    if (!v || ranura >= RANURAS) return NULL;
    Variante *x = __atomic_load_n(&v->ranura[ranura], __ATOMIC_SEQ_CST);
    return x && x->start == start && x->end == end && x->semitonos == semitonos && x->relacion == relacion ? x : NULL;
}
static inline void variante_retiene(Variante *x)
{
    if (x) __atomic_fetch_add(&x->referencias, 1, __ATOMIC_RELAXED);
}
static inline void variante_suelta(Variante *x)
{
    if (x) __atomic_fetch_sub(&x->referencias, 1, __ATOMIC_RELEASE);
}

/* --- preparation: only from the worker --- */
Variantes *variantes_crea(size_t presupuesto);
void variantes_destruye(Variantes *v);
void variantes_retira(Variantes *v, unsigned ranura);
/* `en_bloque`: the engine's counter, odd while it renders. */
void variantes_recoge(Variantes *v, const uint32_t *en_bloque);
/* 1 if that recipe is the one that could not be taken to disk: it must not be retried. */
int variantes_fallida(const Variantes *v, unsigned ranura, float start, float end, int semitonos, double relacion);
/* Advances the variant of `ranura` up to `meta` frames. 0 on success. */
int variantes_avanza(Variantes *v, unsigned ranura, const float *pcm, size_t frames, float start, float end,
                     int semitonos, double relacion, size_t meta);

#endif
