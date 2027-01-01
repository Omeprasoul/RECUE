/* The waveform with glyphs, in the style of AIR: 416 columns of two heights, 104 pairs
 * of cue background, 208 markers in their layer and, behind, 208 grey columns.
 *
 * Columns, markers and backgrounds are computed as in RE:CUE 0.5.1; here
 * they are only grouped: the two heights of a column go in one glyph and two neighbouring
 * backgrounds in one pair. It runs in the idle, never in the audio thread.
 */
#include "analisis.h"
#include "muestra.h"
#include "onda.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { EDICION = 248, EDICION_Y_CABEZA = 255 };

struct Onda {
    /* The columns are only recomputed when the visible stretch, the recording or what is playing changes. */
    int valida;
    uint64_t epoca;
    uint32_t serie;                 /* the mix drawn; 0, the loaded audio */
    const RcuWaveform *de;          /* its waveform; NULL while the mix does not have one yet */
    Ventana v;
    uint16_t glifo[ONDA_GLIFOS];
    uint16_t gris[ONDA_GRISES];
};

Onda *onda_crea(void) { return calloc(1, sizeof(Onda)); }
void onda_destruye(Onda *o) { free(o); }

/* Glyph code of a 3 px column of that waveform: colour × 1024 + top height × 32 + bottom height. */
static unsigned glifo(const RcuWaveform *onda, const Ventana *v, unsigned x)
{
    uint32_t a, b;
    RcuWavePeak pico;
    if (!onda || !ventana_celda(v, x, ONDA_GLIFOS, &a, &b) || rcu_wave_display17(onda, a, b, &pico)) return 0;
    unsigned color = rcu_chroma090_class(&pico);
    unsigned arriba = rcu_chroma090_glyph(pico.maximum, color), abajo = rcu_chroma090_glyph(-pico.minimum, color);
    /* The colour is that of whichever half has height: a column with no top half does not lose its colour. */
    return (arriba / 32 ? arriba / 32 : abajo / 32) * 1024 + (arriba % 32) * 32 + abajo % 32;
}

/* In front, in colour, what is playing: the stem mix if one is set (blank until it has its waveform,
 * as in 0.5.1) and, otherwise, the loaded audio. Behind, in grey, always the loaded audio, like the grey
 * STEMS waveform of 0.5.1: each 6 px column carries the two heights of the first of its two 3 px columns. */
static void columnas(Onda *o, const Escena *e)
{
    const Muestra *sm = e->sm;
    const Mezcla *mezcla = __atomic_load_n(&sm->mezcla, __ATOMIC_ACQUIRE);
    const RcuWaveform *original = sm->analisis->onda;
    const RcuWaveform *suena = mezcla ? __atomic_load_n(&mezcla->onda, __ATOMIC_ACQUIRE) : original;
    uint32_t serie = mezcla ? mezcla->serie : 0;
    if (o->valida && o->epoca == sm->epoca && o->serie == serie && o->de == suena && !memcmp(&o->v, &e->v, sizeof o->v)) return;
    for (unsigned x = 0; x < ONDA_GLIFOS; x++) o->glifo[x] = (uint16_t)glifo(suena, &e->v, x);
    for (unsigned k = 0; k < ONDA_GRISES; k++)
        o->gris[k] = (suena == original ? o->glifo[2 * k] : glifo(original, &e->v, 2 * k)) & 1023u;
    o->valida = 1;
    o->epoca = sm->epoca;
    o->serie = serie;
    o->de = suena;
    o->v = e->v;
}

/* --- markers and backgrounds: the cut scene of RE:CUE 0.5.1, column by column --- */
static int columna(double frame, double principio, double duracion, unsigned *col)
{
    return rcu_wave_column(frame, principio, duracion, ONDA_COLUMNAS, col);
}

static void marca(uint32_t *marcas, double frame, double principio, double duracion, unsigned clase)
{
    unsigned col;
    if (!columna(frame, principio, duracion, &col)) return;
    unsigned vieja = marcas[col] & 7u, tipo = clase & 7u;
    if (clase >= 5 && clase <= 7 && marcas[col] >= 128) vieja = 1;
    /* Selected voice > audition > other voices > selected cut > other cuts. */
    static const unsigned prioridad[8] = {0, 1, 1, 2, 2, 5, 6, 3};
    if (prioridad[tipo] > prioridad[vieja]) marcas[col] = clase;
}

static void cabeza(uint32_t *marcas, double en, double principio, double duracion, unsigned color, int resaltada, int fin)
{
    unsigned col;
    if (!columna(en, principio, duracion, &col)) return;
    for (int d = -2; d <= 2; d++) {
        int x = (int)col + d;
        if (!d || x < 0 || x >= ONDA_COLUMNAS) continue;
        unsigned vieja = marcas[x];
        if (!vieja || (vieja >= 128 && resaltada)) marcas[x] = 128 + color * 8 + (fin ? (resaltada ? 4 : 2) : (resaltada ? 3 : 1));
    }
}

static void acento(uint32_t *marcas, double en, double principio, double duracion, unsigned color, unsigned clase)
{
    unsigned col;
    if (!columna(en, principio, duracion, &col)) return;
    unsigned codigo = color ? 8 * color + 5 + clase : 8 * (clase + 1);
    for (int dx = -2; dx <= 2; dx++) {
        int x = (int)col + dx;
        if (!dx || x < 0 || x >= ONDA_COLUMNAS) continue;
        unsigned vieja = marcas[x];
        if (vieja >= 128 && (vieja & 7) >= 1 && (vieja & 7) <= 5) marcas[x] = codigo;
    }
}

