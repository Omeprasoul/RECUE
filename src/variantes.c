#include "variantes.h"
#include "warp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Only in the test bench's sanitizer builds, and only if the test asks for it with
 * RECUE_RECOGE_MS: the collector keeps watching a retired variant that a voice still holds
 * until it is released (or those milliseconds pass), so that the test sees whoever frees it at that
 * very instant, with the audio block still half done. */
#ifdef RECUE_BANCO_RECOGE
#include <time.h>
static void ventana_de_banco(const Variante *x)
{
    static long plazo_ms = -1;
    if (plazo_ms < 0) {
        const char *pedido = getenv("RECUE_RECOGE_MS");
        plazo_ms = pedido ? atol(pedido) : 0;
    }
    if (plazo_ms <= 0) return;
    struct timespec desde, ahora;
    clock_gettime(CLOCK_MONOTONIC, &desde);
    while (__atomic_load_n(&x->referencias, __ATOMIC_ACQUIRE)) {    /* no sleeping: it reacts at once */
        clock_gettime(CLOCK_MONOTONIC, &ahora);
        if ((ahora.tv_sec - desde.tv_sec) * 1000L + (ahora.tv_nsec - desde.tv_nsec) / 1000000 >= plazo_ms) break;
    }
}
#else
#define ventana_de_banco(x) ((void)0)
#endif

/* Common ceiling of stretched PCM, counting what voices of a
 * previous recording still hold. */
static size_t bytes_globales;
enum { PRESUPUESTO_GLOBAL = 128 * 1024 * 1024, SIN_PRESUPUESTO = -7 };

