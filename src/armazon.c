/* VST2 shell: the descriptor, the dispatcher, the parameters and the idle.
 *
 * MPC host rules that are honoured here:
 *  - Idle is requested on every open (canDo supplyIdle and needIdle).
 *  - The idle turns (19 and 53) always return 1.
 *  - Only the idle publishes to the host: it delivers the pending notification, just
 *    once, from the thread that opened the instance. Neither the audio, nor the getters,
 *    nor the setters, nor the workers notify the host of anything.
 *  - The only call to the host from the audio: the shell asks for the tempo and the
 *    transport (audioMasterGetTime) at the start of each block, like RE:CUE 0.5.1,
 *    and leaves them in the state. The engine reads them from there and knows nothing of the host.
 *
 *  - What the idle publishes is decided by the view (vista.h): a 42 if the waveform
 *    moved or a notification is pending, and otherwise 9 parameter changes at most.
 *
 *  - The browser's commands (reading a folder, opening, previewing) are also
 *    attended by the idle (navegador.h): the setters, which the MPC delivers on the audio
 *    thread, only record them.
 *
 * The parameter table is in parametros.h.
 */
#include "analisis.h"
#include "camara.h"
#include "estado.h"
#include "extras.h"
#include "identidad.h"
#include "diag.h"
#include "motor.h"
#include "navegador.h"
#include "parametros.h"
#include "stems.h"
#include "trabajos.h"
#include "vista.h"
#include "mpc_vst2_abi.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EXPORTA __attribute__((visibility("default")))

/* Only in the test bench's threading build: it widens the gap between looking at the
 * recording and using it, so that a test catches whoever frees it without waiting for the readers. */
#ifdef RECUE_BANCO_VENTANA_US
#define VENTANA_DE_BANCO() usleep(RECUE_BANCO_VENTANA_US)
#else
#define VENTANA_DE_BANCO() ((void)0)
#endif

enum { INSTANCIAS = 4 };

typedef struct {
    struct AEffect efecto;
    audioMasterCallback host;
    uint32_t en_uso, cerrada;
    Estado estado;
    Motor motor;
    Trabajos trabajos;
    Extras extras;
    Stems stems;
    Vista vista;
    /* Idle. */
    pthread_t hilo_apertura;
    int abierta, en_idle;
    uint32_t aviso;             /* there is something to announce to the host on the next eligible idle */
    /* Audio thread only: the last tempo reading, so that only changes are published. */
    TempoHost tempo_publicado;
    int tempo_dicho;
    unsigned char *trozo;
} Instancia;

static Instancia instancias[INSTANCIAS];

static void texto(char *destino, const char *origen, size_t cap)
{
    if (destino && cap) snprintf(destino, cap, "%s", origen ? origen : "");
}

static unsigned seleccionado(const Estado *e)
{
    unsigned pad = e_u(&e->seleccion);
    return pad < PADS ? pad : PADS - 1;
}

/* --- tempo and transport: the only question put to the host from the audio --------- */
static void lee_tempo(Instancia *x, audioMasterCallback host)
{
    uintptr_t direccion = host ? (uintptr_t)host(&x->efecto, audioMasterGetTime, 0, kVstTempoValid, NULL, 0) : 0;
    const struct VstTimeInfo *tiempo = direccion >= 4096 && direccion % 8 == 0 ? (const struct VstTimeInfo *)direccion : NULL;
    TempoHost ahora = {tiempo ? tiempo->tempo : 0, tiempo ? (uint32_t)tiempo->flags : 0, 0, tiempo != NULL};
    const TempoHost *antes = &x->tempo_publicado;
    if (x->tempo_dicho && ahora.conocido == antes->conocido && ahora.marcas == antes->marcas &&
        !memcmp(&ahora.bpm, &antes->bpm, sizeof ahora.bpm)) return;
    estado_tempo_publica(&x->estado.tempo, ahora.conocido, ahora.bpm, ahora.marcas);
    x->tempo_publicado = ahora;
    x->tempo_dicho = 1;
    estado_llama(&x->estado, TIMBRE_PREPARA);   /* with SYNC, another tempo means other variants: ringing does not block */
}

/* --- idle: the only one that publishes to the host ------------------------ */
static float lee_parametro(struct AEffect *efecto, VstInt32 i);
static void texto_parametro(Instancia *x, int i, char *d);

static float vista_valor(void *de, int i) { return lee_parametro(&((Instancia *)de)->efecto, i); }

static void vista_texto(void *de, int i, char *d)
{
    Instancia *x = de;
    estado_entra(&x->estado);
    texto_parametro(x, i, d);
    estado_sale(&x->estado);
}

static void vista_cambio(void *de, int i, float v)
{
    Instancia *x = de;
    DIAG_HOST(audioMasterAutomate, i);
    x->host(&x->efecto, audioMasterAutomate, i, 0, NULL, v);
    DIAG_HOST(-1, 0);
}

static void vista_pagina(void *de)
{
    Instancia *x = de;
    DIAG_HOST(audioMasterUpdateDisplay, 0);
    x->host(&x->efecto, audioMasterUpdateDisplay, 0, 0, NULL, 0);
    DIAG_HOST(-1, 0);
}

static VstIntPtr idle(Instancia *x)
{
    /* Always 1: after a single 0 the host stops giving turns for good. */
    if (!x->host || !x->abierta) return 1;
    if (!pthread_equal(pthread_self(), x->hilo_apertura)) return 1;   /* another thread: what is pending waits */
    if (x->en_idle) return 1;                                         /* turn nested inside a call to the host */
    x->en_idle = 1;
    DIAG_IDLE(1);
    const VistaHost hacia = {x, vista_valor, vista_texto, vista_cambio, vista_pagina};
    nav_atiende(&x->estado, &x->trabajos);      /* the browser's commands: reading a folder, opening, previewing */
    {
        char elegida[MUESTRA_RUTA];             /* and whether the chosen audio file has stems saved next to it */
        nav_ruta_elegida(&x->estado, elegida, sizeof elegida);
        stems_mira_elegida(&x->stems, elegida);
    }
    uint32_t pendiente = e_cambia(&x->aviso, 0);
    vista_idle(&x->vista, &x->estado, &hacia, pendiente != 0);
    DIAG_IDLE(0);
    x->en_idle = 0;
    return 1;
}

/* --- parameters ----------------------------------------------------------- */
static float velocidad_efectiva(Instancia *x)
{
    Estado *e = &x->estado;
    unsigned pad = seleccionado(e);
    if (!e_u(&e->sync)) return e_f(&e->pad[pad].tune);
    TempoHost tempo = {0};
    int ok = estado_tempo_lee(&e->tempo, &tempo);
    double duracion;
    if (duracion_de(e, estado_muestra(e), pad, &tempo, ok, &duracion)) return control_de_velocidad(1 / duracion);
    return e_f(&e->pad[pad].tune);
}

