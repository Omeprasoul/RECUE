/* State model: the single source of truth.
 *
 * The audio engine reads it, the workers publish results to it and the view
 * shows it to the host from idle. Each field is a 32-bit word that is
 * read and written atomically; no thread waits for another.
 *
 * What is saved is everything a reopened project has to recover: the 16 pads,
 * the selection, the stars, the modes, SYNC, the corrected BPM, the search
 * criterion and the stems mix. The rest (position, commands, host
 * tempo) lives here but is not saved.
 *
 * Who writes what:
 *  - What is saved: the setters (the MPC calls them from the audio thread,
 *    between blocks, or from the UI thread) and restore. Word by word.
 *  - Commands for the engine: whoever gives them adds them up and the engine collects them.
 *  - Position, PLAY, playheads and selection on release: the engine.
 *  - Tempo: the plugin shell, from the audio thread.
 *  - The active recording: the load worker sets it and withdraws it; the engine
 *    looks at it inside its block and the others between estado_entra and estado_sale.
 * Nothing that is visible changes because an audio block went by: only when what
 * it shows changes. The view can compare with the last thing it published.
 */
#ifndef RECUE_ESTADO_H
#define RECUE_ESTADO_H
#include <errno.h>
#include <semaphore.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

enum { PADS = 16, RANURAS = 17, RANURA_CANCION = 16 };
enum { FX_HIGH, FX_MID, FX_LOW, FX_FILTER, FX_ENV, FX_ATTACK, FX_RELEASE, FX_N };
enum { FIN_MANUAL, FIN_EOF, FIN_SIGUIENTE };
enum { RUTA_MAX = 1024 };
enum { STEMS = 4 };
enum { ESTADO_MARCA = 16 };
enum { DETECCION_MIX, DETECCION_ATTACKS, DETECCION_LOWS, DETECCION_HIGHS, DETECCION_TEXTURE, DETECCIONES };

struct Muestra;

static inline uint32_t e_u(const uint32_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void e_pon(uint32_t *p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline uint32_t e_cambia(uint32_t *p, uint32_t v) { return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL); }
static inline float e_f(const uint32_t *p)
{
    union { uint32_t u; float f; } x;
    x.u = e_u(p);
    return x.f;
}
static inline void e_pon_f(uint32_t *p, float f)
{
    union { uint32_t u; float f; } x;
    x.f = f;
    e_pon(p, x.u);
}
static inline float limita01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

typedef struct {
    uint32_t start, end, level, tune, key;  /* fractions (float); key = (semitones + 12) / 24 */
    uint32_t asignado, fin, color;
    uint32_t fx[FX_N];
} EstadoPad;

/* Tempo and transport of the project. Only the audio thread writes it: the plugin shell
 * asks for it at the start of each block. The others read it without blocking. */
typedef struct {
    uint32_t secuencia, bajo, alto, marcas, valido, conocido;
} EstadoTempo;

typedef struct {
    double bpm;
    uint32_t marcas;
    int valido;     /* the host gave a usable tempo */
    int conocido;   /* the host gave timing information */
} TempoHost;

/* Finger on the waveform. Only whoever delivers the parameter changes writes it; the
 * view reads `zona` and `valor`. */
typedef struct {
    uint32_t zona;              /* strip touched + 1; 0 = no finger */
    uint32_t valor;             /* last value received (float) */
    uint32_t arrastra;          /* the finger has already moved far enough to drag */
    uint32_t reloj;             /* when the last movement arrived (ms) */
    uint32_t pad, fin;          /* edge the finger is carrying: pad (PADS = none) and whether it is its END */
    uint64_t epoca;             /* recording it started on */
    double ancla_x, ancla, duracion;    /* initial contact: where, on which sample and with which view */
} Gesto;

enum { ETAPA_NADA, ETAPA_CARGA, ETAPA_BPM, ETAPA_TONALIDAD, ETAPA_ONDA, ETAPA_FINAL, ETAPA_MP3_LEE, ETAPA_MP3_DESCODIFICA,
       ETAPA_AUTODETECT, ETAPA_REVISION, ETAPAS };
enum { CARA_ZOOM_MENOS = 1, CARA_ZOOM_MAS = 2, CARA_BORRA_TODO = 4, CARA_MS = 140 };
/* The stems question and notices (stems.h): what is on screen or what has been answered. */
enum { FLUJO_REPOSO, FLUJO_MIRA, FLUJO_PREGUNTA, FLUJO_APLAZA, FLUJO_AVISA, FLUJO_CARGADOS, FLUJO_EMPIEZA, FLUJO_ACEPTA };
enum { DUENO_SUENA = 0, DUENO_EDICION = 1, DUENO_CORTE = 2 };
/* The instance's threads that sleep until they have work: each one has its bell (further down). */
enum { TIMBRE_PREPARA, TIMBRE_STEMS, TIMBRE_EXTRAS, TIMBRES };

/* Millisecond clock for things that stay on screen for a moment. It neither allocates nor waits. */
static inline uint32_t reloj_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000);
}

