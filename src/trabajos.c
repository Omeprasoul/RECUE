#include "camara.h"
#include "trabajos.h"
#include "analisis.h"
#include "analisis/blocks_tempo.h"
#include "exporta.h"
#include "paginas.h"
#include "variantes.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { PRESUPUESTO_VARIANTES = 104 * 1024 * 1024 };

static uint64_t epocas;

static uint64_t ahora_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/* Waits for whoever may have seen a sample that is already retired: the audio block in progress and the
 * getters, setters and texts that were inside. Whoever arrives later no longer sees it. */
static void espera_motor(const Estado *e)
{
    uint32_t visto = __atomic_load_n(&e->en_bloque, __ATOMIC_SEQ_CST);
    while ((visto & 1) && __atomic_load_n(&e->en_bloque, __ATOMIC_SEQ_CST) == visto) usleep(200);
    while (__atomic_load_n(&e->lectores, __ATOMIC_SEQ_CST)) usleep(200);
}

/* --- loading -------------------------------------------------------------- */
/* Only the load worker frees them: whatever it has in hand (a draw, a
 * tempo review) stays alive until it looks at the mailbox again. */
static void libera_retiradas(Trabajos *t, Muestra *lista)
{
    while (t->aplazadas) {              /* the ones that were waiting for an export are looked at again */
        Muestra *siguiente = t->aplazadas->siguiente;
        t->aplazadas->siguiente = lista;
        lista = t->aplazadas;
        t->aplazadas = siguiente;
    }
    if (!lista) return;
    pthread_mutex_lock(&t->fuente);
    espera_motor(t->estado);
    while (lista) {
        Muestra *siguiente = lista->siguiente;
        /* Whoever pinned it did so while looking at it inside the state, and those have already been waited
         * for: if nobody holds it now, nobody can reach it any more. */
        if (__atomic_load_n(&lista->retenida, __ATOMIC_ACQUIRE)) {
            lista->siguiente = t->aplazadas;
            t->aplazadas = lista;
        } else muestra_libera(lista);
        lista = siguiente;
    }
    pthread_mutex_unlock(&t->fuente);
}

Muestra *trabajos_fija(Trabajos *t)
{
    Estado *e = t->estado;
    estado_entra(e);
    Muestra *m = estado_muestra(e);
    if (m) __atomic_fetch_add(&m->retenida, 1, __ATOMIC_ACQ_REL);
    estado_sale(e);
    return m;
}

