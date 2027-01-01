/* Saving and restoring the state. It is kept apart from the model (estado.c) because it is not on the audio
 * path: the host calls it from its UI thread, and restoring reads a folder. */
#include "estado.h"
#include "identidad.h"
#include "muestra.h"
#include "navegador.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* --- saving and restoring ------------------------------------------------
 * Own format, in the machine's byte order (ARM and x86 are little-endian).
 * Version 3 appends the stamp of the save at the end; earlier versions are not read, nor are
 * the formats of RE:CUE 0.5.1. */
typedef struct {
    uint32_t magia, version, bytes, reservado;
    char ruta[RUTA_MAX];
    float start[PADS], end[PADS], level[PADS], tune[PADS], key[PADS];
    uint32_t asignado[PADS], fin[PADS], color[PADS];
    float fx[PADS][FX_N];
    uint32_t seleccion, mono, sync, gate, tono, bpm_corregido;
    uint32_t favoritos, deteccion;
    uint32_t stems_activo, stems_on, stems_solo;
    float stems_nivel[STEMS];
    /* Where the browser was. */
    char nav_ruta[NAV_RUTA];
    uint32_t nav_fila, nav_tope;
    /* The stamp of this save (estado_marca). */
    unsigned char marca[ESTADO_MARCA];
} Trozo;


size_t estado_bytes(void) { return sizeof(Trozo); }

size_t estado_guarda(Estado *e, void *destino)
{
    Trozo *t = destino;
    memset(t, 0, sizeof *t);
    t->magia = RECUE_UID;
    t->version = RECUE_VERSION_ESTADO;
    t->bytes = sizeof *t;
    const Muestra *sm = estado_muestra(e);
    snprintf(t->ruta, RUTA_MAX, "%s", sm ? sm->ruta : e->ruta);
    nav_guarda(e, t->nav_ruta, &t->nav_fila, &t->nav_tope);
    for (unsigned p = 0; p < PADS; p++) {
        const EstadoPad *pad = &e->pad[p];
        t->start[p] = e_f(&pad->start);
        t->end[p] = e_f(&pad->end);
        t->level[p] = e_f(&pad->level);
        t->tune[p] = e_f(&pad->tune);
        t->key[p] = (pasos_key(e_f(&pad->key)) + 12) / 24.f;   /* as restoring leaves it: saving and reopening gives the same bytes */
        t->asignado[p] = e_u(&pad->asignado);
        t->fin[p] = e_u(&pad->fin);
        t->color[p] = e_u(&pad->color);
        for (int k = 0; k < FX_N; k++) t->fx[p][k] = e_f(&pad->fx[k]);
    }
    t->seleccion = e_u(&e->seleccion);
    t->mono = e_u(&e->mono);
    t->sync = e_u(&e->sync);
    t->gate = e_u(&e->sostener) == 0;
    t->tono = e_u(&e->tono);
    t->bpm_corregido = e_u(&e->bpm_corregido) & 0xffffu;
    t->favoritos = e_u(&e->favoritos) & 0xffffu;
    t->deteccion = e_u(&e->deteccion);
    t->stems_activo = e_u(&e->stems_activo) != 0;
    t->stems_on = e_u(&e->stems_on) & ((1u << STEMS) - 1);
    t->stems_solo = e_u(&e->stems_solo) & ((1u << STEMS) - 1);
    for (unsigned k = 0; k < STEMS; k++) t->stems_nivel[k] = e_f(&e->stems_nivel[k]);
    return sizeof *t;
}