/* The file browser: used by navegador.c. The visible list is `listas[publicada]`; the other one
 * is the idle's draft. The limits are those of RE:CUE 0.5.1. */
enum { NAV_MAX = 192, NAV_NOMBRE = 96, NAV_RUTA = 384, NAV_FILAS = 8 };
typedef struct {
    char nombre[NAV_NOMBRE];
    int carpeta;
} NavEntrada;
typedef struct {
    char ruta[NAV_RUTA];
    char aviso[64];
    NavEntrada entradas[NAV_MAX];
    int n;
    unsigned generacion;        /* different on every publication: a double tap only counts within a single one */
} NavLista;
typedef struct {
    NavLista listas[2];
    uint32_t publicada;
    uint32_t lectores[2];
    uint32_t fila;              /* the chosen one */
    uint32_t tope;              /* first row in view */
    uint32_t ordenes;           /* what the idle still has to attend to (NAV_ORDEN_*) */
    uint32_t botones[4];        /* last value of OPEN, UP, PREVIOUS and NEXT (float) */
    uint32_t dedo;              /* last value of the finger on the list (float) */
    /* Only for whoever delivers the gestures. */
    float lista_abajo;
    int lista_arrastre, lista_origen;
    uint32_t toque_ms;
    uint32_t toque_entrada;     /* entry of the last single tap; 0 = none */
    uint32_t abre_entrada;      /* entry that a double tap asked to open */
} Navegador;