void trabajos_suelta(Trabajos *t, Muestra *m)
{
    if (!m) return;
    __atomic_fetch_sub(&m->retenida, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_lock(&t->buzon);      /* if it was already retired, the load worker frees it */
    t->repasa = 1;
    pthread_cond_signal(&t->hay);
    pthread_mutex_unlock(&t->buzon);
}

Mezcla *trabajos_cambia_mezcla(Trabajos *t, Muestra *m, Mezcla *nueva)
{
    pthread_mutex_lock(&t->fuente);     /* the preparer is not halfway through a variant */
    /* The variants are retired first and the mix is swapped afterwards: whoever already sees the new mix
     * finds no variant in the slots made with the previous one. */
    if (m->variantes)
        for (unsigned ranura = 0; ranura < RANURAS; ++ranura) variantes_retira(m->variantes, ranura);
    Mezcla *vieja = __atomic_exchange_n(&m->mezcla, nueva, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&t->fuente);
    estado_llama(t->estado, TIMBRE_PREPARA);    /* the variants are prepared again with the new mix */
    espera_motor(t->estado);            /* the audio block in progress may have read the previous one */
    return vieja;
}

static int hay_relevo(void *contexto)
{
    Trabajos *t = contexto;
    return __atomic_load_n(&t->relevo, __ATOMIC_ACQUIRE) || __atomic_load_n(&t->parar, __ATOMIC_ACQUIRE);
}

/* Puts a draw on the pads: the ones without a star are emptied and receive, in
 * order, the drawn points, with the colour of the waveform at that point. */
static void publica_reparto(Estado *e, const Muestra *m, unsigned mascara, const size_t puntos[16])
{
    uint32_t cambian = 0xffffu & ~e_u(&e->favoritos);
    unsigned siguiente = 0;
    __atomic_fetch_or(&e->borrados, cambian, __ATOMIC_ACQ_REL);
    for (unsigned p = 0; p < PADS; p++) {
        if (!(cambian & (1u << p))) continue;
        unsigned candidato = siguiente++;
        EstadoPad *pad = &e->pad[p];
        e_pon(&pad->asignado, 0);
        e_pon_f(&pad->start, 0.f);
        e_pon_f(&pad->end, 1.f);
        e_pon(&pad->fin, FIN_MANUAL);
        e_pon(&pad->color, 0);
        /* A pad that AUTODETECT replaces is a new pad: it starts at 100 % (by design).
         * In RE:CUE 0.5.1 it keeps whatever LEVEL it had. */
        e_pon_f(&pad->level, 1.f);
        if (mascara & (1u << candidato)) {
            size_t en = puntos[candidato];
            e_pon_f(&pad->start, (float)((double)en / (m->frames - 1)));
            e_pon(&pad->color, rcu_chroma090_at(m->analisis->croma, en));
            e_pon(&pad->asignado, 1);
        }
    }
    if (cambian == 0xffffu) {   /* with no stars the whole bank is new: back to A01 */
        e_pon(&e->seleccion, 0);
        e_pon(&e->toque_pad, 0);
    }
}

/* AUTODETECT on the active recording. If a load arrives, the draw is abandoned. */
static void sortea_activa(Trabajos *t)
{
    Estado *e = t->estado;
    Muestra *m = __atomic_load_n(&e->activa, __ATOMIC_SEQ_CST);
    uint32_t estrellas = e_u(&e->favoritos);
    /* With all 16 pads starred there is nothing to distribute. */
    if (m && m->analisis && m->frames > 1 && (estrellas & 0xffffu) != 0xffffu) {
        size_t conservados[16], puntos[16];
        unsigned n = 0, mascara = 0;
        for (unsigned p = 0; p < PADS; p++)
            if (estrellas & (1u << p)) conservados[n++] = (size_t)round((double)e_f(&e->pad[p].start) * (m->frames - 1));
        int hecha = !analisis_sortea(m->analisis, m->pcm, m->frames, m->rate, e_u(&e->deteccion), conservados, n, puntos,
                                     &mascara, hay_relevo, t);
        if (hecha && !hay_relevo(t) && __atomic_load_n(&e->activa, __ATOMIC_SEQ_CST) == m) publica_reparto(e, m, mascara, puntos);
    }
}

/* Re-detect BPM on the active recording: the acoustic pulse and, if it is not periodic, the
 * meter reading with the model. A BPM typed in by hand in the meantime overrides the result. */
static void revisa_activa(Trabajos *t)
{
    Estado *e = t->estado;
    Muestra *m = __atomic_load_n(&e->activa, __ATOMIC_SEQ_CST);
    if (!m || e_u(&m->revision) != REVISION_EN_CURSO) return;
    uint32_t original = e_u(&e->bpm_corregido);
    BlocksTempoEvidence prueba;
    double acustico = blocks_pulse(m->pcm, m->frames, m->rate, hay_relevo, t, &prueba);
    double bpm = prueba.periodic ? acustico : blocks_meter(m->pcm, m->frames, m->rate, acustico, &prueba, hay_relevo, t);
    if (hay_relevo(t) || __atomic_load_n(&e->activa, __ATOMIC_SEQ_CST) != m) return;
    if (e_u(&m->revision) != REVISION_EN_CURSO) return;
    if (bpm > 0) {
        uint32_t nuevo = (uint32_t)lround(100. * bpm);
        if (__atomic_compare_exchange_n(&e->bpm_corregido, &original, nuevo, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            __atomic_fetch_add(&e->retoque, 1, __ATOMIC_ACQ_REL);
    }
    uint32_t en_curso = REVISION_EN_CURSO;
    __atomic_compare_exchange_n(&m->revision, &en_curso, bpm > 0 ? REVISION_NADA : REVISION_SIN_PULSO, 0, __ATOMIC_ACQ_REL,
                                __ATOMIC_ACQUIRE);
}

static int hay_peticion(const Estado *e) { return e_u(&e->pide_sorteo) || e_u(&e->pide_revision); }

/* What the load worker publishes (another recording, another distribution of slices, another BPM, the source
 * free again) is work for the variant preparer and for the stems worker, which are asleep. */
static void llama_a_los_que_duermen(Estado *e)
{
    estado_llama(e, TIMBRE_PREPARA);
    estado_llama(e, TIMBRE_STEMS);
}

/* --- takes from the MPC's temporary folders ----------------------------------
 * The MPC deletes its temporary files: a take from there is first copied to the working folder,
 * and the copy is what gets loaded and what the project points to. */
static int es_temporal(const char *ruta)
{
    return strstr(ruta, "/Temporary Files/Temporary Samples/") || strstr(ruta, "/Temporary Files/Temporary Recordings/");
}

static uint32_t palabra(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* The title the MPC writes into the WAV (LIST/INFO/INAM) is the name the musician sees;
 * the temporary file's name says nothing. */
static int titulo_riff(FILE *f, off_t largo, char nombre[96])
{
    unsigned char h[12];
    if (largo < 12 || fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    uint64_t declarado = (uint64_t)palabra(h + 4) + 8;
    if (declarado > (uint64_t)largo) return 0;
    off_t fin = (off_t)declarado;
    for (off_t en = 12; en + 8 <= fin;) {
        if (fseeko(f, en, SEEK_SET) || fread(h, 1, 8, f) != 8) return 0;
        uint32_t tam = palabra(h + 4);
        if ((uint64_t)tam > (uint64_t)(fin - en - 8)) return 0;
        const off_t limite = en + 8 + tam;
        if (!memcmp(h, "LIST", 4) && tam >= 4 && fread(h + 8, 1, 4, f) == 4 && !memcmp(h + 8, "INFO", 4)) {
            for (off_t marca = en + 12; marca + 8 <= limite;) {
                if (fseeko(f, marca, SEEK_SET) || fread(h, 1, 8, f) != 8) return 0;
                uint32_t bytes = palabra(h + 4);
                if ((uint64_t)bytes > (uint64_t)(limite - marca - 8)) return 0;
                if (!memcmp(h, "INAM", 4) && bytes && bytes < 96 - 4) {
                    if (fread(nombre, 1, bytes, f) != bytes) return 0;
                    nombre[bytes] = 0;
                    size_t n = strlen(nombre);
                    while (n && nombre[n - 1] == ' ') nombre[--n] = 0;
                    if (!n || nombre[0] == '.' || nombre[0] == ' ') return 0;
                    for (size_t i = 0; i < n; ++i)
                        if ((unsigned char)nombre[i] < 32 || strchr("/\\:<>\"|?*", nombre[i])) return 0;
                    if (n < 4 || strcasecmp(nombre + n - 4, ".wav")) memcpy(nombre + n, ".wav", 5);
                    return 1;
                }
                marca += 8 + (off_t)bytes + (bytes & 1u);
            }
        }
        en = limite + (tam & 1u);
    }
    return 0;
}

static void quita_copia(char *ruta)
{
    if (!ruta[0]) return;
    unlink(ruta);
    char *barra = strrchr(ruta, '/');
    if (barra) {
        *barra = 0;
        rmdir(ruta);
    }
    ruta[0] = 0;
}

static int copia_de_proyecto(const char *origen, char destino[RUTA_MAX], int (*parar)(void *), void *contexto)
{
    char carpeta[RUTA_MAX], titulo[96], propia[RUTA_MAX];
    destino[0] = 0;
    if (!carpeta_trabajo(propia, sizeof propia, "Project Audio")) return 0;
    int n = snprintf(carpeta, sizeof carpeta, "%s/import-XXXXXX", propia);
    if (n < 0 || n >= (int)sizeof carpeta || !mkdtemp(carpeta)) return 0;
    FILE *entrada = fopen(origen, "rb"), *salida = NULL;
    int bien = 0;
    if (entrada && !fseeko(entrada, 0, SEEK_END)) {
        off_t largo = ftello(entrada);
        const char *nombre = strrchr(origen, '/');
        nombre = nombre ? nombre + 1 : origen;
        const char *extension = strrchr(nombre, '.');
        if (largo > 0 && extension && !strcasecmp(extension, ".wav") && !fseeko(entrada, 0, SEEK_SET) &&
            titulo_riff(entrada, largo, titulo)) nombre = titulo;
        n = snprintf(destino, RUTA_MAX, "%s/%s", carpeta, nombre);
        if (largo > 0 && largo <= 512 * 1024 * 1024 && n >= 0 && n < RUTA_MAX && !fseeko(entrada, 0, SEEK_SET)) {
            salida = fopen(destino, "wbx");
            if (salida) {
                unsigned char zona[32768];
                off_t quedan = largo;
                while (quedan && !(parar && parar(contexto))) {
                    const size_t cuenta = quedan > (off_t)sizeof zona ? sizeof zona : (size_t)quedan;
                    if (fread(zona, 1, cuenta, entrada) != cuenta || fwrite(zona, 1, cuenta, salida) != cuenta) break;
                    quedan -= (off_t)cuenta;
                }
                bien = !quedan && fgetc(entrada) == EOF && !ferror(entrada) && !fflush(salida);
                if (fclose(salida)) bien = 0;
                if (!bien) unlink(destino);
            }
        }
    }
    if (entrada) fclose(entrada);
    if (!bien) {
        rmdir(carpeta);
        destino[0] = 0;
    }
    return bien;
}

/* --- what the wait screen says about the load -------------------------------- */
static void avance_mp3(void *contexto, unsigned fase, unsigned frames, unsigned total)
{
    Estado *e = ((Trabajos *)contexto)->estado;
    e_pon_f(&e->avance, total ? (float)((double)frames / total) : 0);
    e_pon(&e->etapa, fase == 1 ? ETAPA_MP3_LEE : ETAPA_MP3_DESCODIFICA);
}

static void etapa_analisis(void *contexto, int cual)
{
    static const uint32_t etapas[] = {ETAPA_BPM, ETAPA_TONALIDAD, ETAPA_ONDA};
    e_pon(&((Trabajos *)contexto)->estado->etapa, etapas[cual]);
}

/* --- preview ----------------------------------------------------------------- */
static int prueba_parar(void *contexto)
{
    Trabajos *t = contexto;
    return __atomic_load_n(&t->parar, __ATOMIC_ACQUIRE) || __atomic_load_n(&t->relevo, __ATOMIC_ACQUIRE) ||
           e_u(&t->estado->prueba_pide) != __atomic_load_n(&t->prueba_ficha, __ATOMIC_ACQUIRE);
}

/* Reads the beginning of the requested audio and, if it is still wanted, hands it to the engine. */
static void lee_prueba(Trabajos *t, const char *ruta, uint32_t ficha)
{
    Estado *e = t->estado;
    char motivo[64];
    const Carga aviso = {t, prueba_parar, NULL};
    Muestra *lista = muestra_carga(ruta, motivo, sizeof motivo, PRUEBA_SEGUNDOS, &aviso);
    pthread_mutex_lock(&t->buzon);
    uint32_t pide = e_u(&e->prueba_pide), resultado;
    if (pide != ficha) {                /* no longer wanted, or another one is wanted */
        muestra_libera(lista);
        resultado = (pide & 1u) ? PRUEBA_NADA : PRUEBA_FUERA;
    } else if (!lista) {
        estado_calla_prueba(e);
        resultado = PRUEBA_FALLO;
    } else {
        Muestra *vieja = __atomic_exchange_n(&e->prueba, lista, __ATOMIC_SEQ_CST);
        if (vieja) {
            vieja->siguiente = t->retiradas;
            t->retiradas = vieja;
        }
        e_pon(&e->prueba_lista, ficha);
        resultado = PRUEBA_LISTA;
    }
    __atomic_store_n(&t->prueba_resultado, resultado, __ATOMIC_RELEASE);
    __atomic_store_n(&t->prueba_en_curso, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&t->buzon);
}

static void *hilo_carga(void *arg)
{
    Trabajos *t = arg;
    Estado *e = t->estado;
    for (;;) {
        char ruta[RUTA_MAX], ruta_prueba[RUTA_MAX] = "";
        pthread_mutex_lock(&t->buzon);
        while (!t->pendiente && !t->prueba_pendiente && !hay_peticion(e) && !t->retiradas && !t->repasa &&
               !__atomic_load_n(&t->parar, __ATOMIC_ACQUIRE))
            pthread_cond_wait(&t->hay, &t->buzon);
        t->repasa = 0;
        int parar = (int)__atomic_load_n(&t->parar, __ATOMIC_ACQUIRE);
        int cargar = t->pendiente && !parar;
        int material_nuevo = 0, conserva = 0;
        int probar = t->prueba_pendiente && !parar;
        uint32_t ficha = t->prueba_ficha;
        if (t->prueba_pendiente) memcpy(ruta_prueba, t->prueba_ruta, sizeof ruta_prueba);
        t->prueba_pendiente = 0;
        int pedido = !cargar && !parar && hay_peticion(e);
        if (pedido) e_pon(&e->ocupado, 1);      /* before picking it up: it is never seen as free with the job half done */
        int revisar = pedido && e_cambia(&e->pide_revision, 0);
        int sortear = pedido && !revisar && e_u(&e->pide_sorteo);
        Muestra *retiradas = t->retiradas;
        t->retiradas = NULL;
        if (sortear) __atomic_fetch_sub(&e->pide_sorteo, 1, __ATOMIC_ACQ_REL);
        if (cargar) {
            memcpy(ruta, t->pedida, sizeof ruta);
            material_nuevo = t->pedida_nueva;
            conserva = t->pedida_conserva;
            t->pendiente = 0;
            __atomic_store_n(&t->relevo, 0, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&t->buzon);
        libera_retiradas(t, retiradas);
        if (parar) break;
        if (revisar || sortear) {
            e_pon(&e->etapa, revisar ? ETAPA_REVISION : ETAPA_AUTODETECT);
            e_pon(t->aviso, 1);
            if (revisar) revisa_activa(t);
            else sortea_activa(t);
            pthread_mutex_lock(&t->buzon);
            if (!t->pendiente && !hay_peticion(e)) {
                e_pon(&e->ocupado, 0);
                e_pon(t->aviso, 1);
            }
            pthread_mutex_unlock(&t->buzon);
            llama_a_los_que_duermen(e);
        }
        if (probar) {
            if (cargar) {               /* a load arrived: the preview is dropped */
                __atomic_store_n(&t->prueba_resultado, PRUEBA_FUERA, __ATOMIC_RELEASE);
                __atomic_store_n(&t->prueba_en_curso, 0, __ATOMIC_RELEASE);
            } else lee_prueba(t, ruta_prueba, ficha);
        }
        if (!cargar) continue;

        char motivo[64] = "", copia[RUTA_MAX] = "";
        const Carga aviso = {t, hay_relevo, avance_mp3};
        Muestra *nueva = NULL;
        if (es_temporal(ruta) && !copia_de_proyecto(ruta, copia, hay_relevo, t)) snprintf(motivo, sizeof motivo, "PROJECT COPY FAIL");
        else nueva = muestra_carga(copia[0] ? copia : ruta, motivo, sizeof motivo, 0, &aviso);
        if (nueva) {
            exporta_fichero(nueva->ruta, nueva->fichero);       /* so that this file and no other is copied into the project */
            nueva->epoca = __atomic_add_fetch(&epocas, 1, __ATOMIC_ACQ_REL);
            nueva->del_navegador = material_nuevo != 0;
            nueva->variantes = variantes_crea(PRESUPUESTO_VARIANTES);
            if (!nueva->variantes) {
                muestra_libera(nueva);
                nueva = NULL;
                snprintf(motivo, sizeof motivo, "OUT OF RAM");
            }
        }
        size_t puntos[16];
        unsigned mascara = 0;
        int abandonada = 0, sorteada = 0;
        if (nueva) {
            nueva->analisis = calloc(1, sizeof *nueva->analisis);
            if (!nueva->analisis) {
                muestra_libera(nueva);
                nueva = NULL;
                snprintf(motivo, sizeof motivo, "OUT OF RAM");
            } else if (analisis_de_carga(nueva->pcm, nueva->frames, nueva->rate, material_nuevo, nueva->analisis, hay_relevo,
                                         etapa_analisis, t)) {
                abandonada = 1;
            } else {
                nueva->bpm = nueva->analisis->bpm;
                if (material_nuevo && nueva->frames > 1) {
                    sorteada = !analisis_sortea(nueva->analisis, nueva->pcm, nueva->frames, nueva->rate, e_u(&e->deteccion),
                                                NULL, 0, puntos, &mascara, hay_relevo, t);
                    abandonada = hay_relevo(t);
                }
            }
        }
        if (nueva && !abandonada) e_pon(&e->etapa, ETAPA_FINAL);
        pthread_mutex_lock(&t->buzon);
        int relevada = t->pendiente || abandonada;      /* another request arrived while loading */
        if (!relevada) {
            snprintf(t->motivo, sizeof t->motivo, "%s", motivo);
            if (nueva && material_nuevo) {
                estado_material_nuevo(e);
                if (sorteada) publica_reparto(e, nueva, mascara, puntos);
            }
            if (nueva) {
                camara_nueva(e, nueva->frames);
                e_pon(&e->menu_tempo, 0);
            }
            if (nueva || !conserva) {   /* a failed load from the browser leaves the valid recording in place */
                Muestra *vieja = __atomic_exchange_n(&e->activa, nueva, __ATOMIC_SEQ_CST);
                if (vieja) {
                    vieja->siguiente = t->retiradas;
                    t->retiradas = vieja;
                }
            }
            __atomic_store_n(&t->fase, nueva ? CARGA_HECHA : CARGA_FALLO, __ATOMIC_RELEASE);
            t->hecha_nueva = material_nuevo;
            ++t->hechas;
            e_pon(&e->ocupado, 0);
            e_pon(t->aviso, 1);
        }
        pthread_mutex_unlock(&t->buzon);
        llama_a_los_que_duermen(e);
        if (relevada) muestra_libera(nueva);
        if (relevada || !nueva) quita_copia(copia);
    }
    return NULL;
}

void trabajos_carga(Trabajos *t, const char *ruta, int nueva, int conserva)
{
    Estado *e = t->estado;
    pthread_mutex_lock(&t->buzon);
    e_pon(&e->etapa, ETAPA_CARGA);
    e_pon_f(&e->avance, 0);
    e_pon(&e->ocupado, 1);      /* with the mailbox held: the worker does not clear it because of the previous load */
    e_pon(&e->stems_flujo, FLUJO_REPOSO);       /* the stems question or warning of the previous recording is withdrawn */
    Muestra *vieja = conserva ? NULL : __atomic_exchange_n(&e->activa, NULL, __ATOMIC_SEQ_CST);
    if (vieja) {
        vieja->siguiente = t->retiradas;
        t->retiradas = vieja;
    }
    snprintf(t->pedida, sizeof t->pedida, "%s", ruta);
    t->pedida_nueva = nueva;
    t->pedida_conserva = conserva;
    t->pendiente = 1;
    e_pon(&e->pide_sorteo, 0);         /* what was requested was for the recording that is going away */
    e_pon(&e->pide_revision, 0);
    __atomic_store_n(&t->relevo, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&t->fase, CARGA_EN_CURSO, __ATOMIC_RELEASE);
    snprintf(t->motivo, sizeof t->motivo, "LOADING");
    pthread_cond_signal(&t->hay);
    pthread_mutex_unlock(&t->buzon);
}

uint32_t trabajos_fase(const Trabajos *t) { return __atomic_load_n(&t->fase, __ATOMIC_ACQUIRE); }

void trabajos_prueba(Trabajos *t, const char *ruta, uint32_t ficha)
{
    pthread_mutex_lock(&t->buzon);
    snprintf(t->prueba_ruta, sizeof t->prueba_ruta, "%s", ruta);
    __atomic_store_n(&t->prueba_ficha, ficha, __ATOMIC_RELEASE);
    t->prueba_pendiente = 1;
    __atomic_store_n(&t->prueba_en_curso, 1, __ATOMIC_RELEASE);
    pthread_cond_signal(&t->hay);
    pthread_mutex_unlock(&t->buzon);
}

int trabajos_prueba_pedida(Trabajos *t, uint32_t ficha) { return __atomic_load_n(&t->prueba_ficha, __ATOMIC_ACQUIRE) == ficha; }

int trabajos_ocupado(Trabajos *t)
{
    const Estado *e = t->estado;
    return trabajos_fase(t) == CARGA_EN_CURSO || e_u(&e->ocupado) || hay_peticion(e) ||
           __atomic_load_n(&t->prueba_en_curso, __ATOMIC_ACQUIRE);
}

uint32_t trabajos_novedad(Trabajos *t, char *motivo, size_t cap, int *nueva)
{
    uint32_t fase = CARGA_NADA;
    pthread_mutex_lock(&t->buzon);
    if (t->vistas != t->hechas) {
        t->vistas = t->hechas;
        fase = __atomic_load_n(&t->fase, __ATOMIC_ACQUIRE);
        if (fase != CARGA_HECHA && fase != CARGA_FALLO) fase = CARGA_NADA;    /* another one is already under way: that one will be reported */
        snprintf(motivo, cap, "%s", t->motivo);
        *nueva = t->hecha_nueva;
    }
    pthread_mutex_unlock(&t->buzon);
    return fase;
}

uint32_t trabajos_novedad_prueba(Trabajos *t) { return __atomic_exchange_n(&t->prueba_resultado, PRUEBA_NADA, __ATOMIC_ACQ_REL); }

/* --- variant preparer ---------------------------------------------------- */
typedef struct {
    float start, end;
    int asignado, semitonos, activa;
    double relacion;
} Receta;

/* How far the variant of a slot has to be ready. Level 0: what is
 * playing or awaiting a hit, one second ahead. Level 1: the start of
 * each slice. Level 2: a long margin for what is playing or being held. */
static size_t meta_de(const Estado *e, const Muestra *sm, unsigned ranura, const Receta *r, unsigned nivel, size_t longitud)
{
    unsigned rate = sm->rate;
    unsigned cabeza = e_u(&e->cabezas[ranura]);
    unsigned demanda = e_u(&e->demanda);
    double en = cabeza ? fmax(0, (cabeza - 1 - floor(r->start * (double)(sm->frames - 1))) * r->relacion) : 0;
    double meta = 0;
    if (nivel == 0) {
        if (cabeza || (demanda & (1u << ranura))) meta = en + rate;
    } else if (nivel == 1) meta = fmax(rate, 16385);
    else if (cabeza || (e_u(&e->sostener) & (1u << ranura))) meta = rate * (20 + 6 * floor(en / (6.0 * rate)));
    return (size_t)fmin((double)longitud, ceil(meta));
}

static int elige(Trabajos *t, const Muestra *sm, const Receta recetas[RANURAS], unsigned *ranura, size_t *meta)
{
    const Estado *e = t->estado;
    for (unsigned nivel = 0; nivel < 3; ++nivel) {
        /* First what is playing or was requested; when preparing starts ahead of time, the selected slice first. */
        unsigned desde = nivel == 1 ? e_u(&e->seleccion) : t->turno;
        for (unsigned n = 0; n < RANURAS; ++n) {
            unsigned p = (desde + n) % RANURAS;
            const Receta *r = recetas + p;
            if ((t->saltar & (1u << p)) || !r->activa || !r->asignado || (!r->semitonos && r->relacion == 1) ||
                !(r->relacion >= .5 && r->relacion <= 2 && r->end > r->start)) continue;
            if (variantes_fallida(sm->variantes, p, r->start, r->end, r->semitonos, r->relacion)) continue;
            Variante *v = variantes_receta(sm->variantes, p, r->start, r->end, r->semitonos, r->relacion);
            size_t lista = v ? __atomic_load_n(&v->lista, __ATOMIC_ACQUIRE) : 0;
            size_t objetivo = meta_de(e, sm, p, r, nivel, v ? v->frames : SIZE_MAX);
            if (lista < objetivo) {
                size_t tramo = nivel ? 4096 : 32768;
                *ranura = p;
                *meta = lista + (objetivo - lista > tramo ? tramo : objetivo - lista);
                return 1;
            }
        }
    }
    return 0;
}

/* One step: brings the recipes up to date, retires what is no longer valid and advances one chunk
 * of the most urgent variant. Returns 0 if there was nothing to do. */
static int prepara(Trabajos *t, Muestra *sm)
{
    Estado *e = t->estado;
    Variantes *banco = sm->variantes;
    TempoHost tempo = {0};
    int tempo_ok = estado_tempo_lee(&e->tempo, &tempo);
    Receta recetas[RANURAS];
    for (unsigned p = 0; p < RANURAS; ++p) {
        Receta *r = recetas + p;
        int cancion = p == RANURA_CANCION;
        r->start = cancion ? 0 : limita01(e_f(&e->pad[p].start));
        r->end = cancion ? 1 : fin_de(e, p);
        r->asignado = cancion || e_u(&e->pad[p].asignado);
        r->semitonos = cancion || !tono_activo(e, p) ? 0 : key_de(e, p);
        r->activa = duracion_de(e, sm, p, &tempo, tempo_ok, &r->relacion);
        if (!r->asignado || !r->activa || (!r->semitonos && r->relacion == 1) ||
            !variantes_receta(banco, p, r->start, r->end, r->semitonos, r->relacion))
            variantes_retira(banco, p);
    }
    variantes_recoge(banco, &e->en_bloque);
    if (t->saltar && ahora_ms() >= t->reintento_ms) t->saltar = 0;
    unsigned ranura;
    size_t meta;
    if (!elige(t, sm, recetas, &ranura, &meta)) return 0;
    const Receta *r = recetas + ranura;
    if (variantes_avanza(banco, ranura, muestra_pcm(sm), sm->frames, r->start, r->end, r->semitonos, r->relacion, meta)) {
        t->saltar |= 1u << ranura;
        t->reintento_ms = ahora_ms() + 300;
    }
    t->turno = (ranura + 1) % RANURAS;
    return 1;
}

/* Something is playing or a hit is waiting for its variant: the preparer stays ahead of playback. */
static int algo_suena(const Estado *e)
{
    if (e_u(&e->demanda)) return 1;
    for (unsigned ranura = 0; ranura < RANURAS; ++ranura)
        if (e_u(&e->cabezas[ranura])) return 1;
    return 0;
}

/* While something is under way (something is playing, a variant half done, a retry or a retirement pending,
 * or it has just been called) it looks at the state every 20 ms, as always. When nothing is left, it sleeps
 * until it is called (TIMBRE_PREPARA): a setter, the engine (a hit, or something that starts playing), a host
 * tempo change, the load worker or the stems worker. At rest it does not wake up. */
static void *hilo_prepara(void *arg)
{
    Trabajos *t = arg;
    Estado *e = t->estado;
    unsigned llamadas = 1;      /* the first pass always looks */
    while (!__atomic_load_n(&t->parar, __ATOMIC_ACQUIRE)) {
        /* Calls are collected first and the state is looked at afterwards: whatever someone leaves from here on
         * comes with its own call, and the wait below returns at once. No notification is lost. */
        llamadas += estado_llamadas(e, TIMBRE_PREPARA);
        int hizo = 0, pendiente = 0;
        if (hay_peticion(e)) {  /* the requester cannot wake the load worker: this thread, which it does call, does it */
            pthread_mutex_lock(&t->buzon);
            pthread_cond_signal(&t->hay);
            pthread_mutex_unlock(&t->buzon);
        }
        pthread_mutex_lock(&t->fuente);
        Muestra *sm = estado_muestra(e);
        if (sm && sm->variantes && !e_u(&e->ocupado)) {
            hizo = prepara(t, sm);
            pendiente = t->saltar || sm->variantes->retiradas;      /* a retry when it is due, or a retired variant that a voice is still reading */
        }
        pthread_mutex_unlock(&t->fuente);
        if (hizo) continue;
        if (llamadas || pendiente || algo_suena(e)) {
            llamadas = 0;
            usleep(20000);
            continue;
        }
        e_pon(&e->prepara_duerme, 1);
        estado_duerme(e, TIMBRE_PREPARA);
        e_pon(&e->prepara_duerme, 0);
        llamadas = 1;
    }
    return NULL;
}

/* --- lifetime -------------------------------------------------------------- */
int trabajos_arranca(Trabajos *t, Estado *estado, uint32_t *aviso)
{
    memset(t, 0, sizeof *t);
    t->estado = estado;
    t->aviso = aviso;
    pthread_mutex_init(&t->fuente, NULL);
    pthread_mutex_init(&t->buzon, NULL);
    pthread_cond_init(&t->hay, NULL);
    if (pthread_create(&t->hilo_carga, NULL, hilo_carga, t)) return 0;
    if (pthread_create(&t->hilo_prepara, NULL, hilo_prepara, t)) {
        __atomic_store_n(&t->parar, 1, __ATOMIC_RELEASE);
        pthread_mutex_lock(&t->buzon);
        pthread_cond_signal(&t->hay);
        pthread_mutex_unlock(&t->buzon);
        pthread_join(t->hilo_carga, NULL);
        return 0;
    }
    t->en_marcha = 1;
    return 1;
}

void trabajos_para(Trabajos *t)
{
    if (!t->en_marcha) return;
    __atomic_store_n(&t->parar, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&t->buzon);
    pthread_cond_signal(&t->hay);
    pthread_mutex_unlock(&t->buzon);
    estado_llama(t->estado, TIMBRE_PREPARA);    /* the preparer wakes up and finishes */
    pthread_join(t->hilo_carga, NULL);
    pthread_join(t->hilo_prepara, NULL);
    Muestra *ultima = __atomic_exchange_n(&t->estado->activa, NULL, __ATOMIC_SEQ_CST);
    Muestra *prueba = __atomic_exchange_n(&t->estado->prueba, NULL, __ATOMIC_SEQ_CST);
    espera_motor(t->estado);
    muestra_libera(ultima);
    muestra_libera(prueba);
    while (t->retiradas) {
        Muestra *siguiente = t->retiradas->siguiente;
        muestra_libera(t->retiradas);
        t->retiradas = siguiente;
    }
    while (t->aplazadas) {              /* the export is already stopped: nobody holds them */
        Muestra *siguiente = t->aplazadas->siguiente;
        muestra_libera(t->aplazadas);
        t->aplazadas = siguiente;
    }
    pthread_cond_destroy(&t->hay);
    pthread_mutex_destroy(&t->buzon);
    pthread_mutex_destroy(&t->fuente);
    t->en_marcha = 0;
}
