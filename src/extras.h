/* Extras: the export, on the instrument's side.
 *
 * The Extras buttons only note down an order in the state, without locks (a setter may arrive on
 * the audio thread). A dedicated service picks it up every 20 ms: it takes the snapshot of the instrument and
 * hands it to the export session (exporta.h), which writes in its worker. While the Extras
 * dialog is open, no gesture changes the work. The same service provides the current snapshot when
 * another instance's Bounce asks for it to export without SAVE.
 *
 * Nothing here calls the host or runs in the audio thread: whatever changes stays in the state and the idle
 * publishes it. The only read from the host is the project path on restore, done by the plugin shell (armazon.c).
 */
#ifndef RECUE_EXTRAS_H
#define RECUE_EXTRAS_H
#include "estado.h"
#include "exporta.h"
#include "motor.h"
#include "trabajos.h"
#include <pthread.h>

typedef struct Extras {
    Estado *estado;
    Trabajos *trabajos;
    const Motor *motor;
    uint32_t *aviso;            /* the plugin shell's: the page is rebuilt on the next idle */
    void *sesion;
    pthread_t hilo;
    int con_hilo;
    uint32_t parar;
    uint32_t caja;              /* the last thing the service saw in the dialog: if it changes, the page is rebuilt */
    uint32_t fotos;             /* snapshots not yet released: closing waits for them */
    uint32_t invalidado;        /* restored inside a call to the host: the service zeroes the context */
    /* The project context. Saving, restoring and the service touch it, under this lock. */
    pthread_mutex_t contexto;
    unsigned char identidad[EXP_HUELLA];    /* fingerprint of the last saved or restored state */
    unsigned ventana;                       /* service turns left watching the save */
    unsigned char *copia, *trabajo;         /* two states of estado_bytes(): a scratch one and the current work */
} Extras;

int extras_arranca(Extras *x, Estado *e, Trabajos *t, const Motor *m, uint32_t *aviso);
/* Before the workers (trabajos.h) are stopped: withdraws whatever is pending, waits for the export worker and for no
 * snapshot of this instance to remain in another's hands. */
void extras_para(Extras *x);

/* An Extras button (EXP_PROGRAM to EXP_NO, or EXP_RUTA). No locks: only what the dialog lets you press counts. */
void extras_boton(Extras *x, unsigned boton);
void extras_texto(Extras *x, int cual, char *destino, size_t cap);
/* What the dialog shows now (EXP_REPOSO to EXP_MENSAJE): from the same place as its text and as what
 * it lets you press, so that the three go together. */
unsigned extras_dialogo(const Extras *x);

/* The host asks for the state (a SAVE, the autosave or the MPC on its own): it is marked, the instance remembers
 * the mark, its fingerprint is noted and, if a job is waiting, the snapshot is left. `trozo` is the state just
 * written. */
void extras_guarda(Extras *x, void *trozo, size_t bytes);
/* The host restores a state. `proyecto` is what the host says it is loading (or NULL).
 * `anidado`: it arrives inside a call to the host; it is only noted and the service does the rest. */
void extras_restaura(Extras *x, const void *trozo, size_t bytes, const char *proyecto, int anidado);

#endif
