/* Audio engine: pads, voices, FX, SYNC and tempo.
 *
 * Runs on the audio thread. It reads the state model and leaves in it what
 * changes (selection, new slices, position of the song playback). It never calls
 * the host, does not allocate memory and does not wait for any other thread.
 */
#ifndef RECUE_MOTOR_H
#define RECUE_MOTOR_H
#include "estado.h"
#include "fx.h"
#include "muestra.h"
#include "variantes.h"
#include "mpc_vst2_abi.h"

enum { MOTOR_GOLPES = 64, MOTOR_FLANCOS = 128 };

typedef struct {
    FxVoz fx;
    double pos;
    int sonando;
    float velocidad;
    uint32_t serie;
    Variante *variante;
    unsigned ranura;            /* the slot it uses to read from a variant on disk */
    unsigned fundido;           /* samples of fade left after changing variant or mix, or recovering a window */
    uint32_t mezcla;            /* serial of the stems mix playing in the voice (0: the loaded audio) */
    float ultima_l, ultima_r;   /* its last output, before the FX */
    const Muestra *duena;
    uint64_t epoca;
} Voz;

typedef struct {
    int desplazamiento, pad, velocidad, en_vivo;
} Golpe;

/* Selection on release: a sequenced note does not move the selection; a
 * press by the musician with the sequencer running moves it on release. */
typedef struct {
    unsigned char canal, pad, baja, apta;
} Flanco;
typedef struct {
    Flanco flancos[MOTOR_FLANCOS];
    unsigned cuenta, admitidos, bloque;
} EntradaSuelta;
typedef struct {
    unsigned fondo, bloque_inicio;
    uint32_t billete;
} TeclaSuelta;
typedef struct {
    TeclaSuelta teclas[16][PADS];   /* MIDI channel, pad */
    uint32_t serie, ultima_seleccion;
    unsigned activas, dudosa;
} PadsSueltos;

typedef struct Motor {
    Estado *estado;
    double frecuencia;
    Voz voces[PADS];
    FxPlan planes[PADS];
    unsigned char neutro[PADS], pendiente[PADS], suelta[PADS];
    float fin_bloque[PADS];
    /* Song playback. */
    double pos_escucha;
    int escucha;
    uint32_t serie_escucha, serie, edicion_escucha;
    unsigned fundido_escucha;
    float ultima_l, ultima_r;
    uint32_t mezcla_bloque;     /* serial of the stems mix read at the start of the block */
    uint32_t mezcla_escucha;    /* the one playing in the song playback the last time it output */
    /* Browser preview. */
    double pos_prueba;
    uint32_t prueba_sonando;    /* the request that is playing */
    /* MIDI input of the block. */
    Golpe golpes[MOTOR_GOLPES];
    int n_golpes;
    EntradaSuelta entrada;
    PadsSueltos sueltos;
    unsigned perdida;
    TempoHost tempo;            /* last good reading */
} Motor;

void motor_inicia(Motor *m, Estado *estado);
void motor_frecuencia(Motor *m, double hz);
void motor_eventos(Motor *m, const struct VstEvents *eventos);
void motor_bloque(Motor *m, float *izquierda, float *derecha, int frames);

#endif
