/* Stems: the worker that separates the active recording into four parts (VOCALS, MELODY, BASS and DRUMS) and
 * prepares the mix that plays, plus what the STEMS page asks, warns about and shows.
 *
 * Where the parts live, as in 0.5.1 (by design):
 *   - While working, in Stems/ in the working folder. That copy is deleted when the last instance using
 *     it lets go of it, and whatever is left after a power-off is swept at start-up.
 *   - When the project is saved, in a file next to the audio: <audio>.recue-r-stems, with its own versioned
 *     header and, after it, the separator's parts file as is. On load they are retrieved from there.
 *     Files from other versions are neither read nor overwritten.
 *
 * The separator is that of RE:CUE 0.5.1, as is (src/stems/). This module only decides when it is called and
 * what is done with what it returns. The mix reaches the engine, the variants and the export through
 * muestra_pcm(): none of the three knows there are stems.
 *
 * When separation happens, as in 0.5.1:
 *   - On opening an audio file from BROWSER its saved parts are looked up. If they are there, they are retrieved
 *     and announced (Stems loaded). If not, it asks: Yes prepares them without taking over the screen; No leaves it for later.
 *   - After a No, touching a STEMS control warns that they have to be prepared and shows the requested change
 *     without applying it. No discards it; Yes prepares them without taking over the screen and applies the change.
 *   - On opening a project (restored state) nothing is asked: the saved parts are retrieved, and if the
 *     project plays through stems and they are missing, they are prepared without taking over the screen.
 *   - With the project open and no parts, touching a control prepares them taking over the screen: gestures
 *     are discarded and the physical pads that already have a slice keep sounding.
 *
 * The worker and every thread it creates run at the lowest priority, and only at that priority
 * may they also use core 0 (stems_hilo.h). It does not call the host; it leaves its results in the state and
 * in the sample. */
#ifndef RECUE_STEMS_H
#define RECUE_STEMS_H
#include "estado.h"
#include "trabajos.h"

enum { STEMS_REPOSO, STEMS_SEPARA, STEMS_MEZCLA, STEMS_FONDO };
enum { STEMS_CONTROLES = 3 * STEMS };       /* ON, SOLO and LEVEL of each part, in that order */

typedef struct Stems {
    Estado *estado;
    Trabajos *trabajos;
    uint32_t *aviso;            /* set by whoever changes what the view shows */
    pthread_t hilo;
    int en_marcha;
    uint32_t parar;
    uint32_t fase;              /* STEMS_*: what the worker is doing now */
    uint32_t avance;            /* fraction separated (float) */
    uint32_t error;             /* why the last separation failed (separator code), or 0 */
    uint64_t error_epoca;       /* the recording it failed for: with another one it tries again */
    uint64_t vista_epoca;       /* the last recording the worker looked at on arrival */
    const Muestra *de;          /* the recording being worked on. Worker only */
    uint64_t guardado_fallo;    /* the recording whose stems could not be written next to its audio on save */
    /* What BROWSER anticipates about the selected entry. Idle only, except the notice, which others read. */
    char elegida[MUESTRA_RUTA];
    uint32_t elegida_lista;
    uint32_t aviso_elegida;     /* 0 nothing, 1 no saved stems, 2 file found, 3 ready, 4 checked on load */
} Stems;

int stems_arranca(Stems *s, Estado *estado, Trabajos *trabajos, uint32_t *aviso);
void stems_para(Stems *s);
/* Releases the stems a recording holds: its parts and its mix. Called by muestra_libera. */
void stems_olvida(Muestra *m);

/* On saving the project (effGetChunk): leaves the stems of the loaded recording in a file next to its
 * audio, as 0.5.1 does, and waits until it is written (by design: the only time the interface waits
 * for the stems). If they are already written it does nothing. 0 if it could not: STEMS DISK ERROR is shown. */
int stems_guarda(Stems *s);
/* From the idle: `ruta` is the audio file selected in BROWSER ("" if none). It checks, only when it changes,
 * whether it has stems saved next to it. Never from a getter. */
void stems_mira_elegida(Stems *s, const char *ruta);
/* What BROWSER anticipates: "", NO SAVED STEMS, STEMS FILE FOUND, STEMS READY or CHECK STEMS ON LOAD. */
const char *stems_aviso_elegida(const Stems *s);

/* --- gestures (from setParameter, between estado_entra and estado_sale) --- */
/* A STEMS control: `cual` from 0 to 11 (four ON, four SOLO and four LEVEL). */
void stems_gesto(Stems *s, unsigned cual, float v);
/* Yes or No to the question and to the warnings. */
void stems_boton(Stems *s, int si);

/* --- what is shown (from getters and texts, between estado_entra and estado_sale) --- */
/* What a control shows: its value, or the requested change while the warning is on screen. */
float stems_valor(const Stems *s, unsigned cual);
/* 0 nothing, 1 the question on load, 2 "Stems loaded", 3 the warning that preparation is needed. */
unsigned stems_dialogo(const Stems *s);
/* The percentage of a preparation that does not take over the screen, or -1 if there is none to show. */
int stems_porcentaje(const Stems *s);
/* The status line, with the wording of RE:CUE 0.5.1. `m`: the active recording. */
const char *stems_dice(const Stems *s, const Muestra *m);
/* The same, with the percentage when the separation owns the screen: what the STEMS page shows. */
void stems_texto_estado(const Stems *s, const Muestra *m, char *destino, size_t cap);
/* What the wait screen says while a separation owns it. Returns 0 if none does. */
int stems_texto_espera(const Stems *s, char *destino, size_t cap);
/* The fraction done of the separation or preparation in progress. */
float stems_avance(const Stems *s);

#endif
