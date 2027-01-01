/* Long PCM on disk, served to the audio through in-memory windows.
 *
 * A stretched variant of more than 524,288 frames does not stay in RAM: it is
 * written to a temporary file and the audio reads it through windows of
 * 16,384 frames (plus one guard frame for interpolation) that a read-ahead
 * thread brings in and retires. The audio never reads from disk or waits: it asks for the
 * frame, and if its window is not there, it gets NULL and leaves a note so that the
 * thread brings it in.
 *
 * Audio side: the inline functions in this file. Atomics only.
 * Non-audio side: paginas.c (create, write, destroy, read ahead).
 */
#ifndef RECUE_PAGINAS_H
#define RECUE_PAGINAS_H
#include <stddef.h>
#include <stdint.h>

enum { PAGINA_FRAMES = 16384, PAGINA_VOCES = 17, PAGINAS_RESIDENTE = 524288 };
#define PAGINA_AUSENTE (~0u)
#define PAGINA_BYTES ((size_t)(PAGINA_FRAMES + 1) * 2 * sizeof(float))

typedef struct {
    int fijada;             /* audio readers; −1 while the read thread is filling it */
    unsigned pagina;
    float *datos;
} PaginaHueco;

typedef struct Paginas {
    unsigned frames, paginas, adelanto, capacidad;
    int fichero;
    unsigned escritos;      /* frames already in the file */
    PaginaHueco *huecos;
    int *directorio;        /* page → slot, or −1 */
    unsigned en_curso[PAGINA_VOCES];    /* page each voice is reading */
    unsigned entrada[PAGINA_VOCES];     /* page where each voice enters when it starts playing */
    unsigned fallo;
    /* Read thread only. */
    unsigned char *queridas;
    unsigned visto_en_curso[PAGINA_VOCES], visto_entrada[PAGINA_VOCES];
    int al_dia;
    struct Paginas *siguiente;
} Paginas;

/* A window lent to a voice for the duration of an audio block. */
typedef struct {
    Paginas *de;
    const float *pcm;
    unsigned pagina, hueco;
} Cesion;

/* Memory that a variant of `frames` charges to the budget if it goes to disk; 0 if it stays in RAM. */
size_t paginas_cargo(size_t frames);
Paginas *paginas_crea(size_t frames, int *error);
/* Appends frames at the end. Sequential only: `primero` has to be what is already written. */
int paginas_escribe(Paginas *p, size_t primero, size_t cuenta, const float *pcm);
void paginas_destruye(Paginas *p);
/* Root of the working files; 0 if there is no disk to put them on. */
int carpeta_trabajo(char *destino, size_t cap, const char *nombre);

/* --- audio side ----------------------------------------------------------- */
static inline void paginas_suelta(Cesion *c)
{
    if (c->pcm) __atomic_fetch_sub(&c->de->huecos[c->hueco].fijada, 1, __ATOMIC_ACQ_REL);
    c->pcm = NULL;
    c->de = NULL;
}

/* The requested frame and the next one, or NULL if its window is not in memory. */
static inline const float *paginas_frame(Paginas *p, unsigned voz, unsigned frame, Cesion *c)
{
    if (!p || voz >= PAGINA_VOCES || frame >= p->frames) return NULL;
    unsigned pagina = frame / PAGINA_FRAMES;
    if (c->de == p && c->pagina == pagina && c->pcm) return c->pcm + 2 * (frame % PAGINA_FRAMES);
    if (c->de != p || c->pagina != pagina) {
        paginas_suelta(c);
        c->de = p;
        c->pagina = pagina;
    }
    if (__atomic_load_n(&p->en_curso[voz], __ATOMIC_RELAXED) != pagina) __atomic_store_n(&p->en_curso[voz], pagina, __ATOMIC_RELEASE);
    int indice = __atomic_load_n(&p->directorio[pagina], __ATOMIC_ACQUIRE);
    if (indice >= 0) {
        PaginaHueco *h = &p->huecos[indice];
        int fijada = __atomic_load_n(&h->fijada, __ATOMIC_ACQUIRE);
        if (fijada >= 0 && __atomic_compare_exchange_n(&h->fijada, &fijada, fijada + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            if (__atomic_load_n(&h->pagina, __ATOMIC_ACQUIRE) == pagina) {
                c->hueco = (unsigned)indice;
                c->pcm = h->datos;
                return c->pcm + 2 * (frame % PAGINA_FRAMES);
            }
            __atomic_fetch_sub(&h->fijada, 1, __ATOMIC_ACQ_REL);
        }
    }
    return NULL;
}

/* Can a voice start playing at that frame? Records where it enters, so that the window stays in memory. */
static inline int paginas_disponible(Paginas *p, unsigned voz, size_t frame)
{
    if (!p) return 1;
    if (voz >= PAGINA_VOCES || frame >= p->frames) return 0;
    __atomic_store_n(&p->entrada[voz], (unsigned)(frame / PAGINA_FRAMES), __ATOMIC_RELEASE);
    return __atomic_load_n(&p->directorio[frame / PAGINA_FRAMES], __ATOMIC_ACQUIRE) >= 0;
}

/* The voice no longer reads from here. */
static inline void paginas_reposo(Paginas *p, unsigned voz)
{
    if (p && voz < PAGINA_VOCES) __atomic_store_n(&p->en_curso[voz], PAGINA_AUSENTE, __ATOMIC_RELEASE);
}

#endif