int estado_valida(const void *trozo, size_t bytes)
{
    const Trozo *t = trozo;
    /* A single version: the current one. There are no readers for earlier versions. */
    if (!t || bytes != sizeof *t || t->magia != RECUE_UID || t->bytes != bytes) return 0;
    if (t->version != RECUE_VERSION_ESTADO) return 0;
    if (!memchr(t->nav_ruta, 0, NAV_RUTA) || t->nav_fila >= NAV_MAX || t->nav_tope >= NAV_MAX) return 0;
    if (t->reservado) return 0;
    if (!memchr(t->ruta, 0, RUTA_MAX)) return 0;
    for (unsigned p = 0; p < PADS; p++) {
        if (!isfinite(t->start[p]) || !isfinite(t->end[p]) || !isfinite(t->level[p]) || !isfinite(t->tune[p]) || !isfinite(t->key[p])) return 0;
        if (t->asignado[p] > 1 || t->fin[p] > FIN_SIGUIENTE) return 0;
        for (int k = 0; k < FX_N; k++)
            if (!isfinite(t->fx[p][k]) || t->fx[p][k] < 0 || t->fx[p][k] > 1) return 0;
    }
    if (t->seleccion >= PADS || t->mono > 1 || t->sync > 1 || t->gate > 1 || t->tono > 0xffffu) return 0;
    if (t->bpm_corregido && (t->bpm_corregido < 2000 || t->bpm_corregido > 30000)) return 0;
    if (t->favoritos > 0xffffu || t->deteccion >= DETECCIONES) return 0;
    if (t->stems_activo > 1 || t->stems_on >= 1u << STEMS || t->stems_solo >= 1u << STEMS) return 0;
    for (unsigned k = 0; k < STEMS; k++)
        if (!isfinite(t->stems_nivel[k]) || t->stems_nivel[k] < 0 || t->stems_nivel[k] > 1) return 0;
    return 1;
}

const char *estado_ruta_de(const void *trozo) { return ((const Trozo *)trozo)->ruta; }

void estado_marca(void *trozo, const unsigned char marca[ESTADO_MARCA]) { memcpy(((Trozo *)trozo)->marca, marca, ESTADO_MARCA); }

const unsigned char *estado_marca_de(const void *trozo) { return ((const Trozo *)trozo)->marca; }

void estado_trabajo(const void *trozo, void *destino)
{
    Trozo *t = destino;
    memmove(t, trozo, sizeof *t);
    t->seleccion = 0;
    memset(t->nav_ruta, 0, sizeof t->nav_ruta);
    t->nav_fila = t->nav_tope = 0;
    memset(t->marca, 0, sizeof t->marca);
}

void estado_restaura(Estado *e, const void *trozo)
{
    const Trozo *t = trozo;
    e_pon(&e->toque_pad, 0);        /* a touch the engine had not picked up yet belonged to the previous job */
    e_pon(&e->rejilla_abajo, 0);
    e_pon(&e->rejilla_golpes, 0);
    e_pon(&e->rejilla_sueltas, 0);
    e_pon(&e->sostener, t->gate ? 0 : 0xffffu);
    for (unsigned p = 0; p < PADS; p++) {
        EstadoPad *pad = &e->pad[p];
        e_pon(&pad->color, t->color[p]);
        e_pon(&pad->fin, t->fin[p]);
        e_pon_f(&pad->start, limita01(t->start[p]));
        e_pon_f(&pad->end, limita01(t->end[p]));
        e_pon_f(&pad->level, limita01(t->level[p]));
        e_pon_f(&pad->tune, limita01(t->tune[p]));
        e_pon(&pad->asignado, t->asignado[p]);
        for (int k = 0; k < FX_N; k++) e_pon_f(&pad->fx[k], t->fx[p][k]);
        e_pon_f(&pad->key, (pasos_key(t->key[p]) + 12) / 24.f);
    }
    e_pon(&e->mono, t->mono);
    e_pon(&e->tono, t->tono);
    e_pon(&e->sync, t->sync);
    e_pon(&e->seleccion, t->seleccion);
    e_pon(&e->bpm_corregido, t->bpm_corregido);
    e_pon(&e->favoritos, t->favoritos);
    e_pon(&e->deteccion, t->deteccion);
    e_pon(&e->stems_activo, t->stems_activo);
    e_pon(&e->stems_on, t->stems_on);
    e_pon(&e->stems_solo, t->stems_solo);
    for (unsigned k = 0; k < STEMS; k++) e_pon_f(&e->stems_nivel[k], t->stems_nivel[k]);
    e_pon(&e->stems_flujo, FLUJO_REPOSO);       /* an opened project does not ask about the stems */
    e_pon(&e->stems_repasa, 1);
    e_pon(&e->cancela_suelta, 1);
    nav_restaura(e);        /* opens in MEDIA; what was saved of the browser is not recovered */
}
