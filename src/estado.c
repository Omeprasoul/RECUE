#include "estado.h"
#include "identidad.h"
#include "muestra.h"
#include <math.h>
#include <string.h>

static const float fx_inicial[FX_N] = {.5f, .5f, .5f, .5f, 0, .1f, .25f};

void estado_pad_nuevo(Estado *e, unsigned pad)
{
    EstadoPad *p = &e->pad[pad];
    e_pon(&p->color, 0);
    e_pon(&p->fin, FIN_MANUAL);
    e_pon(&p->asignado, 0);
    e_pon_f(&p->start, 0.f);
    e_pon_f(&p->end, 1.f);
    e_pon_f(&p->level, 1.f);    /* at 100 %, by design; in RE:CUE 0.5.1, at 50 % */
    e_pon_f(&p->tune, .5f);
    e_pon_f(&p->key, .5f);
    for (int k = 0; k < FX_N; k++) e_pon_f(&p->fx[k], fx_inicial[k]);
}

/* A freshly loaded recording starts with all 16 pads empty. */
void estado_pads_nuevos(Estado *e)
{
    for (unsigned pad = 0; pad < PADS; pad++) estado_pad_nuevo(e, pad);
    e_pon(&e->seleccion, 0);
}

/* The starting mix: all four stems on, no solo and at full level. */
void estado_mezcla_nueva(Estado *e)
{
    e_pon(&e->stems_activo, 0);
    e_pon(&e->stems_on, (1u << STEMS) - 1);
    e_pon(&e->stems_solo, 0);
    for (unsigned k = 0; k < STEMS; k++) e_pon_f(&e->stems_nivel[k], 1.f);
}

void estado_material_nuevo(Estado *e)
{
    e_pon(&e->toque_pad, 0);
    e_pon(&e->rejilla_abajo, 0);
    e_pon(&e->rejilla_golpes, 0);
    e_pon(&e->rejilla_sueltas, 0);
    e_pon(&e->tono, 0xffffu);
    e_pon(&e->sostener, 0xffffu);
    e_pon(&e->favoritos, 0);
    estado_pads_nuevos(e);
    e_pon(&e->mono, 1);
    e_pon(&e->bpm_corregido, 0);
    e_pon(&e->play, 0);
    e_pon_f(&e->posicion, 0.f);
    e_pon(&e->edicion, 0);
    estado_mezcla_nueva(e);
}

void estado_borra_pad(Estado *e, unsigned pad)
{
    __atomic_fetch_or(&e->tono, 1u << pad, __ATOMIC_ACQ_REL);
    __atomic_fetch_and(&e->favoritos, ~(1u << pad), __ATOMIC_ACQ_REL);
    estado_pad_nuevo(e, pad);
    __atomic_fetch_or(&e->borrados, 1u << pad, __ATOMIC_ACQ_REL);
}

void estado_borra_sin_estrella(Estado *e)
{
    uint32_t quedan = e_u(&e->favoritos);
    for (unsigned pad = 0; pad < PADS; pad++)
        if (!(quedan & (1u << pad))) estado_pad_nuevo(e, pad);
    __atomic_fetch_or(&e->tono, 0xffffu & ~quedan, __ATOMIC_ACQ_REL);
    __atomic_fetch_or(&e->borrados, 0xffffu & ~quedan, __ATOMIC_ACQ_REL);
}

void estado_inicia(Estado *e)
{
    memset(e, 0, sizeof *e);
    for (unsigned k = 0; k < TIMBRES; k++) sem_init(&e->timbre[k], 0, 0);
    e->track = 1;
    estado_pads_nuevos(e);
    estado_mezcla_nueva(e);
    e_pon(&e->mono, 1);
    e_pon(&e->sostener, 0xffffu);
    e_pon(&e->tono, 0xffffu);
}

