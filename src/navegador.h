/* File browser: the listing of a folder, the chosen row and the preview.
 *
 * Three threads touch it, each in its own part:
 *  - The setters may arrive on the audio thread. They only move the chosen row and the
 *    top of the list, and note down orders; no locks, no memory and no disk.
 *  - Idle handles the orders (nav_atiende): it reads the folder, asks the worker for the load or the
 *    preview and leaves the message written. It is the only one that changes the list.
 *  - The getters read the published list.
 * The ordering, the limits and the messages are those of RE:CUE 0.5.1. */
#ifndef RECUE_NAVEGADOR_H
#define RECUE_NAVEGADOR_H
#include "estado.h"

struct Trabajos;

enum { NAV_B_ABRIR, NAV_B_SUBIR, NAV_B_ANTERIOR, NAV_B_SIGUIENTE };

void nav_inicia(Estado *e);

/* Gestures. */
void nav_elige(Estado *e, float valor);             /* row by position, 0..1 */
void nav_paso(Estado *e, int sentido);              /* one row up or down */
void nav_boton(Estado *e, unsigned cual, float valor);   /* toggles: each change is a press (SUBIR, only on the way down) */
void nav_lugar(Estado *e, unsigned cual);           /* ROOT, MEDIA, MOUNTS, PROJECT */
void nav_lista(Estado *e, float valor, int modal);  /* finger on the list: tap, double tap or swipe */
void nav_prueba(Estado *e, int suena);              /* PREVIEW */

/* What is shown. */
float nav_valor_fila(Estado *e);
float nav_valor_boton(const Estado *e, unsigned cual);
int nav_resaltada(Estado *e, unsigned fila);
void nav_texto_fila(Estado *e, int fila, char *d, size_t cap);     /* fila < 0: the chosen one */
void nav_texto_indice(Estado *e, char *d, size_t cap);
void nav_texto_ruta(Estado *e, char *d, size_t cap);
void nav_texto_aviso(Estado *e, char *d, size_t cap);
/* The full path of the chosen audio file, or "" if no row is chosen or it is a folder. */
void nav_ruta_elegida(Estado *e, char *d, size_t cap);

/* Idle turn. */
void nav_atiende(Estado *e, struct Trabajos *t);
void nav_dice(Estado *e, const char *aviso);

/* What is saved with the project: where the browser was. It is not recovered on restore: the browser
 * always opens in MEDIA (by design); the state format does not change. */
void nav_guarda(Estado *e, char ruta[NAV_RUTA], uint32_t *fila, uint32_t *tope);
void nav_restaura(Estado *e);

#endif
