#include "extras.h"
#include "muestra.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* --- the buttons ---------------------------------------------------------- */
static int cas(uint32_t *p, uint32_t de, uint32_t a)
{
    return __atomic_compare_exchange_n(p, &de, a, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

void extras_boton(Extras *x, unsigned boton)
{
    Estado *e = x->estado;
    uint32_t caja = exporta_dialogo(x->sesion);
    if (boton == EXP_RUTA) {            /* the destination path, which does not fit: turns to its next page */
        if (caja == EXP_MENSAJE) cas(&e->extras_orden, EXP_NADA, EXP_RUTA);     /* with the dialog open the service stays awake */
        return;
    }
    if (boton == EXP_NO && caja == EXP_MENSAJE) boton = EXP_OK;     /* the same button closes a message */
    int vale = ((boton == EXP_PROGRAM || boton == EXP_TRACK || boton == EXP_BOUNCE) && caja == EXP_REPOSO &&
                cas(&e->extras_ocupado, 0, 1)) ||
               (caja == EXP_REEMPLAZAR && (boton == EXP_SI || boton == EXP_NO)) || (caja == EXP_MENSAJE && boton == EXP_OK);
    if (vale) cas(&e->extras_orden, EXP_NADA, boton);
    estado_llama(e, TIMBRE_EXTRAS);     /* the service sleeps until there is an order: calling it does not block */
}

void extras_texto(Extras *x, int cual, char *destino, size_t cap) { exporta_texto(x->sesion, cual, destino, cap); }

unsigned extras_dialogo(const Extras *x) { return exporta_dialogo(x->sesion); }

/* --- the snapshot --------------------------------------------------------- */
typedef struct {
    Extras *extras;
    Muestra *muestra;
} Fijada;

/* Only in the test bench's sanitizer builds, and only if the test asks for it with
 * RECUE_SUELTA_MS: whoever releases a snapshot takes that many milliseconds to do it, so that the test always
 * catches an instance being closed without waiting for its own snapshot to be handed back. */
#ifdef RECUE_BANCO_RECOGE
static void ventana_de_banco(void)
{
    const char *pedido = getenv("RECUE_SUELTA_MS");
    long ms = pedido ? atol(pedido) : 0;
    if (ms <= 0) return;
    const struct timespec pausa = {ms / 1000, ms % 1000 * 1000000L};
    nanosleep(&pausa, NULL);
}
#else
#define ventana_de_banco() ((void)0)
#endif

static void suelta(void *dueno)
{
    Fijada *f = dueno;
    Extras *x = f->extras;
    ventana_de_banco();
    trabajos_suelta(x->trabajos, f->muestra);
    free(f);
    __atomic_fetch_sub(&x->fotos, 1, __ATOMIC_ACQ_REL);     /* last of all: closing the instance waits for this */
}

/* The instrument as it sounds now. Returns NULL and leaves the snapshot made (whoever receives it releases it
 * once, no matter what), or the reason why there is none. `con_pads`: with no pad assigned there is nothing
 * to export (Export Program). With `trabajo`, it leaves there the instance's work at that very instant
 * (estado_trabajo), which is what is compared with the saved project to export without SAVE. With the
 * context lock held. */
static const char *toma(Extras *x, ExportaFoto *foto, int con_pads, void *trabajo)
{
    Estado *e = x->estado;
    const char *motivo = NULL;
    ExportaFoto f;
    memset(&f, 0, sizeof f);
    Muestra *sm = trabajos_fija(x->trabajos);
    estado_entra(e);
    if (!sm || sm->frames < 2) motivo = "No chops to export";
    else if (trabajos_fase(x->trabajos) == CARGA_EN_CURSO) motivo = "Wait for sample to be ready";
    else {
        TempoHost tempo = {0};
        int tempo_ok = estado_tempo_lee(&e->tempo, &tempo);
        f.bpm_sync = e_u(&e->sync) ? bpm_origen(e, sm) : 0;
        memcpy(f.identidad, x->identidad, sizeof f.identidad);
        f.trigger = e_u(&e->sostener) & 0xffffu;
        f.mono = e_u(&e->mono) != 0;
        snprintf(f.origen, sizeof f.origen, "%s", sm->ruta);
        memcpy(f.fichero, sm->fichero, sizeof f.fichero);
        for (unsigned p = 0; p < PADS && !motivo; p++) {
            ExportaVoz *v = &f.voz[p];
            v->frecuencia_salida = (unsigned)lround(x->motor->frecuencia);
            if (!e_u(&e->pad[p].asignado)) continue;
            f.asignados |= 1u << p;
            f.fin[p] = e_u(&e->pad[p].fin);
            v->frames = sm->frames;
            v->frecuencia_origen = sm->rate;
            v->start = e_f(&e->pad[p].start);
            v->end = fin_de(e, p);
            v->level = e_f(&e->pad[p].level);
            for (unsigned k = 0; k < FX_N; k++) v->fx[k] = e_f(&e->pad[p].fx[k]);
            v->semitonos = tono_activo(e, p) ? key_de(e, p) : 0;
            if (!duracion_de(e, sm, p, &tempo, tempo_ok, &v->relacion)) motivo = "Host tempo unavailable";
        }
        if (!motivo && con_pads && !f.asignados) motivo = "No chops to export";
        if (!motivo && trabajo) {
            estado_guarda(e, x->copia);         /* the current state, as a SAVE would give it */
            estado_trabajo(x->copia, trabajo);
        }
    }
    estado_sale(e);
    Fijada *dueno = motivo ? NULL : malloc(sizeof *dueno);
    if (!motivo && !dueno) motivo = "Export unavailable";
    if (motivo) {
        trabajos_suelta(x->trabajos, sm);
        return motivo;
    }
    dueno->extras = x;
    dueno->muestra = sm;
    __atomic_fetch_add(&x->fotos, 1, __ATOMIC_ACQ_REL);
    f.pcm = muestra_pcm(sm);        /* what sounds: the same point the engine reads from */
    f.dueno = dueno;
    f.suelta = suelta;
    *foto = f;
    return NULL;
}

/* Export Program: it is delivered on the spot. */
static void foto_de_program(Extras *x)
{
    ExportaFoto f;
    const char *motivo = toma(x, &f, 1, NULL);
    if (motivo) exporta_mensaje(x->sesion, motivo);
    else exporta_program(x->sesion, &f);
}

/* This instance's snapshot at the save a pending job is waiting for. */
static void foto_del_guardado(Extras *x)
{
    ExportaFoto f;
    const char *motivo = toma(x, &f, 0, NULL);
    if (motivo) exporta_foto_fallida(x->sesion, motivo);
    else exporta_foto(x->sesion, &f);
}

/* Export Track or Bounce: with the current snapshot and work, in case the saved project already holds the same
 * and it can be exported without SAVE. With no snapshot, it waits for SAVE, as always. */
static void arma(Extras *x, unsigned boton)
{
    ExportaFoto f;
    const char *motivo = toma(x, &f, 0, x->trabajo);
    exporta_arma(x->sesion, boton, motivo ? NULL : &f, x->trabajo, estado_bytes());
}

/* Another instance's Bounce wants to export without SAVE: this one's snapshot and work, now. With no snapshot,
 * that Bounce asks for SAVE. */
static void foto_de_ahora(Extras *x)
{
    ExportaFoto f;
    const char *motivo = toma(x, &f, 0, x->trabajo);
    exporta_foto_ahora(x->sesion, motivo ? NULL : &f, x->trabajo, estado_bytes());
}

/* --- saving and restoring ------------------------------------------------- */
/* The fingerprint of a state's work: the same in two states that differ only in the mark, the selected
 * pad or the browser. With the context lock held. */
static void huella_del_trabajo(Extras *x, const void *trozo, size_t bytes, unsigned char huella[EXP_HUELLA])
{
    estado_trabajo(trozo, x->copia);
    exporta_huella(x->copia, bytes, huella);
}

void extras_guarda(Extras *x, void *trozo, size_t bytes)
{
    unsigned char marca[EXP_MARCA], trabajo[EXP_HUELLA];
    unsigned long ventana = 0, orden = 0;
    pthread_mutex_lock(&x->contexto);
    int marcado = exporta_guardando(marca, &ventana, &orden);
    if (marcado) {
        estado_marca(trozo, marca);
        /* The instance remembers the mark it hands out and with which work it gave it: by it, it later recognises its
         * track in the saved project, whoever asks for the state (a SAVE, the autosave or the MPC
         * on its own). */
        huella_del_trabajo(x, trozo, bytes, trabajo);
        exporta_marca_dada(x->sesion, marca, trabajo, ventana, orden);
    }
    exporta_huella(trozo, bytes, x->identidad);
    x->ventana = marcado ? 52 : 0;      /* a little over one second of service turns */
    if (marcado && exporta_pide_foto(x->sesion)) foto_del_guardado(x);
    else if (!marcado) exporta_foto_fallida(x->sesion, "Cannot mark this project SAVE");
    pthread_mutex_unlock(&x->contexto);
    estado_llama(x->estado, TIMBRE_EXTRAS);     /* the save window is watched by the service */
}

static void contexto_a_cero(Extras *x)
{
    exporta_olvida(x->sesion);
    exporta_marca_restaurada(x->sesion, NULL, NULL, NULL);      /* different work: the marks it handed out are no longer its own */
    x->ventana = 0;
}

void extras_restaura(Extras *x, const void *trozo, size_t bytes, const char *proyecto, int anidado)
{
    if (anidado) {
        e_pon(&x->invalidado, 1);
        estado_llama(x->estado, TIMBRE_EXTRAS);
        return;
    }
    unsigned char trabajo[EXP_HUELLA];
    pthread_mutex_lock(&x->contexto);
    contexto_a_cero(x);
    exporta_huella(trozo, bytes, x->identidad);
    /* The mark of the restored state is that of its track in the project it comes from: with it and with that
     * project, a reopened project exports without SAVE as long as nothing is touched. */
    huella_del_trabajo(x, trozo, bytes, trabajo);
    exporta_marca_restaurada(x->sesion, estado_marca_de(trozo), trabajo, proyecto);
    pthread_mutex_unlock(&x->contexto);
}

/* --- the service ---------------------------------------------------------- */
static void atiende(Extras *x)
{
    Estado *e = x->estado;
    if (__atomic_load_n(&e->escritores, __ATOMIC_SEQ_CST)) return;     /* a setter in progress: the snapshot waits for it to leave */
    uint32_t orden = e_cambia(&e->extras_orden, EXP_NADA);
    if (orden) e_pon(&e->extras_ocupado, 2);
    if (!x->sesion) {
        if (orden) e_pon(&e->extras_ocupado, 0);
        return;
    }
    unsigned revision = exporta_revision(x->sesion);
    if (orden == EXP_RUTA) exporta_pasa_ruta(x->sesion);
    else if (orden == EXP_SI || orden == EXP_NO || orden == EXP_OK) exporta_responde(x->sesion, orden);
    else if (orden == EXP_TRACK || orden == EXP_BOUNCE) arma(x, orden);
    else if (orden == EXP_PROGRAM) foto_de_program(x);
    uint32_t caja = exporta_dialogo(x->sesion);
    /* What the dialog lets you press changes: the page is rebuilt on the next idle. A text that
     * merely advances is published by the view on its own. */
    if (e_cambia(&x->caja, caja) != caja || (orden && exporta_revision(x->sesion) != revision)) e_pon(x->aviso, 1);
    /* Another press may already have requested the next thing. */
    if (caja == EXP_REPOSO) cas(&e->extras_ocupado, 2, 0);
    /* With the dialog closed the source is free again: the stems worker, which is asleep, looks again. */
    if (!e_u(&e->extras_ocupado)) estado_llama(e, TIMBRE_STEMS);
}

/* While something is under way (an order or the dialog open, a save window, a context waiting to be
 * zeroed, a snapshot requested by another instance's Bounce, or it has just been called) it takes a turn every
 * 20 ms, as always. When nothing is left, it sleeps until it is called (TIMBRE_EXTRAS): an Extras
 * button, a save, a restored state, another instance's Bounce or the close. At rest it does not
 * wake up. */
static void *servicio(void *arg)
{
    Extras *x = arg;
    const struct timespec pausa = {0, 20 * 1000 * 1000};
    unsigned llamadas = 1;      /* the first turn always looks */
    while (!e_u(&x->parar)) {
        /* First the calls are collected and then it looks: whatever anyone leaves from here on comes with
         * its call, and the wait below returns at once. No notification is lost. */
        llamadas += estado_llamadas(x->estado, TIMBRE_EXTRAS);
        int observa = 0, en_marcha = 1;         /* if someone else holds the context (saving or restoring), it looks again */
        if (!pthread_mutex_trylock(&x->contexto)) {
            if (e_u(&x->invalidado) && e_cambia(&x->invalidado, 0)) contexto_a_cero(x);
            if (x->ventana) {
                --x->ventana;
                observa = 1;
            }
            if (e_u(&x->estado->extras_ocupado)) atiende(x);
            /* The current snapshot requested by another instance's Bounce. With a setter in progress, it waits for it to leave. */
            int pedida = x->sesion && exporta_pide_ahora(x->sesion);
            if (pedida && !__atomic_load_n(&x->estado->escritores, __ATOMIC_SEQ_CST)) {
                foto_de_ahora(x);
                pedida = 0;
            }
            en_marcha = x->ventana || e_u(&x->invalidado) || e_u(&x->estado->extras_ocupado) || pedida;
            pthread_mutex_unlock(&x->contexto);
        }
        if (observa) exporta_observa();
        if (en_marcha || llamadas) {
            llamadas = 0;
            nanosleep(&pausa, NULL);
        } else {
            estado_duerme(x->estado, TIMBRE_EXTRAS);
            llamadas = 1;
        }
    }
    return NULL;
}

/* Another instance calls this one's service: it does not block. */
static void llama_al_servicio(void *de) { estado_llama(((Extras *)de)->estado, TIMBRE_EXTRAS); }

int extras_arranca(Extras *x, Estado *e, Trabajos *t, const Motor *m, uint32_t *aviso)
{
    memset(x, 0, sizeof *x);
    x->estado = e;
    x->trabajos = t;
    x->motor = m;
    x->aviso = aviso;
    if (pthread_mutex_init(&x->contexto, NULL)) return 0;
    x->copia = malloc(estado_bytes());
    x->trabajo = malloc(estado_bytes());
    x->sesion = x->copia && x->trabajo ? exporta_crea(llama_al_servicio, x) : NULL;
    pthread_attr_t atributos;
    if (x->sesion && !pthread_attr_init(&atributos)) {
        pthread_attr_setstacksize(&atributos, 256u * 1024u);
        x->con_hilo = !pthread_create(&x->hilo, &atributos, servicio, x);
        pthread_attr_destroy(&atributos);
    }
    if (x->con_hilo) return 1;
    exporta_destruye(x->sesion);
    x->sesion = NULL;
    free(x->copia);
    free(x->trabajo);
    x->copia = x->trabajo = NULL;
    pthread_mutex_destroy(&x->contexto);
    return 0;
}

void extras_para(Extras *x)
{
    e_pon(&x->parar, 1);
    estado_llama(x->estado, TIMBRE_EXTRAS);     /* the service wakes up and finishes */
    if (x->con_hilo) pthread_join(x->hilo, NULL);
    x->con_hilo = 0;
    exporta_destruye(x->sesion);
    x->sesion = NULL;
    /* Bounce gathers snapshots from all instances: this one's may be in another's worker, which
     * already knows it is being cancelled. Until it releases it, the recording cannot be freed. */
    const struct timespec pausa = {0, 1000 * 1000};
    while (e_u(&x->fotos)) nanosleep(&pausa, NULL);
    free(x->copia);
    free(x->trabajo);
    x->copia = x->trabajo = NULL;
    pthread_mutex_destroy(&x->contexto);
}