static void escena(const Escena *e, uint32_t *marcas, uint32_t *fondo)
{
    const double principio = ventana_principio(&e->v), duracion = ventana_duracion(&e->v);
    const double ultimo = (double)e->sm->frames - 1;
    uint32_t base[ONDA_COLUMNAS] = {0}, con_acento[ONDA_COLUMNAS];
    const uint32_t suenan = e->sonando;
    const unsigned lider = suenan ? e->lider : 0;

    for (unsigned pad = 0; pad < PADS; pad++) {
        if (!(e->asignados & (1u << pad))) continue;
        unsigned color = e->color[pad], elegido = pad == e->seleccion;
        marca(base, (double)e->start[pad] * ultimo, principio, duracion, color * 8 + (elegido ? 3 : 1));
        if (e->fin[pad] < 1.f) marca(base, (double)e->fin[pad] * ultimo, principio, duracion, color * 8 + (elegido ? 4 : 2));
    }
    for (unsigned pad = 0; pad < PADS; pad++) {
        if (!(e->asignados & (1u << pad))) continue;
        unsigned color = e->color[pad];
        int resaltada = pad == e->seleccion || (suenan & (1u << pad));
        cabeza(base, (double)e->start[pad] * ultimo, principio, duracion, color, resaltada, 0);
        if (e->fin[pad] >= 1.f) {
            unsigned col;
            if (columna((double)e->start[pad] * ultimo, principio, duracion, &col)) {
                for (int d = -2; d <= 2; d++) {
                    if (!d || (int)col + d < 0 || (int)col + d >= ONDA_COLUMNAS) continue;
                    uint32_t *m = &base[(int)col + d];
                    if (!*m || (*m >= 128 && (pad == e->seleccion || (*m - 128) / 8 == color))) *m = 128 + color * 8 + 5;
                }
            }
        } else cabeza(base, (double)e->fin[pad] * ultimo, principio, duracion, color, resaltada, 1);
    }
    memcpy(con_acento, base, sizeof base);
    for (unsigned j = 0; j < PADS; j++) {
        unsigned p = (lider + j) % PADS;
        if (!((suenan & e->asignados) & (1u << p))) continue;
        const int abierto = e->fin[p] >= 1.f;
        acento(con_acento, e->start[p] * ultimo, principio, duracion, e->color[p], abierto ? 2 : 0);
        if (!abierto) acento(con_acento, e->fin[p] * ultimo, principio, duracion, e->color[p], 1);
    }

    memset(fondo, 0, sizeof(uint32_t) * ONDA_COLUMNAS);
    for (unsigned pad = 0; pad < PADS; pad++) {
        if (!(e->asignados & (1u << pad))) continue;
        double start = (double)e->start[pad] * ultimo, fin = (double)e->fin[pad] * ultimo;
        unsigned suena = suenan & (1u << pad);
        if (!(e->fin[pad] < 1.f && fin > start && fin >= principio && start < principio + duracion)) continue;
        unsigned codigo = 1 + e->color[pad] + (suena ? 32 : pad == e->seleccion ? 16 : 0);
        int primera = (int)floor((start - principio) * ONDA_COLUMNAS / duracion);
        int ultima = (int)floor((fin - principio) * ONDA_COLUMNAS / duracion);
        if (primera < 0) primera = 0;
        if (ultima >= ONDA_COLUMNAS) ultima = ONDA_COLUMNAS - 1;
        for (int col = primera; col <= ultima; col++)
            if (!fondo[col] || (codigo - 1) / 16 > (fondo[col] - 1) / 16 || (suena && pad == lider)) fondo[col] = codigo;
    }

    /* The playhead layer: playing voices and the edit point, on top of the cut markers. */
    memcpy(marcas, base, sizeof base);
    for (unsigned p = 0; p < RANURAS; p++)
        if (suenan & (1u << p))
            marca(marcas, e->cabeza[p], principio, duracion, p == RANURA_CANCION ? 5 : p == e->seleccion ? 6 : 7);
    unsigned editor;
    if (columna(e->edicion, principio, duracion, &editor)) {
        unsigned debajo = marcas[editor];
        marcas[editor] = debajo >= 5 && debajo <= 7 ? EDICION_Y_CABEZA : EDICION;
    }
    for (unsigned x = 0; x < ONDA_COLUMNAS; x++)
        if (marcas[x] == base[x]) marcas[x] = con_acento[x];
}

void onda_dibuja(Onda *o, const Escena *e, float *valores)
{
    uint32_t marcas[ONDA_COLUMNAS] = {0}, fondo[ONDA_COLUMNAS] = {0};
    if (!e->sm || e->sm->frames < 2 || !e->sm->analisis || !e->sm->analisis->onda) {
        o->valida = 0;             /* no recording: everything blank */
        memset(o->glifo, 0, sizeof o->glifo);
        memset(o->gris, 0, sizeof o->gris);
    } else {
        columnas(o, e);
        escena(e, marcas, fondo);
    }
    for (unsigned x = 0; x < ONDA_GLIFOS; x++) valores[x] = rcu_wave_atlas_value(o->glifo[x], ONDA_TIRA_GLIFO);
    for (unsigned k = 0; k < ONDA_FONDOS; k++)
        valores[ONDA_GLIFOS + k] = rcu_wave_atlas_value(fondo[2 * k] * 49 + fondo[2 * k + 1], ONDA_TIRA_FONDO);
    for (unsigned x = 0; x < ONDA_MARCAS; x++)
        valores[ONDA_GLIFOS + ONDA_FONDOS + x] = rcu_wave_atlas_value(marcas[x], ONDA_TIRA_MARCA);
    for (unsigned k = 0; k < ONDA_GRISES; k++)
        valores[ONDA_GLIFOS + ONDA_FONDOS + ONDA_MARCAS + k] = rcu_wave_atlas_value(o->gris[k], ONDA_TIRA_GRIS);
}