/* --- host tempo ---------------------------------------------------------- */
void estado_tempo_publica(EstadoTempo *t, int conocido, double bpm, uint32_t marcas)
{
    union { double numero; uint64_t bits; } v;
    v.numero = conocido ? bpm : 0;
    if (!conocido) marcas = 0;
    uint32_t valido = conocido && (marcas & (1u << 10)) && isfinite(v.numero) && v.numero > 0;
    __atomic_fetch_add(&t->secuencia, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&t->bajo, (uint32_t)v.bits, __ATOMIC_RELAXED);
    __atomic_store_n(&t->alto, (uint32_t)(v.bits >> 32), __ATOMIC_RELAXED);
    __atomic_store_n(&t->marcas, marcas, __ATOMIC_RELAXED);
    __atomic_store_n(&t->valido, valido, __ATOMIC_RELAXED);
    __atomic_store_n(&t->conocido, (uint32_t)(conocido != 0), __ATOMIC_RELAXED);
    __atomic_fetch_add(&t->secuencia, 1, __ATOMIC_RELEASE);
}

int estado_tempo_lee(const EstadoTempo *t, TempoHost *salida)
{
    uint32_t secuencia = __atomic_load_n(&t->secuencia, __ATOMIC_ACQUIRE);
    if (secuencia & 1) return 0;
    union { double numero; uint64_t bits; } v;
    v.bits = (uint64_t)__atomic_load_n(&t->bajo, __ATOMIC_RELAXED) | ((uint64_t)__atomic_load_n(&t->alto, __ATOMIC_RELAXED) << 32);
    TempoHost leido = {v.numero, __atomic_load_n(&t->marcas, __ATOMIC_RELAXED),
                       (int)__atomic_load_n(&t->valido, __ATOMIC_RELAXED),
                       (int)__atomic_load_n(&t->conocido, __ATOMIC_RELAXED)};
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (secuencia != __atomic_load_n(&t->secuencia, __ATOMIC_ACQUIRE)) return 0;
    *salida = leido;
    return 1;
}

struct Muestra *estado_muestra(const Estado *e)
{
    return __atomic_load_n(&e->activa, __ATOMIC_ACQUIRE);
}

/* --- musical rules ------------------------------------------------------- */
double velocidad_de(float control) { return control <= .5f ? .5 + (double)control : 2.0 * control; }
float control_de_velocidad(double velocidad) { return limita01((float)(velocidad <= 1 ? velocidad - .5 : velocidad * .5)); }
int pasos_key(float valor) { return (int)roundf(fminf(1.5f, fmaxf(-.5f, valor)) * 24.f) - 12; }
int tono_activo(const Estado *e, unsigned pad) { return pad < PADS && (e_u(&e->tono) & (1u << pad)); }
int key_de(const Estado *e, unsigned pad) { return pasos_key(e_f(&e->pad[pad].key)); }

float fin_de(const Estado *e, unsigned pad)
{
    unsigned modo = e_u(&e->pad[pad].fin);
    if (modo == FIN_EOF) return 1.f;
    if (modo != FIN_SIGUIENTE) {
        float end = e_f(&e->pad[pad].end);
        return isfinite(end) ? limita01(end) : 1.f;
    }
    /* Up to the START of the next assigned cut. */
    float start = limita01(e_f(&e->pad[pad].start)), fin = 1;
    if (!isfinite(start)) return fin;
    for (unsigned i = 0; i < PADS; i++) {
        if (i == pad || !e_u(&e->pad[i].asignado)) continue;
        float otro = limita01(e_f(&e->pad[i].start));
        if (isfinite(otro) && otro > start && otro < fin) fin = otro;
    }
    return fin;
}

double bpm_origen(const Estado *e, const struct Muestra *m)
{
    unsigned corregido = e_u(&e->bpm_corregido) & 0xffffu;
    return corregido ? corregido / 100.0 : m ? m->bpm : 0;
}

static int relacion_sync(double origen, double destino, double *relacion)
{
    if (!isfinite(origen) || !isfinite(destino) || origen <= 0 || destino <= 0) return -1;
    double r = origen / destino;
    if (!isfinite(r) || r <= 0) return -1;
    *relacion = r;
    return 0;
}

int duracion_de(const Estado *e, const struct Muestra *m, unsigned ranura, const TempoHost *tempo, int tempo_ok, double *duracion)
{
    *duracion = 1;
    if (e_u(&e->sync)) {
        if (m && !(bpm_origen(e, m) > 0)) return 1;
        return m && tempo_ok && tempo->valido && !relacion_sync(bpm_origen(e, m), tempo->bpm, duracion);
    }
    if (!tono_activo(e, ranura)) return 1;
    *duracion = 1 / velocidad_de(e_f(&e->pad[ranura].tune));
    return 1;
}
