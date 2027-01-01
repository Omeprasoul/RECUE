/* The instance's workers: the loading of the recording and the variant
 * preparer. Neither calls the host; they leave their result in the state. */
#ifndef RECUE_TRABAJOS_H
#define RECUE_TRABAJOS_H
#include "estado.h"
#include "muestra.h"
#include <pthread.h>

enum { CARGA_NADA, CARGA_EN_CURSO, CARGA_HECHA, CARGA_FALLO };
enum { PRUEBA_NADA, PRUEBA_LISTA, PRUEBA_FALLO, PRUEBA_FUERA };
enum { PRUEBA_SEGUNDOS = 12 };

typedef struct Trabajos {
    Estado *estado;
    uint32_t *aviso;            /* set by whoever changes what the view shows */
    /* Lifetime of the active sample: whoever uses it outside the audio thread, or frees it, holds this lock. */
    pthread_mutex_t fuente;
    pthread_mutex_t buzon;
    pthread_cond_t hay;
    pthread_t hilo_carga, hilo_prepara;
    int en_marcha;
    uint32_t parar;
    /* Load mailbox: the last request wins. */
    char pedida[RUTA_MAX];
    int pendiente;
    int pedida_nueva;           /* opened as new material: new bank and a distribution of slices */
    int pedida_conserva;        /* the current recording stays in place until the new one is ready, and if it fails */
    int hecha_nueva;            /* how the last finished load was requested */
    unsigned hechas, vistas;    /* finished loads and how many the browser has already collected */
    /* Browser preview: the beginning of an audio file, read separately. */
    char prueba_ruta[RUTA_MAX];
    int prueba_pendiente;
    uint32_t prueba_ficha;      /* the request (prueba_pide) that the last requested read answers */
    uint32_t prueba_en_curso;
    uint32_t prueba_resultado;  /* PRUEBA_*, until the browser collects it */
    uint32_t relevo;            /* another request is waiting: the analysis in progress is abandoned */
    Muestra *retiradas;         /* no longer playing; only the load worker frees them */
    Muestra *aplazadas;         /* retired ones that an export has pinned: they are freed when it releases them. Worker only */
    int repasa;                 /* someone released a pinned recording: the deferred ones need looking at */
    uint32_t fase;
    char motivo[64];
    /* Preparer. */
    unsigned turno, saltar;
    uint64_t reintento_ms;
} Trabajos;

int trabajos_arranca(Trabajos *t, Estado *estado, uint32_t *aviso);
void trabajos_para(Trabajos *t);
/* Requests loading `ruta`. It does not wait: the new one is published when it is ready and analysed.
 * With `nueva` it is opened as new material; without it, as the recording of a project,
 * and the pads are not touched. With `conserva` (the browser) the current recording stays in
 * place meanwhile and also if the load fails; without it (a project) it is retired at once.
 * A take from the MPC's temporary folders is first copied to the working folder. */
void trabajos_carga(Trabajos *t, const char *ruta, int nueva, int conserva);
/* Requests reading the beginning of `ruta` for preview `ficha`. */
void trabajos_prueba(Trabajos *t, const char *ruta, uint32_t ficha);
int trabajos_prueba_pedida(Trabajos *t, uint32_t ficha);
/* A load, a slice search, a tempo review or a preview read is under way. */
int trabajos_ocupado(Trabajos *t);
/* What has finished since the last time it was asked: CARGA_HECHA or CARGA_FALLO (with its reason and
 * how it had been requested), or CARGA_NADA. And the same for the preview (PRUEBA_*). */
uint32_t trabajos_novedad(Trabajos *t, char *motivo, size_t cap, int *nueva);
uint32_t trabajos_novedad_prueba(Trabajos *t);
/* AUTODETECT and Re-detect BPM are not requested here: they are noted in the state (pide_sorteo,
 * pide_revision) and the load worker handles them on the active recording. */
uint32_t trabajos_fase(const Trabajos *t);
/* Pins the active recording for a while (an export is going to read it): even if it is retired, it is not
 * freed until trabajos_suelta. It waits for nobody. Returns NULL if there is none. */
Muestra *trabajos_fija(Trabajos *t);
void trabajos_suelta(Trabajos *t, Muestra *m);
/* Starts playing another stems mix of `m` (NULL: the loaded audio) and returns the previous one once neither
 * the engine nor the variant preparer reads it any more. The variants of the previous mix are retired: they
 * are prepared again with the new one. Stems worker only, with the recording pinned. */
Mezcla *trabajos_cambia_mezcla(Trabajos *t, Muestra *m, Mezcla *nueva);

#endif