/* With SYNC the speed is set by the tempo: the manual control is left untouched. */
static void pon_velocidad(Instancia *x, float valor)
{
    Estado *e = &x->estado;
    if (e_u(&e->sync)) return;
    unsigned pad = seleccionado(e);
    e_pon_f(&e->pad[pad].tune, valor);
    if (tono_activo(e, pad)) __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
}

static float lee_dentro(Instancia *x, VstInt32 i)
{
    Estado *e = &x->estado;
    unsigned pad = seleccionado(e);
    const EstadoPad *c = &e->pad[pad];
    if (i >= P_GLIFO && i <= P_GRIS_FIN) return vista_onda(&x->vista, (unsigned)(i - P_GLIFO));
    if (i >= P_PAD_VISTO && i <= P_PAD_VISTO_FIN) {
        /* Look of the pad in the grid: its cut colour and whether it is the selected one. */
        unsigned p = (unsigned)(i - P_PAD_VISTO);
        unsigned color = e_u(&e->pad[p].asignado) ? rcu_chroma090_index(e_u(&e->pad[p].color)) : 0;
        return rcu_wave_atlas_value(color * 2 + (p == pad), 32);
    }
    if (i >= P_ESTRELLA && i <= P_ESTRELLA_FIN) return (e_u(&e->favoritos) >> (i - P_ESTRELLA)) & 1u;
    if (i >= P_FILA_VISTA && i <= P_FILA_VISTA_FIN) return (float)nav_resaltada(e, (unsigned)(i - P_FILA_VISTA));
    if (i >= P_FILA_TEXTO && i <= P_FILA_TEXTO_FIN) {       /* text only: the value changes when the text changes */
        char d[TEXTO_MAX + 16] = "";
        nav_texto_fila(e, i - P_FILA_TEXTO, d, TEXTO_MAX);
        return (float)(vista_huella(d) >> 8) / 16777215.f;
    }
    switch (i) {
    case P_FILA: return nav_valor_fila(e);
    case P_ABRIR: return nav_valor_boton(e, NAV_B_ABRIR);
    case P_SUBIR: return nav_valor_boton(e, NAV_B_SUBIR);
    case P_ANTERIOR: return nav_valor_boton(e, NAV_B_ANTERIOR);
    case P_SIGUIENTE: return nav_valor_boton(e, NAV_B_SIGUIENTE);
    case P_LISTA_Q: return .5f;         /* relative knob: always at the centre */
    case P_LISTA: return e_f(&e->nav.dedo);
    case P_PREESCUCHA: return (float)(e_u(&e->prueba_pide) & 1u);
    case P_ONDA_CUERPO: case P_ONDA_START: case P_ONDA_END:
        return camara_valor_franja(e, estado_muestra(e), (unsigned)(i - P_ONDA_CUERPO));
    case P_RUEDA: return .5f;
    case P_TRACK: return (float)e_u(&e->track);
    case P_MENU: return (float)e_u(&e->menu_tempo);
    case P_BORRA: return (float)e_u(&e->boton_borra);
    case P_BORRA_TODO: return (e_u(&e->caras) & CARA_BORRA_TODO) != 0;
    case P_ZOOM_MENOS: case P_ZOOM_MAS: return (float)camara_zoom_encendido(e, i == P_ZOOM_MAS);
    case P_EDICION: {
        const Muestra *sm = estado_muestra(e);
        return sm && sm->frames > 1 ? (float)(camara_edicion(e, sm) / (sm->frames - 1.)) : 0;
    }
    case P_ONDA_LISTA: {
        const Muestra *sm = estado_muestra(e);
        return sm && sm->frames > 1 && sm->analisis && sm->analisis->onda ? 1.f : 0.f;
    }
    case P_VISTA: case P_MUESTRA: case P_TONALIDAD: case P_T_KEY: case P_T_TUNE: case P_T_PAD: case P_T_START: case P_T_END:
    case P_ESTADO: case P_RUTA: case P_SELECCION: case P_MENU_BPM: case P_ARCHIVO_STEM: case P_STEMS_ESTADO: {
        /* Text only: the value changes when the text changes. */
        char d[TEXTO_MAX + 16] = "";
        texto_parametro(x, i, d);
        return (float)(vista_huella(d) >> 8) / 16777215.f;
    }
    case P_PAD: case P_TOQUE: return (float)pad / 15.f;
    case P_START: return e_f(&c->start);
    case P_END: return e_f(&c->end);
    case P_LEVEL: return e_f(&c->level);
    case P_TUNE: return velocidad_efectiva(x);
    case P_PLAY: return (float)e_u(&e->play);
    case P_SEEK: return e_f(&e->posicion);
    case P_MONO: return (float)e_u(&e->mono);
    case P_SYNC: return (float)e_u(&e->sync);
    case P_GATE: return e_u(&e->sostener) == 0;
    case P_TONO: return tono_activo(e, pad) ? 1.f : 0.f;
    case P_Q_START: case P_Q_END: case P_Q_TUNE: case P_Q_KEY: return .5f;     /* relative knobs: always at the centre */
    case P_HIGH: case P_MID: case P_LOW: case P_FILTER: case P_ENVELOPE: case P_ATTACK: case P_RELEASE:
        return e_f(&c->fx[i - P_HIGH]);
    case P_BPM: {
        const Muestra *sm = estado_muestra(e);
        return sm ? limita01((float)((bpm_origen(e, sm) - 20.) / 280.)) : 0;
    }
    case P_PROGRESO: {          /* the wait screen's bar: it only advances when there is real progress to show */
        if (lee_dentro(x, P_CARGANDO) <= .5f) return 0;
        if (e_u(&e->stems_espera)) return (1 + 100 * stems_avance(&x->stems)) / 101.f;
        uint32_t etapa = e_u(&e->etapa);
        float avance = etapa == ETAPA_MP3_DESCODIFICA ? e_f(&e->avance) : etapa == ETAPA_FINAL ? 1.f : 0.f;
        return (1 + 100 * limita01(avance)) / 101.f;
    }
    case P_CARGANDO:
        return (float)(trabajos_fase(&x->trabajos) == CARGA_EN_CURSO || e_u(&e->ocupado) || e_u(&e->pide_sorteo) || e_u(&e->pide_revision) ||
                       e_u(&e->stems_espera));
    /* The STEMS label: on screen while something holds the screen or the parts are being prepared in the background. */
    case P_STEMS_CARGA:
        return (float)(lee_dentro(x, P_CARGANDO) > .5f || e_u(&e->stems_fondo) || e_u(&e->stems_flujo) == FLUJO_MIRA);
    case P_ELECCION: return stems_dialogo(&x->stems) / 3.f;
    case P_STEM_PCT: {
        int hecho = stems_porcentaje(&x->stems);
        return hecho < 0 ? 0 : (1 + hecho) / 101.f;
    }
    case P_FAVORITO: return (e_u(&e->favoritos) >> pad) & 1u;
    case P_X_DIALOGO: return extras_dialogo(&x->extras) / 3.f;      /* what the Extras dialog shows (EXP_*) */
    case P_DET_MIX: case P_DET_ATTACKS: case P_DET_LOWS: case P_DET_HIGHS: case P_DET_TEXTURE:
        return e_u(&e->deteccion) == (uint32_t)(i - P_DET_MIX);
    default:
        if (i >= P_STEM_ON0 && i <= P_STEM_NIVEL3) return stems_valor(&x->stems, (unsigned)(i - P_STEM_ON0));
        return 0;
    }
}