typedef struct Estado {
    EstadoPad pad[PADS];
    uint32_t seleccion;         /* selected pad, 0 to 15 */
    uint32_t mono;              /* 1 MONO, 0 POLY */
    uint32_t sync;
    uint32_t sostener;          /* 0xffff TRIGGER, 0 GATE */
    uint32_t tono;              /* mask: the pad's KEY and TUNE are applied */
    uint32_t bpm_corregido;     /* hundredths of a BPM; 0 = no correction */
    uint32_t favoritos;         /* mask: pads with a star; CLEAR ALL spares them */
    uint32_t deteccion;         /* AUTODETECT search criterion (DETECCION_*) */
    /* Stems mix, as the musician left it. */
    uint32_t stems_activo;      /* the recording plays through stems */
    uint32_t stems_on, stems_solo;      /* masks of STEMS bits */
    uint32_t stems_nivel[STEMS];        /* fractions (float) */

    /* Audition of the song. */
    uint32_t play;              /* what PLAY shows */
    uint32_t posicion;          /* fraction of the recording (float) */
    uint32_t edicion;           /* edit point: bits of the float | 0x80000000; 0 = none */
    uint32_t cursor_fijo;       /* the position does not follow the voices until the next hit */

    /* Waveform view. Not saved: every recording starts in the full view. */
    uint32_t zoom;              /* 0 to 16: the recording divided by 2^zoom is visible */
    uint32_t camara;            /* centre of the view at rest, in samples */
    uint32_t track;             /* TRACK: with zoom, the view follows what is playing */
    uint32_t dueno;             /* who drives the view with TRACK (DUENO_*) */
    uint32_t manual;            /* centre of the view with TRACK off: fraction of the recording (float) */
    uint32_t sigue;             /* sample being followed + 1; 0 = none */
    uint32_t centra;            /* pad + 1 chosen while something was playing: it is centred once everything goes quiet */
    uint32_t menu_tempo;        /* the LIVE tempo menu is open */
    uint32_t caras;             /* faces lit for a moment (CARA_*): the view turns them off when due, not the clock of whoever asks */
    uint32_t pulso_borra_todo;  /* when CLEAR ALL was pressed (ms) */
    uint32_t boton_borra;       /* last value of CLEAR: it acts on every change, like a toggle */
    uint32_t pulso_zoom[2];     /* when ZOOM − and + were pressed (ms) */
    uint32_t sonando, lider;    /* what is playing (mask; bit 16, the audition) and the last thing that started: the engine sets them */
    Gesto gesto;

    /* Commands for the engine: whoever gives them adds or sets, the engine collects them. */
    uint32_t toques_play, toques_inicio, orden_buscar;
    uint32_t panico, apagar, borrados, toque_pad;
    uint32_t rejilla_abajo, rejilla_golpes, rejilla_sueltas;
    uint32_t cancela_suelta;

    /* Extras: the export (extras.h). A button only records its command here, without locks, and the Extras
     * service collects it. While `extras_ocupado`, no gesture changes the work: the setters do
     * nothing and a pad plays if it has a cut, but it is neither selected nor created. */
    uint32_t extras_ocupado;    /* 1: a command has been requested; 2: attended. Goes back to 0 when the dialog closes */
    uint32_t extras_orden;      /* the button still to attend (EXP_*); 0 = none */
    uint32_t escritores;        /* setters that are inside: the export snapshot waits for them to leave */

    /* Commands for the load worker. A setter can arrive on the audio thread: it only
     * records the request here, without locks, and the worker collects it. */
    uint32_t pide_sorteo;       /* AUTODETECT presses still to attend: each one is a new draw */
    uint32_t pide_revision;     /* Re-detect BPM requested on the active recording */

    /* Browser and preview. */
    Navegador nav;
    uint32_t falta;             /* the project's recording is missing: the next one opened replaces it without touching the pads */
    struct Muestra *prueba;     /* beginning of an audio file from the browser, already read: the engine plays it */
    uint32_t prueba_pide;       /* odd: the preview is wanted. Each change of mind adds one */
    uint32_t prueba_lista;      /* request that `prueba` corresponds to */

    /* Source. */
    struct Muestra *activa;
    uint32_t etapa;             /* what the modal task is doing (ETAPA_*): what the wait screen says */
    uint32_t avance;            /* fraction of the stage done, when it is known (float) */
    uint32_t ocupado;           /* a modal task (load, cut search, tempo review) holds the source */
    /* Stems: what is not saved with the project (stems.h). */
    uint32_t stems_flujo;       /* FLUJO_*: the question or the notice that is on screen, or what was answered */
    uint32_t stems_pendiente;   /* the control touched while the separation is postponed: it is shown with the notice, not applied */
    uint32_t stems_pendiente_valor;     /* and the requested value (float) */
    uint32_t stems_espera;      /* a separation holds the screen: gestures are discarded and pads with a cut play */
    uint32_t stems_fondo;       /* the parts are being recovered or prepared without taking the screen */
    uint32_t stems_repasa;      /* a state has been restored: time to check again whether the recording has parts */
    uint32_t en_bloque;         /* odd while the engine is rendering */
    uint32_t lectores;          /* getters, setters and texts that are looking at the recording */
    EstadoTempo tempo;

    /* What the engine asks of the variant preparer. */
    uint32_t demanda;           /* pads with a hit waiting for its variant */
    uint32_t cabezas[RANURAS];  /* source frame + 1 of each voice and of the audition; 0 = stopped */
    uint32_t retoque;           /* goes up with every change of TUNE, KEY or source BPM */
    uint32_t descentrados;      /* relative knobs (VISTA_RELATIVOS) that the host has moved off centre and has not yet been told about */
    uint32_t franjas_escritas;  /* waveform strips (bit 0 body, 1 START, 2 END) that the host has written and the view has not looked at yet */
    uint32_t franja_host[3];    /* the last thing the host wrote to each one (float): the copy it keeps */

    /* Bells. The variant preparer, the stems worker and the Extras service sleep until
     * someone leaves them work and rings theirs (estado_llama). They are not part of the work: they are not saved. */
    sem_t timbre[TIMBRES];
    uint32_t prepara_duerme;    /* the preparer is asleep: if something is playing, the engine rings it when the block ends */

    /* Path that the restored project asked for. The loaded recording's own path travels with it (Muestra.ruta):
     * this one only counts while there is no recording, because it is loading or because it is missing. */
    char ruta[RUTA_MAX];
} Estado;

