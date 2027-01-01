/* The waveform of the page, as a replaceable piece.
 *
 * The view gives it a scene (which stretch is visible and what is in it) and it returns
 * the values of its parameters, which the host turns into a picture with the skin.
 * This interface is all the view knows about how the waveform is drawn: another
 * piece (precomputed surfaces, for example) can replace it by implementing
 * the same thing and changing its part of the skin.
 *
 * Current piece (onda_glifos.c), in the style of AIR:
 *   416 glyphs   one per 3 px column, with both heights and the common colour: what is heard (the stem
 *                mix if one is set; otherwise, the loaded audio)
 *   104 backgrounds   the cue backgrounds, in pairs of 6 px columns
 *   208 markers  a separate layer: cuts, playheads and the edit point
 *   208 greys    behind the glyphs, the loaded audio in 6 px columns with both heights, like the
 *                grey waveform of STEMS in 0.5.1: what the mix turns off shows grey. It is in LIVE, EDIT and STEMS
 *                (by design; in 0.5.1 only in STEMS)
 */
#ifndef RECUE_ONDA_H
#define RECUE_ONDA_H
#include "camara.h"
#include "estado.h"

enum {
    ONDA_COLUMNAS = 208,
    ONDA_GLIFOS = 2 * ONDA_COLUMNAS, ONDA_FONDOS = ONDA_COLUMNAS / 2, ONDA_MARCAS = ONDA_COLUMNAS,
    ONDA_GRISES = ONDA_COLUMNAS,
    ONDA_VALORES = ONDA_GLIFOS + ONDA_FONDOS + ONDA_MARCAS + ONDA_GRISES,
    /* Frames in each strip of the skin. */
    ONDA_TIRA_GLIFO = 16 * 32 * 32, ONDA_TIRA_FONDO = 49 * 49, ONDA_TIRA_MARCA = 256, ONDA_TIRA_GRIS = 32 * 32
};

struct Muestra;

typedef struct {
    const struct Muestra *sm;       /* NULL: there is no recording and the waveform stays blank */
    Ventana v;
    unsigned seleccion;
    uint32_t asignados, sonando;    /* masks; bit 16 of `sonando` is the song audition */
    unsigned lider;                 /* the last thing that started playing: a pad, or 16 for the audition */
    unsigned color[PADS];           /* 0 to 15, from the cut palette */
    float start[PADS], fin[PADS];   /* fractions of the recording; fin 1 = open cut */
    double cabeza[RANURAS];         /* sample each playing voice is at */
    double edicion;                 /* edit point, in samples */
} Escena;

typedef struct Onda Onda;

Onda *onda_crea(void);
void onda_destruye(Onda *o);
/* Leaves in `valores` the ONDA_VALORES values (0 to 1) of the scene: glyphs, backgrounds, markers and greys, in that order. */
void onda_dibuja(Onda *o, const Escena *e, float *valores);
/* The first ONDA_GLIFOS values and the last ONDA_GRISES ones are the waveform itself: they only change when
 * the visible stretch, the recording or the stem mix changes, and then the whole page is rebuilt. The rest
 * is notified value by value. */

#endif