/* An END equal to or earlier than START leaves the cut open to the end. */
static void pon_end(Estado *e, unsigned pad, float end)
{
    const Muestra *sm = estado_muestra(e);
    VENTANA_DE_BANCO();
    corte_pon_end(e, sm, pad, end);
}

static void pon_dentro(Instancia *x, VstInt32 i, float v)
{
    Estado *e = &x->estado;
    /* A relative knob that the host takes off centre: the view will tell it in idle that it has gone back. */
    for (unsigned k = 0; k < VISTA_N_RELATIVOS; k++)
        if (i == VISTA_RELATIVOS[k] && v != .5f) __atomic_fetch_or(&e->descentrados, 1u << k, __ATOMIC_RELEASE);
    /* Extras. Its buttons only record the command. While its dialog is open no gesture changes the
     * work: what is exported is the snapshot from when it was requested. As in RE:CUE 0.5.1, the search
     * criterion and the tempo menu still work; and so does releasing a grid pad, so that it does not stay pressed. */
    if (i == P_X_PROGRAM || i == P_X_TRACK || i == P_X_BOUNCE || i == P_X_SI || i == P_X_NO || i == P_X_RUTA) {
        if (v > .5f && !e_u(&e->stems_espera))      /* with a separation on screen nothing is requested */
            extras_boton(&x->extras, i == P_X_PROGRAM ? EXP_PROGRAM : i == P_X_TRACK ? EXP_TRACK : i == P_X_BOUNCE ? EXP_BOUNCE :
                            i == P_X_SI ? EXP_SI : i == P_X_NO ? EXP_NO : EXP_RUTA);
        return;
    }
    if (__atomic_load_n(&e->extras_ocupado, __ATOMIC_SEQ_CST) && !(i >= P_DET_MIX && i <= P_DET_TEXTURE) &&
        !(i >= P_MENU && i <= P_MENU_SUBE) && !(i >= P_REJILLA && i <= P_REJILLA_FIN && v <= .5f))
        return;
    if (i == P_SI || i == P_NO) {       /* the stems question and notices */
        if (v > .5f) stems_boton(&x->stems, i == P_SI);
        return;
    }
    if (i == P_GATE) {
        if (!e_u(&e->ocupado) && !e_u(&e->stems_espera)) e_pon(&e->sostener, v > .5f ? 0 : 0xffffu);
        return;
    }
    /* The on-screen grid and the waveform view do not alter the source: they always work. */
    if (i >= P_REJILLA && i <= P_REJILLA_FIN) {
        uint32_t bit = 1u << (i - P_REJILLA);
        if (v > .5f) {
            if (!(__atomic_fetch_or(&e->rejilla_abajo, bit, __ATOMIC_ACQ_REL) & bit))
                __atomic_fetch_or(&e->rejilla_golpes, bit, __ATOMIC_ACQ_REL);
        } else if (__atomic_fetch_and(&e->rejilla_abajo, ~bit, __ATOMIC_ACQ_REL) & bit)
            __atomic_fetch_or(&e->rejilla_sueltas, bit, __ATOMIC_ACQ_REL);
        return;
    }
    if (i == P_ZOOM_MENOS || i == P_ZOOM_MAS) {
        /* Every press counts, even if nothing was drawn between two in a row. */
        if (v > .5f) {
            camara_zoom(e, estado_muestra(e), i == P_ZOOM_MAS ? 1 : -1);
            e_pon(&e->pulso_zoom[i == P_ZOOM_MAS], reloj_ms());
            __atomic_fetch_or(&e->caras, i == P_ZOOM_MAS ? CARA_ZOOM_MAS : CARA_ZOOM_MENOS, __ATOMIC_ACQ_REL);
        }
        return;
    }
    if (i >= P_MENU && i <= P_MENU_SUBE) {      /* the LIVE tempo menu: it does not wait for the task in progress */
        Muestra *sm = estado_muestra(e);
        if (!sm || v <= .5f) return;
        switch (i) {
        case P_MENU: e_pon(&e->menu_tempo, 1); break;
        case P_MENU_CIERRA: e_pon(&e->menu_tempo, 0); break;
        case P_MENU_DETECTA:
            if (trabajos_fase(&x->trabajos) != CARGA_EN_CURSO && e_u(&sm->revision) != REVISION_EN_CURSO && !e_u(&e->stems_espera)) {
                e_pon(&sm->revision, REVISION_EN_CURSO);
                e_pon(&e->pide_revision, 1);
            }
            e_pon(&e->menu_tempo, 0);
            break;
        case P_MENU_BAJA: case P_MENU_SUBE: {
            /* Steps of half a BPM, from 20 to 300. The first one goes to the next half BPM in that direction. */
            if (!e_u(&e->menu_tempo)) break;
            uint32_t antes = e_u(&e->bpm_corregido);
            for (;;) {
                int c = (int)(antes & 0xffffu);
                if (!c) {
                    if (!isfinite(sm->bpm) || sm->bpm < 20 || sm->bpm > 300) break;
                    double centesimas = floor(sm->bpm * 100.);
                    if (centesimas / 100. < sm->bpm) ++centesimas;
                    c = (int)centesimas;
                }
                c = i == P_MENU_SUBE ? (c / 50 + 1) * 50 : ((c - 1) / 50) * 50;
                if (c < 2000 || c > 30000) break;
                uint32_t nuevo = ((antes + 65536u) & 0xffff0000u) | (uint32_t)c;
                if (__atomic_compare_exchange_n(&e->bpm_corregido, &antes, nuevo, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    e_pon(&sm->revision, REVISION_NADA);        /* what was set by hand overrides a review */
                    __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
                    break;
                }
            }
            break;
        }
        default: break;
        }
        return;
    }
    if (i == P_TRACK) {
        camara_track(e, estado_muestra(e), v > .5f);
        return;
    }
    if (i == P_RUEDA) {
        camara_rueda(e, estado_muestra(e), limita01(v));
        return;
    }
    if (i >= P_ONDA_CUERPO && i <= P_ONDA_END) {
        camara_franja(e, estado_muestra(e), (unsigned)(i - P_ONDA_CUERPO), limita01(v));
        return;
    }
    if (i == P_LISTA) {                 /* the finger on the list: with a task in progress it is released with no effect */
        nav_lista(e, limita01(v), e_u(&e->ocupado) != 0 || e_u(&e->stems_espera) != 0);
        return;
    }
    if (e_u(&e->ocupado) || e_u(&e->stems_espera)) return;      /* with the source busy nothing is altered */
    v = limita01(v);
    if (i >= P_STEM_ON0 && i <= P_STEM_NIVEL3) {
        stems_gesto(&x->stems, (unsigned)(i - P_STEM_ON0), v);
        return;
    }
    if (i >= P_LUGAR && i <= P_LUGAR_FIN) {
        if (v > .5f) nav_lugar(e, (unsigned)(i - P_LUGAR));
        return;
    }
    if (i == P_PLAY || i == P_REWIND || i == P_BORRA || i == P_AUTODETECT) camara_suelta(e);
    unsigned pad = seleccionado(e);
    EstadoPad *c = &e->pad[pad];
    uint32_t pulsado = v > .5f;
    switch (i) {
    case P_FILA: nav_elige(e, v); break;
    case P_LISTA_Q:
        /* Every notification off centre is one step: in a short list no row is skipped. */
        if (v > .5001f) nav_paso(e, 1);
        else if (v < .4999f) nav_paso(e, -1);
        break;
    case P_ABRIR: nav_boton(e, NAV_B_ABRIR, v); break;
    case P_SUBIR: nav_boton(e, NAV_B_SUBIR, v); break;
    case P_ANTERIOR: nav_boton(e, NAV_B_ANTERIOR, v); break;
    case P_SIGUIENTE: nav_boton(e, NAV_B_SIGUIENTE, v); break;
    case P_PREESCUCHA: nav_prueba(e, pulsado != 0); break;
    case P_PAD:
        /* Selection alone never triggers a note or creates a cut. */
        e_pon(&e->cancela_suelta, 1);
        if ((uint32_t)(v * 15.f + .5f) != pad) camara_selecciona(e, estado_muestra(e), (uint32_t)(v * 15.f + .5f), 1);
        e_pon(&e->seleccion, (uint32_t)(v * 15.f + .5f));
        break;
    case P_TOQUE: {
        /* Explicit tap on screen: it selects and plays like a physical pad. */
        uint32_t ahora = (uint32_t)(v * 15.f + .5f);
        e_pon(&e->cancela_suelta, 1);
        camara_selecciona(e, estado_muestra(e), ahora, ahora != pad);
        e_pon(&e->seleccion, ahora);
        e_pon(&e->toque_pad, ahora + 1);
        break;
    }
    case P_START:               /* editing an empty pad does not create a cut */
        e_pon_f(&c->start, v);
        camara_a_corte(e, estado_muestra(e), pad, 0);
        break;
    case P_END:
        pon_end(e, pad, v);
        camara_a_corte(e, estado_muestra(e), pad, 1);
        break;
    case P_LEVEL: e_pon_f(&c->level, v); break;
    case P_TUNE: pon_velocidad(x, v); break;
    case P_PLAY:
        /* PLAY shows the real transport, which the engine changes too: the edge is measured against it. */
        if (e_cambia(&e->play, pulsado) != pulsado) __atomic_fetch_add(&e->toques_play, 1, __ATOMIC_ACQ_REL);   /* every edge is one tap */
        break;
    case P_REWIND:
        if (pulsado) {
            __atomic_fetch_add(&e->toques_inicio, 1, __ATOMIC_ACQ_REL);
            e_pon_f(&e->posicion, 0.f);
            e_pon(&e->edicion, 0);
        }
        break;
    case P_SEEK:
        /* With no recording there is no position: it is 0 and a seek does not move it. That way the position
         * never holds a number that belongs to no song, and the restored state
         * leaves every parameter as it was when saved (Akai's host-sim checks this). */
        if (!estado_muestra(e)) break;
        e_pon(&e->edicion, 0);
        e_pon_f(&e->posicion, v);
        e_pon(&e->cursor_fijo, 1);
        __atomic_fetch_add(&e->orden_buscar, 1, __ATOMIC_ACQ_REL);
        break;
    case P_MONO: e_pon(&e->mono, pulsado); break;
    case P_SYNC: e_pon(&e->sync, pulsado); break;
    case P_TONO:
        if (pulsado) __atomic_fetch_or(&e->tono, 1u << pad, __ATOMIC_ACQ_REL);
        else __atomic_fetch_and(&e->tono, ~(1u << pad), __ATOMIC_ACQ_REL);
        break;
    case P_EMPUJE: case P_EMPUJE + 1: case P_EMPUJE + 2: case P_EMPUJE + 3:
        if (pulsado) camara_empuja(e, estado_muestra(e), (i - P_EMPUJE) / 2, 1, (i - P_EMPUJE) % 2 ? 1 : -1);
        break;
    case P_EMPUJE_1S: case P_EMPUJE_1S + 1: case P_EMPUJE_1S + 2: case P_EMPUJE_1S + 3:
        if (pulsado) camara_empuja(e, estado_muestra(e), (i - P_EMPUJE_1S) / 2, 2, (i - P_EMPUJE_1S) % 2 ? 1 : -1);
        break;
    case P_Q_START: case P_Q_END:       /* relative knobs: every step is a fine nudge */
        camara_empuja(e, estado_muestra(e), i == P_Q_END, 1, ((double)v - .5) * 128);
        break;
    case P_Q_TUNE: case P_Q_KEY: {
        /* With no recording they do nothing: a relative knob that changed its own text with
         * nothing loaded does not pass the parameter sweep of Akai's test host. */
        if (v == .5f || !estado_muestra(e)) break;
        int pasos = (int)lroundf((v - .5f) * 128.f);
        if (!pasos) pasos = v > .5f ? 1 : -1;
        if (i == P_Q_TUNE) pon_velocidad(x, control_de_velocidad(velocidad_de(velocidad_efectiva(x)) + .01 * pasos));
        else {
            int antes = pasos_key(e_f(&c->key)), a = antes + pasos;
            a = a < -24 ? -24 : a > 24 ? 24 : a;
            if (a != antes) {
                e_pon_f(&c->key, (a + 12) / 24.f);
                if (tono_activo(e, pad)) __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
            }
        }
        break;
    }
    case P_KEY_MENOS: case P_KEY_MAS:
        if (pulsado) {
            int a = pasos_key(e_f(&c->key)) + (i == P_KEY_MAS ? 1 : -1);
            if (a < -24 || a > 24) break;
            e_pon_f(&c->key, (a + 12) / 24.f);
            if (tono_activo(e, pad)) __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
        }
        break;
    case P_TUNE_MENOS: case P_TUNE_MAS:
        if (pulsado) pon_velocidad(x, control_de_velocidad(velocidad_de(velocidad_efectiva(x)) + (i == P_TUNE_MAS ? .01 : -.01)));
        break;
    case P_HIGH: case P_MID: case P_LOW: case P_FILTER: case P_ATTACK: case P_RELEASE:
        e_pon_f(&c->fx[i - P_HIGH], v);
        break;
    case P_ENVELOPE: e_pon_f(&c->fx[FX_ENV], pulsado); break;
    case P_FAVORITO:            /* a high value sets the star and a low one removes it */
        if (pulsado) {          /* only on a pad in use */
            if (e_u(&c->asignado)) __atomic_fetch_or(&e->favoritos, 1u << pad, __ATOMIC_ACQ_REL);
        }
        else __atomic_fetch_and(&e->favoritos, ~(1u << pad), __ATOMIC_ACQ_REL);
        break;
    case P_BORRA:               /* toggle: every change, in either direction, is one press */
        if (e_cambia(&e->boton_borra, pulsado) != pulsado) estado_borra_pad(e, pad);
        break;
    case P_AUTODETECT:          /* every press is a new draw; the load worker attends to it */
        if (pulsado && estado_muestra(e) && trabajos_fase(&x->trabajos) != CARGA_EN_CURSO) {
            __atomic_fetch_add(&e->pide_sorteo, 1, __ATOMIC_ACQ_REL);
        }
        break;
    case P_BORRA_TODO:
        if (pulsado) {
            estado_borra_sin_estrella(e);
            e_pon(&e->pulso_borra_todo, reloj_ms());
            __atomic_fetch_or(&e->caras, CARA_BORRA_TODO, __ATOMIC_ACQ_REL);
        }
        break;
    case P_DET_MIX: case P_DET_ATTACKS: case P_DET_LOWS: case P_DET_HIGHS: case P_DET_TEXTURE:
        if (pulsado) e_pon(&e->deteccion, (uint32_t)(i - P_DET_MIX));
        break;
    default: break;
    }
}

static void texto_parametro(Instancia *x, int i, char *d)
{
    Estado *e = &x->estado;
    unsigned pad = seleccionado(e);
    const EstadoPad *c = &e->pad[pad];
    enum { CAP = 48 };
    _Static_assert((int)EXP_LINEA < (int)CAP, "a line of the exported path does not fit in a parameter text");
    if ((i >= P_FILA_VISTA && i <= P_FILA_VISTA_FIN) || (i >= P_FILA_TEXTO && i <= P_FILA_TEXTO_FIN)) {
        nav_texto_fila(e, i >= P_FILA_TEXTO ? i - P_FILA_TEXTO : i - P_FILA_VISTA, d, CAP);
        return;
    }
    if (i >= P_REJILLA && i <= P_GRIS_FIN) {      /* grid and waveform: no text, except the star */
        texto(d, i >= P_ESTRELLA && i <= P_ESTRELLA_FIN && ((e_u(&e->favoritos) >> (i - P_ESTRELLA)) & 1u) ? "*" : "", CAP);
        return;
    }
    switch (i) {
    case P_VISTA: {
        const Muestra *sm = estado_muestra(e);
        if (sm && sm->frames > 1 && sm->analisis && sm->analisis->onda) {
            Ventana v = camara_ventana(e, sm);
            double principio = ventana_principio(&v);
            snprintf(d, CAP, "%.3f-%.3fs / %.2fs", principio / sm->rate, (principio + ventana_duracion(&v)) / sm->rate,
                     (double)sm->frames / sm->rate);
        } else texto(d, sm ? "Wave unavailable" : "Load audio", CAP);
        break;
    }
    case P_MUESTRA: {
        const Muestra *sm = estado_muestra(e);
        const char *nombre = sm ? strrchr(sm->ruta, '/') : NULL;
        if (sm && sm->ruta[0]) snprintf(d, CAP, "%.47s", nombre ? nombre + 1 : sm->ruta);
        else texto(d, "--", CAP);
        break;
    }
    case P_FILA: nav_texto_indice(e, d, CAP); break;
    case P_SELECCION: nav_texto_fila(e, -1, d, CAP); break;
    case P_RUTA: nav_texto_ruta(e, d, CAP); break;
    case P_PREESCUCHA: texto(d, e_u(&e->prueba_pide) & 1u ? "STOP" : "PREVIEW", CAP); break;
    case P_STEM_PCT: {
        int hecho = stems_porcentaje(&x->stems);
        if (hecho >= 0) snprintf(d, CAP, "STEMS PROCESSING  %d%%", hecho);
        break;
    }
    case P_ARCHIVO_STEM: {
        /* With an audio file chosen in the list, whether it has saved stems. The idle checks that, not this query. */
        texto(d, stems_aviso_elegida(&x->stems), CAP);
        break;
    }
    case P_TONALIDAD: {
        const Muestra *sm = estado_muestra(e);
        const char *nota = "No Key";
        if (sm && sm->analisis) {
            RcuKeyDisplay tonalidad = rcu_key_display_candidate(&sm->analisis->tonalidad);
            if (tonalidad.root >= 0) nota = rcu_musical_key_name((tonalidad.root + key_de(e, pad) + 24) % 12, tonalidad.minor);
        }
        texto(d, nota, CAP);
        break;
    }
    case P_LEVEL: snprintf(d, CAP, "%d%%", (int)lroundf(100.f * e_f(&c->level))); break;
    case P_START: snprintf(d, CAP, "%d%%", (int)(limita01(e_f(&c->start)) * 100.f + .5f)); break;
    case P_END: snprintf(d, CAP, "%d%%", (int)(limita01(fin_de(e, pad)) * 100.f + .5f)); break;
    case P_T_START: case P_T_END: case P_Q_START: case P_Q_END: {
        /* Where the edge of the cut falls, in minutes, seconds and milliseconds. An open cut shows its START. */
        const Muestra *sm = estado_muestra(e);
        if (!sm || sm->frames < 2 || !e_u(&c->asignado)) {
            texto(d, "\xe2\x80\x93", CAP);
            break;
        }
        float en = i == P_T_START || i == P_Q_START ? e_f(&c->start) : fin_de(e, pad);
        if (en >= 1.f && (i == P_T_END || i == P_Q_END)) en = e_f(&c->start);
        unsigned frame = (unsigned)round((double)en * (sm->frames - 1.));
        unsigned ms = (unsigned)((uint64_t)frame * 1000 / sm->rate);
        snprintf(d, CAP, "%02u:%02u.%03u", ms / 60000, ms / 1000 % 60, ms % 1000);
        break;
    }
    case P_STEM_NIVEL0: case P_STEM_NIVEL1: case P_STEM_NIVEL2: case P_STEM_NIVEL3:
        snprintf(d, CAP, "%d%%", (int)(limita01(stems_valor(&x->stems, (unsigned)(i - P_STEM_ON0))) * 100.f + .5f));
        break;
    case P_STEM_ON0: case P_STEM_ON1: case P_STEM_ON2: case P_STEM_ON3:
    case P_STEM_SOLO0: case P_STEM_SOLO1: case P_STEM_SOLO2: case P_STEM_SOLO3:
        texto(d, stems_valor(&x->stems, (unsigned)(i - P_STEM_ON0)) > .5f ? "ON" : "OFF", CAP);
        break;
    case P_STEMS_ESTADO: stems_texto_estado(&x->stems, estado_muestra(e), d, CAP); break;
    case P_STEMS_CARGA: case P_CARGANDO: case P_PROGRESO: {     /* what the task that has taken over the screen is doing */
        if (stems_texto_espera(&x->stems, d, CAP)) break;
        if (i == P_STEMS_CARGA && lee_dentro(x, P_CARGANDO) <= .5f) {       /* the parts are being prepared in the background */
            snprintf(d, CAP, "LOADING STEMS %d%%", (int)(100 * stems_avance(&x->stems)));
            break;
        }
        if (i == P_PROGRESO && lee_dentro(x, P_CARGANDO) <= .5f) {
            texto(d, stems_dice(&x->stems, estado_muestra(e)), CAP);
            break;
        }
        uint32_t etapa = lee_dentro(x, P_CARGANDO) > .5f ? e_u(&e->etapa) : ETAPA_NADA;
        static const char *const etapas[ETAPAS] = {"READY", "LOADING AUDIO", "ANALYSING BPM", "ANALYSING KEY", "BUILDING WAVEFORM",
                                                   "FINALISING", "READING MP3", "DECODING MP3", "AUTODETECT", "DETECTING BPM"};
        if (etapa == ETAPA_NADA && lee_dentro(x, P_CARGANDO) > .5f) etapa = ETAPA_CARGA;
        texto(d, etapas[etapa < ETAPAS ? etapa : ETAPA_CARGA], CAP);
        break;
    }
    case P_PAD: case P_TOQUE: case P_T_PAD: snprintf(d, CAP, "A%02u", pad + 1); break;
    case P_TUNE: case P_T_TUNE: case P_Q_TUNE:
        if (!e_u(&e->sync)) snprintf(d, CAP, "%.1f%%", 100 * velocidad_de(e_f(&c->tune)));
        else {
            TempoHost tempo = {0};
            int ok = estado_tempo_lee(&e->tempo, &tempo);
            double duracion;
            if (duracion_de(e, estado_muestra(e), pad, &tempo, ok, &duracion)) snprintf(d, CAP, "%.1f%%", 100 / duracion);
            else texto(d, "WAIT BPM", CAP);
        }
        break;
    case P_PLAY: texto(d, e_u(&e->play) ? "PAUSE" : "PLAY", CAP); break;
    case P_SEEK: snprintf(d, CAP, "%d%%", (int)(limita01(e_f(&e->posicion)) * 100.f + .5f)); break;
    case P_MONO: texto(d, e_u(&e->mono) ? "MONO" : "POLY", CAP); break;
    case P_TONO: texto(d, lee_dentro(x, i) > .5f ? "ON" : "OFF", CAP); break;
    case P_SYNC: {              /* the button shows the project tempo */
        TempoHost tempo = {0};
        if (estado_tempo_lee(&e->tempo, &tempo) && tempo.valido) snprintf(d, CAP, "%.8g", tempo.bpm);
        else texto(d, "WAIT HOST", CAP);
        break;
    }
    case P_GATE: texto(d, e_u(&e->sostener) ? "TRIGGER" : "GATE", CAP); break;
    case P_T_KEY: case P_Q_KEY: {
        /* The recording's key note, transposed by whatever the pad's KEY says. */
        const Muestra *sm = estado_muestra(e);
        int pasos = key_de(e, pad);
        const char *nota = "No Key";
        if (sm && sm->analisis) {
            RcuKeyDisplay tonalidad = rcu_key_display_candidate(&sm->analisis->tonalidad);
            if (tonalidad.root >= 0) nota = rcu_musical_key_name((tonalidad.root + pasos + 24) % 12, tonalidad.minor);
        }
        if (pasos) snprintf(d, CAP, "%s (%+d)", nota, pasos);
        else snprintf(d, CAP, "%s (0)", nota);
        break;
    }
    case P_HIGH: case P_MID: case P_LOW: snprintf(d, CAP, "%+.1f dB", (e_f(&c->fx[i - P_HIGH]) - .5f) * 24.f); break;
    case P_FILTER: {
        float v = e_f(&c->fx[FX_FILTER]);
        if (v == .5f) texto(d, "OFF", CAP);
        else snprintf(d, CAP, "%s %d%%", v < .5f ? "LP" : "HP", (int)lroundf(fabsf(v - .5f) * 200.f));
        break;
    }
    case P_ENVELOPE: texto(d, e_f(&c->fx[FX_ENV]) > .5f ? "ON" : "OFF", CAP); break;
    case P_ATTACK: case P_RELEASE: snprintf(d, CAP, "%d ms", (int)lroundf(1000 * fx_tiempo(e_f(&c->fx[i - P_HIGH])))); break;
    case P_BPM: {
        const Muestra *sm = estado_muestra(e);
        double bpm = sm ? bpm_origen(e, sm) : 0;
        uint32_t revision = sm ? e_u(&sm->revision) : REVISION_NADA;
        if (revision == REVISION_SIN_PULSO) {
            if (bpm > 0) snprintf(d, CAP, "%.2f No pulse", bpm);
            else texto(d, "No pulse", CAP);
        } else if (revision) texto(d, "Detecting...", CAP);
        else if (bpm > 0) {
            /* Hundredths rounded up, without counting the binary residue of bpm × 100 as one more hundredth. */
            double centesimas = floor(bpm * 100.);
            if (centesimas / 100. < bpm) ++centesimas;
            snprintf(d, CAP, "%.2f", centesimas / 100.);
        } else if (!sm) texto(d, "Load audio", CAP);
        else {
            /* With no source pulse the project tempo rules. */
            TempoHost tempo = {0};
            if (estado_tempo_lee(&e->tempo, &tempo) && tempo.valido) snprintf(d, CAP, "HOST %.2f", tempo.bpm);
            else texto(d, "WAIT HOST", CAP);
        }
        break;
    }
    case P_ESTADO: nav_texto_aviso(e, d, CAP); break;   /* what happened with the browser's last command */
    case P_FAVORITO: texto(d, (e_u(&e->favoritos) >> pad) & 1u ? "*" : "", CAP); break;
    case P_BORRA: texto(d, "CLEAR", CAP); break;
    case P_MENU: case P_MENU_BAJA: case P_MENU_SUBE: texto(d, "Source BPM", CAP); break;
    case P_MENU_DETECTA: texto(d, "Re-detect BPM", CAP); break;
    case P_MENU_CIERRA: texto(d, "Close", CAP); break;
    case P_X_ESTADO: extras_texto(&x->extras, EXP_TEXTO_ESTADO, d, CAP); break;
    case P_X_RUTA: extras_texto(&x->extras, EXP_TEXTO_RUTA, d, CAP); break;
    case P_X_RUTA_1: extras_texto(&x->extras, EXP_TEXTO_RUTA_1, d, CAP); break;
    case P_X_RUTA_2: extras_texto(&x->extras, EXP_TEXTO_RUTA_2, d, CAP); break;
    case P_MENU_BPM: {
        const Muestra *sm = estado_muestra(e);
        double bpm = sm ? bpm_origen(e, sm) : 0;
        double centesimas = floor(bpm * 100.);
        if (centesimas / 100. < bpm) ++centesimas;
        if (bpm > 0) snprintf(d, CAP, "%.2f", centesimas / 100.);
        else texto(d, "--", CAP);
        break;
    }
    default: texto(d, "", CAP); break;
    }
}

/* --- audio ----------------------------------------------------------------- */
/* The host's getter and setter. They look at the recording (duration, source BPM, END), so they
 * enter and leave: the MPC calls the setter from the audio thread, between blocks, and the
 * getter from the UI thread, while another thread may be withdrawing the recording. */
static float lee_parametro(struct AEffect *efecto, VstInt32 i)
{
    Instancia *x = efecto->object;
    DIAG_LECTURA();
    if (!x) return 0;
    estado_entra(&x->estado);
    float v = lee_dentro(x, i);
    estado_sale(&x->estado);
    return v;
}

static void pon_parametro(struct AEffect *efecto, VstInt32 i, float v)
{
    Instancia *x = efecto->object;
    DIAG_SETTER(i, v);
    if (!x || i < 0 || i >= P_TOTAL || !isfinite(v) || !parametro_pone(i)) return;     /* the display-only ones ignore the host */
    estado_entra(&x->estado);
    /* The snapshot of an export waits until no setter is left half done. */
    __atomic_fetch_add(&x->estado.escritores, 1, __ATOMIC_SEQ_CST);
    pon_dentro(x, i, v);
    __atomic_fetch_sub(&x->estado.escritores, 1, __ATOMIC_SEQ_CST);
    estado_sale(&x->estado);
    /* The variant preparer sleeps when it has nothing to prepare: any gesture may leave it
     * work (a cut, KEY, TUNE, SYNC, the BPM, AUTODETECT). Ringing it neither blocks nor waits (sem_post): the
     * host delivers the setters on the audio thread. The STEMS and Extras ones ring their own bells when they record the command. */
    estado_llama(&x->estado, TIMBRE_PREPARA);
    /* A waveform strip: what the host has just written is the copy it keeps. The view checks in
     * idle whether that is still what the strip says of itself (vista.h). It is noted once the gesture has been attended. */
    if (i >= P_ONDA_CUERPO && i <= P_ONDA_END) {
        e_pon_f(&x->estado.franja_host[i - P_ONDA_CUERPO], limita01(v));
        __atomic_fetch_or(&x->estado.franjas_escritas, 1u << (i - P_ONDA_CUERPO), __ATOMIC_RELEASE);
    }
}

static void proceso(struct AEffect *efecto, float **entradas, float **salidas, VstInt32 n)
{
    (void)entradas;
    Instancia *x = efecto->object;
    if (!x || !salidas || n <= 0 || !salidas[0] || !salidas[1]) return;
    DIAG_AUDIO(1);
    if (__atomic_load_n(&x->cerrada, __ATOMIC_ACQUIRE)) {
        memset(salidas[0], 0, sizeof(float) * (size_t)n);
        memset(salidas[1], 0, sizeof(float) * (size_t)n);
        DIAG_AUDIO(0);
        return;
    }
    lee_tempo(x, __atomic_load_n(&x->host, __ATOMIC_ACQUIRE));
    motor_bloque(&x->motor, salidas[0], salidas[1], n);
    DIAG_AUDIO(0);
}

/* --- dispatcher ------------------------------------------------------------ */
static int igual(const char *a, const char *b) { return a && b && !strcmp(a, b); }

static VstIntPtr despacho(struct AEffect *efecto, VstInt32 op, VstInt32 indice, VstIntPtr valor, void *ptr, float opt)
{
    Instancia *x = efecto->object;
    if (!x) return 0;
    DIAG_DESPACHO(op);
    switch (op) {
    case effOpen:
        DIAG_INSTALA(&x->estado);
        x->hilo_apertura = pthread_self();
        x->abierta = 1;
        e_pon(&x->aviso, 1);
        if (x->host) {
            /* Request idle: it is needed on every open, even if the host answers 0. */
            x->host(efecto, audioMasterCanDo, 0, 0, (void *)"supplyIdle", 0);
            x->host(efecto, audioMasterNeedIdle_Deprecated, 0, 0, NULL, 0);
        }
        return 1;
    case effClose:
        __atomic_store_n(&x->cerrada, 1, __ATOMIC_RELEASE);
        extras_para(&x->extras);        /* the export stops reading the recording before it is released */
        stems_para(&x->stems);          /* and the stems worker: a half-done separation is abandoned */
        trabajos_para(&x->trabajos);    /* waits for the block in progress before releasing the recording */
        vista_cierra(&x->vista);
        x->abierta = 0;
        __atomic_store_n(&x->host, NULL, __ATOMIC_RELEASE);
        free(x->trozo);
        x->trozo = NULL;
        __atomic_store_n(&x->en_uso, 0, __ATOMIC_RELEASE);
        return 1;
    case effEditIdle: case effIdle_Deprecated:
        return idle(x);
    case effGetProgram: return 0;
    case effGetProgramName: texto(ptr, "None", 24); return ptr != NULL;
    case effGetProgramNameIndexed: if (ptr) ((char *)ptr)[0] = 0; return 0;
    case effGetParamName:
        if (!ptr || indice < 0 || indice >= P_TOTAL) return 0;
        parametro_nombre(indice, ptr);
        return 1;
    case effGetParamLabel:
        if (!ptr) return 0;
        texto(ptr, "", 8);
        return 1;
    case effGetParamDisplay:
        if (!ptr || indice < 0 || indice >= P_TOTAL) return 0;
        estado_entra(&x->estado);
        texto_parametro(x, indice, ptr);
        estado_sale(&x->estado);
        return 1;
    case effString2Parameter:     /* the host's numeric keypad */
        if (indice == P_MENU_BPM && ptr) {
            /* Source BPM typed by hand, from 20 to 300. The MPC does not use it (the menu works in steps);
             * it is left for a host with a numeric keypad, as in RE:CUE 0.5.1. */
            char *fin;
            double bpm = strtod((const char *)ptr, &fin);
            if (fin == (char *)ptr || *fin || !isfinite(bpm) || bpm < 20 || bpm > 300) return 0;
            Estado *e = &x->estado;
            estado_entra(e);
            Muestra *sm = estado_muestra(e);
            if (sm) {
                e_pon(&e->bpm_corregido, (uint32_t)lround(bpm * 100.));
                e_pon(&e->menu_tempo, 0);
                e_pon(&sm->revision, REVISION_NADA);       /* what was typed by hand overrides a review */
                __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
            }
            estado_sale(e);
            estado_llama(e, TIMBRE_PREPARA);    /* with another source BPM, other variants */
            return 1;
        }
        return 0;
    case effSetSampleRate: motor_frecuencia(&x->motor, opt); return 1;
    case effSetBlockSize: return 1;
    case effMainsChanged:
        if (!valor) {
            e_pon(&x->estado.apagar, 1);
            e_pon(&x->estado.play, 0);
        }
        return 1;
    case effProcessEvents:
        DIAG_EVENTOS(ptr);
        motor_eventos(&x->motor, ptr);
        return 1;
    case effGetChunk:
        if (!ptr || !x->trozo) return 0;
        *(void **)ptr = x->trozo;
        {
            estado_entra(&x->estado);   /* the path that is saved is that of the loaded recording */
            size_t bytes = estado_guarda(&x->estado, x->trozo);
            estado_sale(&x->estado);
            extras_guarda(&x->extras, x->trozo, bytes);     /* the stamp of this save and, if one is awaited, the snapshot */
            stems_guarda(&x->stems);            /* the stems, next to their audio: SAVE waits, as in 0.5.1 */
            return (VstIntPtr)bytes;
        }
    case effSetChunk:
        if (!ptr || valor < 0 || !estado_valida(ptr, (size_t)valor)) return 0;
        {
            /* Which project the state comes from: the host is asked here, inside its own call, which is
             * when it knows (like RE:CUE 0.5.1). It is not a notification and does not run in the audio. If the state arrives inside
             * an idle turn, nothing is asked. */
            int anidado = x->en_idle && pthread_equal(pthread_self(), x->hilo_apertura);
            char proyecto[EXP_PROYECTO_MAX] = "";
            audioMasterCallback host = __atomic_load_n(&x->host, __ATOMIC_ACQUIRE);
            if (!anidado && host && !(host(efecto, audioMasterGetChunkFile_Deprecated, 0, 0, proyecto, 0) && memchr(proyecto, 0, sizeof proyecto)))
                proyecto[0] = 0;
            extras_restaura(&x->extras, ptr, (size_t)valor, proyecto, anidado);
        }
        estado_restaura(&x->estado, ptr);
        estado_llama(&x->estado, TIMBRE_PREPARA);       /* different work: the preparer and the stems worker, */
        estado_llama(&x->estado, TIMBRE_STEMS);         /* which are asleep, look again */
        if (estado_ruta_de(ptr)[0]) {
            /* With a path, the previous recording is withdrawn right away; without one, it is kept. */
            texto(x->estado.ruta, estado_ruta_de(ptr), RUTA_MAX);
            e_pon(&x->estado.falta, 0);
            trabajos_carga(&x->trabajos, x->estado.ruta, 0, 0);
            nav_dice(&x->estado, "LOADING AUDIO");
        }
        e_pon(&x->aviso, 1);
        return 1;
    case effCanBeAutomated: return (indice >= P_START && indice <= P_TUNE) || indice == P_SEEK || indice == P_MONO;
    case effGetOutputProperties:
        if (!ptr || indice < 0 || indice > 1) return 0;
        {
            struct VstPinProperties *p = ptr;
            memset(p, 0, sizeof *p);
            texto(p->label, indice == 0 ? "Output L" : "Output R", sizeof p->label);
            texto(p->shortLabel, indice == 0 ? "L" : "R", sizeof p->shortLabel);
            p->flags = 1 | (indice == 0 ? 2 : 0);   /* active; the left one opens the stereo pair */
            p->arrangementType = 1;
            return 1;
        }
    case effGetPlugCategory: return 2;       /* synthesizer */
    case effGetEffectName: texto(ptr, RECUE_NOMBRE, 32); return ptr != NULL;
    case effGetVendorString: texto(ptr, RECUE_FABRICANTE, 64); return ptr != NULL;
    case effGetProductString: texto(ptr, RECUE_NOMBRE, 64); return ptr != NULL;
    case effGetVendorVersion: return RECUE_VERSION;
    case effCanDo: return igual(ptr, "receiveVstMidiEvent") || igual(ptr, "receiveVstEvents");
    case effGetVstVersion: return 2400;
    case effGetNumMidiInputChannels: return 16;
    default: return 0;
    }
}

EXPORTA struct AEffect *VSTPluginMain(audioMasterCallback host)
{
    for (int k = 0; k < INSTANCIAS; k++) {
        Instancia *x = &instancias[k];
        if (__atomic_exchange_n(&x->en_uso, 1, __ATOMIC_ACQ_REL)) continue;
        /* The slot is static: a late audio block after close finds silence, not freed memory. */
        __atomic_store_n(&x->cerrada, 1, __ATOMIC_RELEASE);
        x->host = host;
        x->abierta = x->en_idle = x->tempo_dicho = 0;
        e_pon(&x->aviso, 0);
        estado_inicia(&x->estado);
        DIAG_INSTALA(&x->estado);
        nav_inicia(&x->estado);
        motor_inicia(&x->motor, &x->estado);
        x->trozo = malloc(estado_bytes());
        if (!x->trozo || !vista_inicia(&x->vista) || !trabajos_arranca(&x->trabajos, &x->estado, &x->aviso)) {
            vista_cierra(&x->vista);
            free(x->trozo);
            x->trozo = NULL;
            __atomic_store_n(&x->en_uso, 0, __ATOMIC_RELEASE);
            return NULL;
        }
        if (!extras_arranca(&x->extras, &x->estado, &x->trabajos, &x->motor, &x->aviso)) {
            trabajos_para(&x->trabajos);
            vista_cierra(&x->vista);
            free(x->trozo);
            x->trozo = NULL;
            __atomic_store_n(&x->en_uso, 0, __ATOMIC_RELEASE);
            return NULL;
        }
        if (!stems_arranca(&x->stems, &x->estado, &x->trabajos, &x->aviso)) {
            extras_para(&x->extras);
            trabajos_para(&x->trabajos);
            vista_cierra(&x->vista);
            free(x->trozo);
            x->trozo = NULL;
            __atomic_store_n(&x->en_uso, 0, __ATOMIC_RELEASE);
            return NULL;
        }
        struct AEffect *efecto = &x->efecto;
        memset(efecto, 0, sizeof *efecto);
        efecto->magic = kEffectMagic;
        efecto->dispatcher = despacho;
        efecto->process = proceso;
        efecto->setParameter = pon_parametro;
        efecto->getParameter = lee_parametro;
        efecto->numPrograms = 0;
        efecto->numParams = P_TOTAL;
        efecto->numInputs = 0;
        efecto->numOutputs = 2;
        efecto->flags = effFlagsCanReplacing | effFlagsIsSynth | effFlagsProgramChunks;
        efecto->ioRatio = 1.f;
        efecto->object = x;
        efecto->uniqueID = RECUE_UID;
        efecto->version = RECUE_VERSION;
        efecto->processReplacing = proceso;
        __atomic_store_n(&x->cerrada, 0, __ATOMIC_RELEASE);
        return efecto;
    }
    return NULL;
}
