/* Waveform camera: which stretch of the recording is visible.
 *
 * The position is kept in samples (the centre of the view) and the visible stretch
 * is expressed with integers: it starts at b/d and lasts s/d samples, with d a power
 * of two. The bounds of each cell are computed in whole samples, with no
 * floating-point divisions; rounding to pixels happens only when drawing.
 */
#ifndef RECUE_CAMARA_H
#define RECUE_CAMARA_H
#include <stdint.h>

enum { ZOOM_MAXIMO = 16, VISTA_MINIMA = 208 };

typedef struct {
    int64_t b, s, d;        /* start = b/d, duration = s/d (samples) */
    uint32_t frames;
} Ventana;

/* With no zoom the whole recording is visible. With zoom, the view lasts frames / 2^zoom
 * (208 samples at least) and is centred on `centro`, even if it sticks out past one end. */
static inline Ventana ventana_de(uint32_t frames, unsigned zoom, uint32_t centro)
{
    Ventana v = {0, frames, 1, frames};
    if (!frames || !zoom) return v;
    if (zoom > ZOOM_MAXIMO) zoom = ZOOM_MAXIMO;
    int64_t z = (int64_t)1 << zoom, minimo = frames < VISTA_MINIMA ? frames : VISTA_MINIMA;
    if ((int64_t)frames < minimo * z) {
        v.d = 2;
        v.s = 2 * minimo;
        v.b = 2 * (int64_t)centro - minimo;
    } else {
        v.d = 2 * z;
        v.s = 2 * (int64_t)frames;
        v.b = 2 * z * (int64_t)centro - (int64_t)frames;
    }
    return v;
}

static inline double ventana_principio(const Ventana *v) { return (double)v->b / (double)v->d; }
static inline double ventana_duracion(const Ventana *v) { return (double)v->s / (double)v->d; }
static inline int ventana_se_mueve(const Ventana *v) { return v->frames && v->s < v->d * (int64_t)v->frames; }

static inline int64_t division_baja(int64_t a, int64_t b) { return a / b - (a % b < 0); }

/* Samples [a, b) of cell x out of `columnas`. Returns 0 if it falls outside the recording. */
static inline int ventana_celda(const Ventana *v, unsigned x, unsigned columnas, uint32_t *a, uint32_t *b)
{
    int64_t divisor = v->d * (int64_t)columnas;
    int64_t primero = v->b * (int64_t)columnas + v->s * (int64_t)x, ultimo = primero + v->s;
    if (ultimo <= 0 || primero >= (int64_t)v->frames * divisor) return 0;
    int64_t desde = primero <= 0 ? 0 : primero / divisor, hasta = ultimo / divisor;
    if (hasta > (int64_t)v->frames) hasta = v->frames;
    if (hasta <= desde) hasta = desde + 1;
    *a = (uint32_t)desde;
    *b = (uint32_t)hasta;
    return 1;
}

/* Column, out of `columnas`, that a sample falls in; -1 if it is not visible. */
static inline int ventana_columna(const Ventana *v, int64_t frame, unsigned columnas)
{
    int64_t en = frame * v->d - v->b;
    if (en < 0 || en >= v->s) return -1;
    return (int)(en * (int64_t)columnas / v->s);
}


/* --- the camera in the state, and the gestures that move it (camara.c) --- */
#include "estado.h"

/* New recording: full view, centred. */
void camara_nueva(Estado *e, unsigned frames);
Ventana camara_ventana(const Estado *e, const struct Muestra *sm);
/* Sample of the edit point; 0 if there is none. */
double camara_edicion(const Estado *e, const struct Muestra *sm);
void camara_zoom(Estado *e, const struct Muestra *sm, int pasos);
/* 1 for a moment after pressing ZOOM − (0) or + (1): what the button face shows. */
int camara_zoom_encendido(const Estado *e, int mas);
void camara_caras(Estado *e);
void camara_track(Estado *e, const struct Muestra *sm, int activo);
/* The finger is moving the waveform right now. */
int camara_dedo(const Estado *e);
/* Follow step, once per idle: with TRACK, the view goes to what is playing. */
void camara_sigue(Estado *e, const struct Muestra *sm);
/* A pad hit or the audition starts: with TRACK, the view goes back to what is playing. */
void camara_arranca(Estado *e);
/* Moves one edge of the cut to sample `en` and takes the view to it. */
void camara_borde(Estado *e, const struct Muestra *sm, unsigned pad, int fin, double en);
/* Nudge of the selected pad's edge. resolucion: 1 fine (depending on the zoom), 2 one second. */
void camara_empuja(Estado *e, const struct Muestra *sm, int fin, int resolucion, double pasos);
/* END of a cut: equal to or earlier than START leaves it open to the end. */
void corte_pon_end(Estado *e, const struct Muestra *sm, unsigned pad, float end);
void camara_rueda(Estado *e, const struct Muestra *sm, float valor);
/* zona: 0 body, 1 START strip, 2 END strip. */
void camara_franja(Estado *e, const struct Muestra *sm, unsigned zona, float valor);
float camara_valor_franja(const Estado *e, const struct Muestra *sm, unsigned zona);
void camara_suelta(Estado *e);
void camara_a_corte(Estado *e, const struct Muestra *sm, unsigned pad, int al_fin);
void camara_selecciona(Estado *e, const struct Muestra *sm, unsigned pad, int cambia);

#endif