void estado_inicia(Estado *e);
/* Stops asking for the preview, if it was being asked for. */
static inline void estado_calla_prueba(Estado *e)
{
    uint32_t antes = __atomic_load_n(&e->prueba_pide, __ATOMIC_ACQUIRE);
    while ((antes & 1u) && !__atomic_compare_exchange_n(&e->prueba_pide, &antes, antes + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
}
void estado_pads_nuevos(Estado *e);
void estado_pad_nuevo(Estado *e, unsigned pad);
void estado_mezcla_nueva(Estado *e);
/* A recording opened as new material: empty pad bank, A01, MONO, TRIGGER, no
 * stars and no BPM correction, starting mix. SYNC and the search criterion stay as they are. */
void estado_material_nuevo(Estado *e);
/* CLEAR on the pad: it goes back to empty, loses its star and its voice is cut off. */
void estado_borra_pad(Estado *e, unsigned pad);
/* CLEAR ALL: empties every pad except the ones with a star. */
void estado_borra_sin_estrella(Estado *e);

void estado_tempo_publica(EstadoTempo *t, int conocido, double bpm, uint32_t marcas);
int estado_tempo_lee(const EstadoTempo *t, TempoHost *salida);

struct Muestra *estado_muestra(const Estado *e);

/* Whoever looks at the recording outside the engine (a getter, a setter, a text) does
 * so between these two calls. The MPC delivers parameter changes on the audio
 * thread, between blocks, and reads and restores from the UI thread: a withdrawn
 * recording is not freed while anyone is still inside. It waits for no one. */
static inline void estado_entra(Estado *e) { __atomic_fetch_add(&e->lectores, 1, __ATOMIC_SEQ_CST); }
static inline void estado_sale(Estado *e) { __atomic_fetch_sub(&e->lectores, 1, __ATOMIC_SEQ_CST); }

/* --- bells ---
 * Whoever leaves work for a sleeping thread rings its bell. Ringing neither waits nor blocks (sem_post):
 * it is fine from a setter and from the audio thread. Rings are counted, so none is lost: the
 * sleeper first collects whatever rings there are, then looks at the state and only then waits; a ring
 * made after they were collected makes the wait return at once. */
static inline void estado_llama(Estado *e, unsigned cual) { sem_post(&e->timbre[cual]); }
/* Collects the pending rings without waiting and says how many there were. */
static inline unsigned estado_llamadas(Estado *e, unsigned cual)
{
    unsigned n = 0;
    while (!sem_trywait(&e->timbre[cual])) ++n;
    return n;
}
/* Sleeps until the next ring (or returns at once if there already is one). */
static inline void estado_duerme(Estado *e, unsigned cual)
{
    while (sem_wait(&e->timbre[cual]) && errno == EINTR) {}
}

/* --- musical rules shared by the engine, the view and the preparer --- */
double velocidad_de(float control);             /* control 0..1 → 0.5..2 */
float control_de_velocidad(double velocidad);
int pasos_key(float valor);                     /* −24..+24 semitones */
int tono_activo(const Estado *e, unsigned pad);
int key_de(const Estado *e, unsigned pad);
float fin_de(const Estado *e, unsigned pad);    /* effective END of the cut, 0..1 */
double bpm_origen(const Estado *e, const struct Muestra *m);
/* Duration ratio of a pad (or of the song, RANURA_CANCION) at the
 * given tempo. Returns 0 if it cannot be known yet (SYNC with no tempo). */
int duracion_de(const Estado *e, const struct Muestra *m, unsigned ranura, const TempoHost *tempo, int tempo_ok, double *duracion);

/* --- save and restore --- */
size_t estado_bytes(void);
size_t estado_guarda(Estado *e, void *trozo);
int estado_valida(const void *trozo, size_t bytes);
void estado_restaura(Estado *e, const void *trozo);
const char *estado_ruta_de(const void *trozo);
/* The save stamp: random bytes, new on every save. With it the state that is saved in the
 * project differs from that of any other instance and the export recognises its track. It is not
 * part of the work: restore does not read it. */
void estado_marca(void *trozo, const unsigned char marca[ESTADO_MARCA]);
const unsigned char *estado_marca_de(const void *trozo);
/* The work of a valid state: the same chunk without what does not count as a change (the selected pad and
 * where the browser was) and without the stamp. Two states with the same work give the same bytes: that is how
 * the export knows whether the saved project holds what there is now. `destino`: estado_bytes() long. */
void estado_trabajo(const void *trozo, void *destino);

#endif
