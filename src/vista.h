/* View: the only thing that publishes to the host, and only from idle.
 *
 * On each turn it looks at the state, works out what the page shows and compares
 * it with the last thing it told the host:
 *  - if the waveform columns changed (or a notification is pending), it asks for
 *    the page to be rebuilt: a 42, at most one per idle;
 *  - if what an input parameter shows changed (one the host writes: a button,
 *    a knob, the wheel, a Q-Link), or a relative knob has to go back to centre, also
 *    a 42: an input parameter is never notified;
 *  - if only the markers, the backgrounds, a text or an image changed (display-only
 *    parameters), it notifies those parameters, 9 per idle at most; the ones that do not
 *    fit go in the next idle, always with their value at that moment;
 *  - if there are more than fit in two idles (more than 18), it does not spread them out:
 *    a 42, so that the screen is complete within 100 ms;
 *  - if nothing visible changed, it says nothing.
 */
#ifndef RECUE_VISTA_H
#define RECUE_VISTA_H
#include "onda.h"
#include "parametros.h"

enum { CAMBIOS_POR_IDLE = 9, TEXTO_MAX = 48 };

/* Relative knobs: their value is always the centre, and every host notification that is not the centre is a step.
 * The host keeps its own copy of the value and moves it with each detent. If it is not told that the
 * knob has gone back to centre, the copy reaches an end: turning that way stops notifying and
 * turning the other way takes a while to have any effect. RE:CUE 0.5.1 told it with a 42 after each step, and
 * so does this: the setter records the knob in Estado.descentrados and the view asks for a 42 in idle, which
 * makes the host read it again. A change notification will not do: the host is writing it. */
static const int VISTA_RELATIVOS[] = {P_LISTA_Q, P_Q_START, P_Q_END, P_Q_TUNE, P_Q_KEY, P_RUEDA};
enum { VISTA_N_RELATIVOS = sizeof VISTA_RELATIVOS / sizeof *VISTA_RELATIVOS };

/* The three drag strips of the waveform (P_ONDA_CUERPO, P_ONDA_START and P_ONDA_END) are sliders that
 * the host returns to 0 when the finger lifts (ResetOnGestureEnd). The host keeps its own copy of these too,
 * and the finger adds its travel to it: with the copy at 0, the left end, dragging left
 * sends nothing, and the waveform stops responding in that direction until something makes the values be reread.
 * RE:CUE 0.5.1 asked for a 42 about twenty times a second and the copy went back by itself to what the strip says
 * at rest (its marker on screen); here, with everything stopped, nothing is published. That is why the setter records in
 * Estado what the host writes to each strip, and the view asks for a 42 in idle as soon as the strip no longer
 * says that same value: the gesture has ended and it goes back to rest. A change notification will not do: the host is
 * writing it. While the finger is dragging, the strip says what the host wrote and nothing is requested. */
enum { VISTA_FRANJAS = 3 };

/* What the view needs from whoever hosts it (the plugin shell). */
typedef struct {
    void *de;
    float (*valor)(void *de, int i);            /* current value of a parameter */
    void (*texto)(void *de, int i, char *d);    /* its text, TEXTO_MAX at most */
    void (*cambio)(void *de, int i, float v);   /* notifies the host that a parameter changed */
    void (*pagina)(void *de);                   /* asks the host to rebuild the page */
} VistaHost;

typedef struct {
    Onda *onda;
    uint32_t dibujo[ONDA_VALORES];              /* the waveform of the last idle (float); the getters read it */
    float valor[P_TOTAL];
    uint32_t firma[P_TOTAL], dicho[P_TOTAL];    /* what there is and the last thing the host was told */
    unsigned char visible[P_TOTAL];             /* the page shows it */
    unsigned char entrada[P_TOTAL];             /* the host writes it: it is never notified of it */
    uint32_t descentrados;                      /* relative knobs the host has to read again */
    uint32_t franjas;                           /* waveform strips the host has written since the last 42 */
} Vista;

int vista_inicia(Vista *v);
void vista_cierra(Vista *v);
/* One idle turn. `entera`: a notification is pending and the page is rebuilt no matter what. */
void vista_idle(Vista *v, Estado *e, const VistaHost *h, int entera);
/* Value of a waveform parameter (index within the waveform, 0 to ONDA_VALORES − 1). */
static inline float vista_onda(const Vista *v, unsigned k) { return e_f(&v->dibujo[k]); }
uint32_t vista_huella(const char *texto);

#endif