static int reserva_global(size_t bytes)
{
    if (bytes > PRESUPUESTO_GLOBAL) return 0;
    size_t ahora = __atomic_load_n(&bytes_globales, __ATOMIC_RELAXED);
    do {
        if (ahora > PRESUPUESTO_GLOBAL - bytes) return 0;
    } while (!__atomic_compare_exchange_n(&bytes_globales, &ahora, ahora + bytes, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    return 1;
}

static void libera(Variantes *v, Variante *x)
{
    warp_destruye(x->cursor);
    paginas_destruye(x->respaldo);
    v->bytes -= x->bytes;
    __atomic_fetch_sub(&bytes_globales, x->bytes, __ATOMIC_RELEASE);
    free(x);
}

Variantes *variantes_crea(size_t presupuesto)
{
    Variantes *v = calloc(1, sizeof *v);
    if (v) v->presupuesto = presupuesto;
    return v;
}

void variantes_retira(Variantes *v, unsigned ranura)
{
    if (!v || ranura >= RANURAS) return;
    Variante *vieja = __atomic_exchange_n(&v->ranura[ranura], NULL, __ATOMIC_SEQ_CST);
    __atomic_store_n(&v->resultado[ranura], 0, __ATOMIC_RELEASE);
    if (vieja && --vieja->ranuras == 0) {
        vieja->siguiente = v->retiradas;
        v->retiradas = vieja;
    }
}

/* Frees the retired variants that nobody can reach any more: no voice holds it and the engine has
 * been outside a block while that was checked.
 *
 * The engine is checked for each variant, before and after its references, never once for the whole
 * list. A voice releases its variant mid-block (on reaching END, on being switched off, on giving way
 * to another hit), and that block still has one of its disk windows on loan, which it returns
 * when it finishes: freeing it in that interval is writing to memory that is no longer ours, from the
 * audio thread. With the engine's counter even and equal before and after, no block was in progress while
 * the references were read; and a later one no longer finds it: it is not in its slot. */
void variantes_recoge(Variantes *v, const uint32_t *en_bloque)
{
    if (!v) return;
    Variante **entrada = &v->retiradas;
    while (*entrada) {
        Variante *x = *entrada;
        ventana_de_banco(x);
        const uint32_t bloque = __atomic_load_n(en_bloque, __ATOMIC_SEQ_CST);
        if (!(bloque & 1) && !__atomic_load_n(&x->referencias, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(en_bloque, __ATOMIC_SEQ_CST) == bloque) {
            *entrada = x->siguiente;
            libera(v, x);
        } else entrada = &x->siguiente;
    }
}

void variantes_destruye(Variantes *v)
{
    if (!v) return;
    for (unsigned ranura = 0; ranura < RANURAS; ranura++) variantes_retira(v, ranura);
    Variante *x = v->retiradas;
    while (x) {
        Variante *siguiente = x->siguiente;
        libera(v, x);
        x = siguiente;
    }
    free(v);
}

static int reserva(Variantes *v, size_t inicio, size_t cuenta, size_t destino, int semitonos, double relacion, Variante **salida)
{
    if (destino > (SIZE_MAX - sizeof(Variante)) / (2 * sizeof(float))) return -3;
    size_t bytes = sizeof(Variante) + destino * 2 * sizeof(float);
    /* A long variant goes to disk and only loads its windows into memory. */
    size_t cargo = paginas_cargo(destino);
    if (cargo) bytes = sizeof(Variante) + cargo;
    if (bytes > v->presupuesto || v->bytes > v->presupuesto - bytes) return SIN_PRESUPUESTO;
    if (!reserva_global(bytes)) return SIN_PRESUPUESTO;
    Variante *x = malloc(cargo ? sizeof(Variante) : bytes);
    if (!x) {
        __atomic_fetch_sub(&bytes_globales, bytes, __ATOMIC_RELEASE);
        return -2;
    }
    *x = (Variante){.inicio = inicio, .frames_origen = cuenta, .frames = destino, .bytes = bytes,
                    .relacion = relacion, .semitonos = semitonos, .ranuras = 1};
    if (cargo) {
        int error = 0;
        x->respaldo = paginas_crea(destino, &error);
        if (!x->respaldo) {
            free(x);
            __atomic_fetch_sub(&bytes_globales, bytes, __ATOMIC_RELEASE);
            return error;
        }
    }
    v->bytes += bytes;
    *salida = x;
    return 0;
}

static int escribe(void *destino, size_t primero, size_t cuenta, const float *pcm)
{
    Variante *x = destino;
    if (x->respaldo) {
        if (!paginas_escribe(x->respaldo, primero, cuenta, pcm)) return 0;
    } else memcpy(x->pcm + 2 * primero, pcm, cuenta * 2 * sizeof(float));
    __atomic_store_n(&x->lista, (uint32_t)(primero + cuenta), __ATOMIC_RELEASE);
    return 1;
}

int variantes_fallida(const Variantes *v, unsigned ranura, float start, float end, int semitonos, double relacion)
{
    return v && ranura < RANURAS && (v->fallidas >> ranura & 1u) && v->fallida[ranura].start == start &&
           v->fallida[ranura].end == end && v->fallida[ranura].semitonos == semitonos && v->fallida[ranura].relacion == relacion;
}

int variantes_avanza(Variantes *v, unsigned ranura, const float *pcm, size_t frames, float start, float end,
                     int semitonos, double relacion, size_t meta)
{
    if (!v || ranura >= RANURAS || frames < 2 || !pcm || !(start >= 0 && end <= 1 && end > start) || abs(semitonos) > 24) return -1;
    Variante *x = variantes_receta(v, ranura, start, end, semitonos, relacion);
    int rc = 0, disco = 0;
    if (!x) {
        variantes_retira(v, ranura);
        /* Two slots with the same recipe share the audio. */
        for (unsigned i = 0; i < RANURAS && !x; ++i) {
            x = variantes_receta(v, i, start, end, semitonos, relacion);
            if (x) ++x->ranuras;
        }
        if (!x) {
            size_t inicio = (size_t)floor(start * (double)(frames - 1));
            size_t ultimo = (size_t)ceil(end * (double)(frames - 1));
            size_t cuenta = ultimo - inicio + 1, destino;
            rc = warp_longitud(cuenta, relacion, &destino);
            if (!rc) {
                rc = reserva(v, inicio, cuenta, destino, semitonos, relacion, &x);
                disco = rc == -6;                       /* there is nowhere to create its file */
            }
            if (rc) goto fin;
            x->start = start;
            x->end = end;
        }
        __atomic_store_n(&v->ranura[ranura], x, __ATOMIC_SEQ_CST);
    }
    if (meta > x->frames) meta = x->frames;
    if (__atomic_load_n(&x->lista, __ATOMIC_ACQUIRE) < meta) {
        rc = warp_paso(&x->cursor, pcm, x->inicio, x->frames_origen, x->frames, semitonos, relacion, meta, escribe, x);
        disco = rc == -6 && x->respaldo;                /* its file could not be written */
        if (rc || x->lista == x->frames) {
            warp_destruye(x->cursor);
            x->cursor = NULL;
        }
        if (rc) variantes_retira(v, ranura);
    }
fin:
    if (disco) {        /* the disk will not take it: retrying would only fill it again */
        v->fallida[ranura].start = start;
        v->fallida[ranura].end = end;
        v->fallida[ranura].semitonos = semitonos;
        v->fallida[ranura].relacion = relacion;
        v->fallidas |= 1u << ranura;
    }
    __atomic_store_n(&v->resultado[ranura], rc, __ATOMIC_RELEASE);
    return rc;
}
