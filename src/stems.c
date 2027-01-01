/* The stems worker. See stems.h. */
#include "stems.h"
#include "analisis.h"
#include "paginas.h"
#include "stems_hilo.h"
#include "stems/stems010.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* What the 0.5.1 separator offers besides stems010.h (src/stems/final_onnx.cpp and storage.inc). */
RcuStems010 *rcu_stems027_separate_cached(const float *pcm, size_t n, unsigned hz, const char *model, const char *cache,
                                          unsigned long long id, RcuStemCancel010 stop, RcuStemProgress010 progress,
                                          void *ctx, int *status);
int rc8_mix_window(const RcuStems010 *s, const float *g, size_t first, size_t n, float *pcm);
/* (src/stems/stems_import8.inc) Copies a parts file that starts after `offset` into `target` and opens it. */
RcuStems010 *rc8_import_stream(FILE *input, const char *target, uint64_t identity, size_t frames, unsigned rate,
                               RcuStemCancel010 stop, void *ctx, off_t offset);
void rc8_drop_index(const char *path);

enum { NADA, BUSCA, FONDO, MODAL, MEZCLA, LIMPIA };
enum { REPOSO_US = 50000, TRAMO = 16384 };     /* rc8_mix_window accepts up to 16385 frames per call */
/* The 0.5.1 model: it is part of the name of its parts files. */
#define MODELO "b9de4956452b3c7a"
#define MODELO_N 0xb9de4956452b3c7aULL

/* --- the working copy ---------------------------------------------------------
 * The parts of a recording live in Stems/ in the working folder while some instance is using them,
 * as in 0.5.1: two instances with the same audio share the file, and it is deleted when the last one
 * lets go of it. Whatever a power-off leaves behind is swept the first time a worker starts with nobody using them. */
typedef struct Uso {
    struct Uso *siguiente;
    unsigned long long identidad;
    unsigned veces;
} Uso;
static pthread_mutex_t usos_cerrojo = PTHREAD_MUTEX_INITIALIZER;
static Uso *usos;
static int barrido;

static int ruta_de_trabajo(char *destino, size_t cap, unsigned long long identidad)
{
    char carpeta[RUTA_MAX];
    return carpeta_trabajo(carpeta, sizeof carpeta, "Stems") &&
           snprintf(destino, cap, "%s/spleeter4-" MODELO "-%016llx.srsstems", carpeta, identidad) < (int)cap;
}

static void uso_toma(unsigned long long identidad)
{
    pthread_mutex_lock(&usos_cerrojo);
    Uso *u = usos;
    while (u && u->identidad != identidad) u = u->siguiente;
    if (!u && (u = calloc(1, sizeof *u))) {
        u->identidad = identidad;
        u->siguiente = usos;
        usos = u;
    }
    if (u) ++u->veces;
    pthread_mutex_unlock(&usos_cerrojo);
}

static void uso_deja(unsigned long long identidad)
{
    pthread_mutex_lock(&usos_cerrojo);
    Uso **en = &usos;
    while (*en && (*en)->identidad != identidad) en = &(*en)->siguiente;
    if (*en && --(*en)->veces == 0) {
        Uso *u = *en;
        char fichero[RUTA_MAX + 96];
        *en = u->siguiente;
        free(u);
        if (ruta_de_trabajo(fichero, sizeof fichero, identidad)) {
            rc8_drop_index(fichero);
            unlink(fichero);
        }
    }
    pthread_mutex_unlock(&usos_cerrojo);
}

static void barre(void)
{
    char carpeta[RUTA_MAX], fichero[RUTA_MAX + 300];
    pthread_mutex_lock(&usos_cerrojo);
    if (!barrido && !usos && carpeta_trabajo(carpeta, sizeof carpeta, "Stems")) {
        DIR *d = opendir(carpeta);
        struct dirent *x;
        while (d && (x = readdir(d)))
            if (!strncmp(x->d_name, "spleeter4-", 10) && snprintf(fichero, sizeof fichero, "%s/%s", carpeta, x->d_name) < (int)sizeof fichero)
                unlink(fichero);
        if (d) closedir(d);
    }
    barrido = 1;
    pthread_mutex_unlock(&usos_cerrojo);
}

/* --- the stems file next to the audio -------------------------------------------
 * <audio>.recue-r-stems: a 56-byte header of our own and, after it and up to the end, the separator's
 * parts file as is. Little-endian integers at fixed offsets:
 *    0  magic "RCURSTEM"      8  version (1)          12  header bytes (56)
 *   16  audio identity        24  model               32  frames     36  sample rate
 *   40  bytes of the parts file                       48  fingerprint of the parts (the separator's)
 * It carries no checksum of its own: every field is checked against the file size or against the header of
 * the parts file, which repeats identity, model, frames, sample rate and fingerprint. */
#define SF_EXTENSION ".recue-r-stems"
enum { SF_CABECERA = 56, SF_VERSION = 1, SF_CRUDO = 44, SF_TROZO = 262144 };
static const char SF_MARCA[8] = {'R', 'C', 'U', 'R', 'S', 'T', 'E', 'M'};

static uint32_t sf_u32(const unsigned char *p) { uint32_t x; memcpy(&x, p, 4); return x; }
static uint64_t sf_u64(const unsigned char *p) { uint64_t x; memcpy(&x, p, 8); return x; }
static void sf_pon32(unsigned char *p, uint32_t x) { memcpy(p, &x, 4); }
static void sf_pon64(unsigned char *p, uint64_t x) { memcpy(p, &x, 8); }

static int sf_nombre(const char *audio, char *destino, size_t cap)
{
    return audio[0] && snprintf(destino, cap, "%s" SF_EXTENSION, audio) < (int)cap;
}

/* The header of a separator parts file matches ours. */
static int sf_crudo_casa(const unsigned char crudo[SF_CRUDO], const unsigned char cab[SF_CABECERA])
{
    return (!memcmp(crudo, "SPL4B2B1", 8) || !memcmp(crudo, "SPL4B2C1", 8)) && sf_u64(crudo + 8) == sf_u32(cab + 32) &&
           sf_u32(crudo + 16) == sf_u32(cab + 36) && sf_u64(crudo + 20) == sf_u64(cab + 24) &&
           sf_u64(crudo + 28) == sf_u64(cab + 16) && sf_u64(crudo + 36) == sf_u64(cab + 48);
}

/* Opens the stems file of an audio file if it is ours, is complete and belongs to that recording (identity 0:
 * to any recording). Leaves the header in `cab`. It never blocks waiting and never follows a symlink. */
static FILE *sf_abre(const char *audio, unsigned long long identidad, unsigned frames, unsigned rate, unsigned char cab[SF_CABECERA])
{
    char nombre[RUTA_MAX + 32];
    unsigned char crudo[SF_CRUDO];
    struct stat st;
    if (!sf_nombre(audio, nombre, sizeof nombre)) return NULL;
    int fd = open(nombre, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "rb");
    if (!f) {
        close(fd);
        return NULL;
    }
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && fread(cab, 1, SF_CABECERA, f) == SF_CABECERA && !memcmp(cab, SF_MARCA, 8) &&
        sf_u32(cab + 8) == SF_VERSION && sf_u32(cab + 12) == SF_CABECERA && sf_u64(cab + 24) == MODELO_N &&
        (!identidad || (sf_u64(cab + 16) == identidad && sf_u32(cab + 32) == frames && sf_u32(cab + 36) == rate)) &&
        sf_u64(cab + 40) >= SF_CRUDO && (uint64_t)st.st_size == SF_CABECERA + sf_u64(cab + 40) &&
        fread(crudo, 1, SF_CRUDO, f) == SF_CRUDO && sf_crudo_casa(crudo, cab))
        return f;
    fclose(f);
    return NULL;
}

static int sf_escribe_todo(int fd, const unsigned char *p, size_t n)
{
    while (n) {
        ssize_t k = write(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return 0;
        p += k;
        n -= (size_t)k;
    }
    return 1;
}

/* Leaves the parts of the working copy next to the audio. If they are already there, it does not write. With a
 * temporary file and rename: it ends up either complete or absent. A file with that name that is not ours is not overwritten. */
static int sf_guarda(const char *audio, const char *trabajo, unsigned long long identidad, unsigned frames, unsigned rate)
{
    char nombre[RUTA_MAX + 32], provisional[RUTA_MAX + 48], carpeta[RUTA_MAX + 32];
    unsigned char cab[SF_CABECERA] = {0}, vista[SF_CABECERA], crudo[SF_CRUDO], *trozo = NULL;
    struct stat st;
    if (!sf_nombre(audio, nombre, sizeof nombre)) return 0;
    int de = open(trabajo, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (de < 0) return 0;
    int bien = !fstat(de, &st) && S_ISREG(st.st_mode) && st.st_size >= SF_CRUDO && pread(de, crudo, SF_CRUDO, 0) == SF_CRUDO;
    memcpy(cab, SF_MARCA, 8);
    sf_pon32(cab + 8, SF_VERSION);
    sf_pon32(cab + 12, SF_CABECERA);
    sf_pon64(cab + 16, identidad);
    sf_pon64(cab + 24, MODELO_N);
    sf_pon32(cab + 32, frames);
    sf_pon32(cab + 36, rate);
    if (bien) {
        sf_pon64(cab + 40, (uint64_t)st.st_size);
        sf_pon64(cab + 48, sf_u64(crudo + 36));
        bien = sf_crudo_casa(crudo, cab);
    }
    if (bien) {
        FILE *ya = sf_abre(audio, identidad, frames, rate, vista);
        if (ya) {
            fclose(ya);
            if (!memcmp(vista, cab, SF_CABECERA)) {     /* the same parts: already saved */
                close(de);
                return 1;
            }
        } else if (!lstat(nombre, &st)) {               /* something has that name: it is only rewritten if it is ours */
            int otro = S_ISREG(st.st_mode) ? open(nombre, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK) : -1;
            bien = otro >= 0 && read(otro, vista, 8) == 8 && !memcmp(vista, SF_MARCA, 8);
            if (otro >= 0) close(otro);
        }
    }
    int a = -1;
    if (bien && snprintf(provisional, sizeof provisional, "%s.tmp-XXXXXX", nombre) < (int)sizeof provisional) a = mkstemp(provisional);
    if (a < 0) bien = 0;
    if (bien) bien = (trozo = malloc(SF_TROZO)) != NULL && sf_escribe_todo(a, cab, SF_CABECERA);
    uint64_t quedan = sf_u64(cab + 40);
    while (bien && quedan) {
        ssize_t k = read(de, trozo, quedan < SF_TROZO ? (size_t)quedan : SF_TROZO);
        if (k < 0 && errno == EINTR) continue;
        bien = k > 0 && sf_escribe_todo(a, trozo, (size_t)k);
        quedan -= bien ? (uint64_t)k : 0;
    }
    free(trozo);
    close(de);
    if (a >= 0) {
        if (bien) bien = !fsync(a);
        if (close(a)) bien = 0;
        if (!bien || rename(provisional, nombre)) {
            unlink(provisional);
            return 0;
        }
        /* And the folder, so the new name survives a power-off. */
        snprintf(carpeta, sizeof carpeta, "%s", nombre);
        char *barra = strrchr(carpeta, '/');
        if (barra) {
            barra[barra == carpeta ? 1 : 0] = 0;
            int c = open(carpeta, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (c >= 0) {
                fsync(c);
                close(c);
            }
        }
    }
    return bien;
}

static int cas(uint32_t *p, uint32_t de, uint32_t a)
{
    return __atomic_compare_exchange_n(p, &de, a, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void di(Stems *s, uint32_t fase)
{
    __atomic_store_n(&s->fase, fase, __ATOMIC_RELEASE);
    e_pon(s->aviso, 1);
}

/* Whatever is in progress is abandoned if the instance closes or if the recording is no longer the active one. */
static int hay_que_parar(void *contexto)
{
    Stems *s = contexto;
    return __atomic_load_n(&s->parar, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&s->estado->activa, __ATOMIC_SEQ_CST) != s->de;
}

static void avanza(void *contexto, float fraccion)
{
    Stems *s = contexto;
    e_pon_f(&s->avance, fraccion);
}

static int falla(const Stems *s, const Muestra *m)
{
    return __atomic_load_n(&s->error, __ATOMIC_ACQUIRE) && __atomic_load_n(&s->error_epoca, __ATOMIC_ACQUIRE) == m->epoca;
}

/* The 0.5.1 rule (rcu_stems010_gains): with no solos, the parts that are on sound at their level; with
 * solos, only the ones that are on and also in SOLO. With no stems requested, the original. */
static void ganancias(const Estado *e, float g[STEMS])
{
    float niveles[STEMS];
    for (unsigned k = 0; k < STEMS; k++) niveles[k] = e_f(&e->stems_nivel[k]);
    rcu_stems010_gains(e_u(&e->stems_on), e_u(&e->stems_solo), niveles, g);
    if (!e_u(&e->stems_activo))
        for (unsigned k = 0; k < STEMS; k++) g[k] = 1.f;
}

/* Applies a control to the state. Returns 1 if anything changed. */
static int aplica(Estado *e, unsigned cual, float v)
{
    if (cual < 2 * STEMS) {
        uint32_t *mascara = cual < STEMS ? &e->stems_on : &e->stems_solo;
        uint32_t bit = 1u << (cual % STEMS), antes = e_u(mascara), ahora = v > .5f ? antes | bit : antes & ~bit;
        e_pon(mascara, ahora);
        return ahora != antes;
    }
    uint32_t *nivel = &e->stems_nivel[cual - 2 * STEMS];
    float antes = e_f(nivel);
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    e_pon_f(nivel, v);
    return v != antes;
}

/* The models sit next to the library, in ../Models, as in 0.5.1. */
static int ruta_modelo(char *destino, size_t cap)
{
    Dl_info info;
    if (!dladdr((void *)&stems_arranca, &info) || !info.dli_fname) return 0;
    const char *barra = strrchr(info.dli_fname, '/');
    if (!barra) return 0;
    int n = snprintf(destino, cap, "%.*s/../Models/vocals.fp16.onnx", (int)(barra - info.dli_fname), info.dli_fname);
    return n > 0 && (size_t)n < cap;
}

/* Retrieves the recording's parts if they are in the working folder and, if they are not and it is asked to,
 * separates it. `modal`: the separation owns the screen. Returns 1 if the recording ends up with its parts. */
static int consigue(Stems *s, Muestra *m, int separar, int modal)
{
    Estado *e = s->estado;
    char modelo[RUTA_MAX], carpeta[RUTA_MAX], fichero[RUTA_MAX + 96];
    unsigned long long identidad = m->analisis->identidad;
    unsigned char cab[SF_CABECERA];
    int hay_carpeta = carpeta_trabajo(carpeta, sizeof carpeta, "Stems") && ruta_de_trabajo(fichero, sizeof fichero, identidad);
    if (hay_carpeta) uso_toma(identidad);       /* before looking: nobody deletes the working copy meanwhile */
    /* Only looking, and there is nothing: no other instance has them in the working folder and they are not next to the audio. */
    if (!separar) {
        FILE *junto = hay_carpeta && access(fichero, F_OK) ? sf_abre(m->ruta, identidad, m->frames, m->rate, cab) : NULL;
        if (junto) fclose(junto);
        if (!hay_carpeta || (access(fichero, F_OK) && !junto)) {
            if (hay_carpeta) uso_deja(identidad);
            return 0;
        }
    }
    int estado = 0;
    RcuStems010 *partes = NULL;
    s->de = m;
    e_pon_f(&s->avance, 0.f);
    __atomic_store_n(&s->error, 0, __ATOMIC_RELEASE);
    e_pon(modal ? &e->stems_espera : &e->stems_fondo, 1);
    di(s, modal ? STEMS_SEPARA : STEMS_FONDO);
    if (!hay_carpeta) estado = -6;      /* without a working folder there is nowhere to put them, and nothing is written elsewhere */
    else {
        partes = rcu_stems010_cache_load(fichero, identidad, m->frames, m->rate, hay_que_parar, s);
        if (!partes && !hay_que_parar(s)) {     /* the ones saved next to the audio: they are copied into the working folder */
            FILE *junto = sf_abre(m->ruta, identidad, m->frames, m->rate, cab);
            if (junto) {
                partes = rc8_import_stream(junto, fichero, identidad, m->frames, m->rate, hay_que_parar, s, SF_CABECERA);
                fclose(junto);
            }
        }
        if (!partes && hay_que_parar(s)) estado = -4;
        else if (!partes && separar) {
            if (!ruta_modelo(modelo, sizeof modelo)) estado = -3;
            else partes = rcu_stems027_separate_cached(m->pcm, m->frames, m->rate, modelo, fichero, identidad, hay_que_parar,
                                                       avanza, s, &estado);
        }
    }
    if (partes) {
        m->partes_de = identidad;
        __atomic_store_n(&m->partes, partes, __ATOMIC_RELEASE);
    } else if (hay_carpeta) uso_deja(identidad);
    if (!partes && estado && !hay_que_parar(s)) {
        __atomic_store_n(&s->error_epoca, m->epoca, __ATOMIC_RELEASE);
        __atomic_store_n(&s->error, (uint32_t)estado, __ATOMIC_RELEASE);
    }
    s->de = NULL;
    e_pon(&e->stems_espera, 0);
    e_pon(&e->stems_fondo, 0);
    di(s, STEMS_REPOSO);
    return partes != NULL;
}

static void mezcla_libera(Mezcla *mezcla)
{
    if (mezcla) rcu_wave_destroy(mezcla->onda);
    free(mezcla);
}

static void libera_viejas(Muestra *m)
{
    while (m->mezclas_viejas) {
        Mezcla *siguiente = m->mezclas_viejas->siguiente;
        mezcla_libera(m->mezclas_viejas);
        m->mezclas_viejas = siguiente;
    }
}

/* Prepares the mix of the four parts by their gains and starts playing it. With all four at 1 there is no
 * mix: the loaded audio plays, as in 0.5.1. The arithmetic is that of 0.5.1 (rc8_mix_window). */
static void mezcla(Stems *s, Muestra *m, const float g[STEMS])
{
    Estado *e = s->estado;
    Mezcla *nueva = NULL;
    int neutra = 1, bien = 1;
    for (unsigned k = 0; k < STEMS; k++) neutra = neutra && g[k] == 1.f;
    s->de = m;
    di(s, STEMS_MEZCLA);
    if (!neutra) {
        static uint32_t series;
        nueva = malloc(sizeof *nueva + (size_t)m->frames * 2 * sizeof(float));
        if (nueva) {
            nueva->onda = NULL;
            do nueva->serie = __atomic_add_fetch(&series, 1, __ATOMIC_RELAXED);
            while (!nueva->serie);
        }
        if (!nueva) {
            __atomic_store_n(&s->error_epoca, m->epoca, __ATOMIC_RELEASE);
            __atomic_store_n(&s->error, (uint32_t)-2, __ATOMIC_RELEASE);
            bien = 0;
        }
        for (size_t en = 0; bien && en < m->frames; en += TRAMO) {
            size_t n = m->frames - en < TRAMO ? m->frames - en : TRAMO;
            float ahora[STEMS];
            ganancias(e, ahora);
            if (hay_que_parar(s) || memcmp(ahora, g, sizeof ahora)) bien = 0;       /* another one is already requested: this one is no use */
            else if (!rc8_mix_window(m->partes, g, en, n, nueva->pcm + 2 * en)) {
                __atomic_store_n(&s->error_epoca, m->epoca, __ATOMIC_RELEASE);
                __atomic_store_n(&s->error, (uint32_t)-6, __ATOMIC_RELEASE);
                bien = 0;
            }
        }
    }
    if (bien) {
        Mezcla *vieja = trabajos_cambia_mezcla(s->trabajos, m, nueva);
        memcpy(m->ganancias, g, sizeof m->ganancias);
        if (vieja) {            /* an export in progress may be reading it: it is released when nobody else holds the recording */
            vieja->siguiente = m->mezclas_viejas;
            m->mezclas_viejas = vieja;
        }
    } else free(nueva);
    s->de = NULL;
    di(s, STEMS_REPOSO);
    if (bien && nueva) {
        /* The mix is already playing; its waveform arrives now, as in 0.5.1 (one pass over the PCM, the same
         * arithmetic as the waveform of the loaded audio). Until then the coloured one stays blank and the status
         * says READY NO WAVE. The view finds it on the next idle: it does not depend on any notification. */
        __atomic_store_n(&nueva->onda, rcu_wave_create(nueva->pcm, m->frames, m->rate), __ATOMIC_RELEASE);
        e_pon(s->aviso, 1);
    }
}

/* A glance at the state: what needs doing with the active recording. Between estado_entra and estado_sale. */
static int decide(Stems *s, Muestra *m, float g[STEMS], int *separar)
{
    Estado *e = s->estado;
    int recien = m->epoca != __atomic_load_n(&s->vista_epoca, __ATOMIC_ACQUIRE);
    /* A state restored over the same recording counts as opening it: it checks again whether there are parts. */
    int repasa = (int)__atomic_exchange_n(&e->stems_repasa, 0, __ATOMIC_ACQ_REL) || recien;
    if (recien) __atomic_store_n(&s->vista_epoca, m->epoca, __ATOMIC_RELEASE);
    if (!m->analisis || m->frames < 2) return NADA;
    int tiene = __atomic_load_n(&m->partes, __ATOMIC_ACQUIRE) != NULL;
    if (recien && m->del_navegador) {           /* opened from BROWSER: it checks whether there are parts and asks */
        e_pon(&e->stems_flujo, FLUJO_MIRA);
        e_pon(s->aviso, 1);
        return BUSCA;
    }
    *separar = 1;
    switch (e_u(&e->stems_flujo)) {
    case FLUJO_EMPIEZA:         /* Yes to the question */
        return cas(&e->stems_flujo, FLUJO_EMPIEZA, FLUJO_REPOSO) && !tiene ? FONDO : NADA;
    case FLUJO_ACEPTA:          /* Yes to the warning: the requested change is applied and the parts are prepared */
        if (!cas(&e->stems_flujo, FLUJO_ACEPTA, FLUJO_REPOSO)) return NADA;
        aplica(e, e_u(&e->stems_pendiente), e_f(&e->stems_pendiente_valor));
        e_pon(&e->stems_activo, 1);
        __atomic_store_n(&s->error, 0, __ATOMIC_RELEASE);
        e_pon(s->aviso, 1);
        return tiene ? NADA : FONDO;
    case FLUJO_REPOSO: case FLUJO_CARGADOS:
        ganancias(e, g);
        if (!tiene) {
            *separar = e_u(&e->stems_activo) != 0;
            if (repasa) return FONDO;           /* on opening a project: without asking and without taking over the screen */
            return *separar && !falla(s, m) ? MODAL : NADA;
        }
        if (memcmp(g, m->ganancias, sizeof m->ganancias)) return MEZCLA;
        return m->mezclas_viejas ? LIMPIA : NADA;
    default:                    /* looking, asking, deferred or warning: nothing is touched */
        return NADA;
    }
}

static void *hilo(void *arg)
{
    Stems *s = arg;
    Estado *e = s->estado;
    /* Before anything else: the threads the separator creates (its lanes, its watchdog, its writer and whatever
     * ONNX Runtime wants) inherit from this one where they run and at what priority. */
    stems_hilo_aparta();
    barre();
    unsigned llamadas = 1;      /* the first pass always looks */
    while (!__atomic_load_n(&s->parar, __ATOMIC_ACQUIRE)) {
        float g[STEMS];
        int que = NADA, separar = 0;
        /* Calls are collected first and the state is looked at afterwards: whatever someone leaves from here on
         * comes with its own call, and the wait below returns at once. No notification is lost. */
        llamadas += estado_llamadas(e, TIMBRE_STEMS);
        /* A glance, without waiting for anyone. Whoever answered the question or the warning called: after that glance comes another. */
        estado_entra(e);
        Muestra *m = estado_muestra(e);
        if (m && !e_u(&e->ocupado) && !e_u(&e->extras_ocupado)) que = decide(s, m, g, &separar);
        if (que) __atomic_fetch_add(&m->retenida, 1, __ATOMIC_ACQ_REL);     /* like trabajos_fija: it is not freed meanwhile */
        estado_sale(e);
        if (!que) {
            /* If it has just been called, another look in a moment, as always. If there is nothing to do
             * and nobody has called, it sleeps until it is called (TIMBRE_STEMS): a control or an answer on
             * STEMS, a restored state, the load worker or the Extras service on releasing the source.
             * At rest it does not wake up. */
            if (llamadas) {
                llamadas = 0;
                usleep(REPOSO_US);
            } else {
                estado_duerme(e, TIMBRE_STEMS);
                llamadas = 1;
            }
            continue;
        }
        llamadas = 1;           /* after a job it looks again: it may have left another one */
        if (que == BUSCA) {
            int tiene = consigue(s, m, 0, 0);
            /* Only if it is still the active one: a new load brings its own question. */
            if (__atomic_load_n(&e->activa, __ATOMIC_SEQ_CST) == m && cas(&e->stems_flujo, FLUJO_MIRA, tiene ? FLUJO_CARGADOS : FLUJO_PREGUNTA))
                e_pon(s->aviso, 1);
        } else if (que == FONDO || que == MODAL) consigue(s, m, separar, que == MODAL);
        else if (que == MEZCLA) mezcla(s, m, g);
        /* The retired mixes, when this is the only hold on the recording (no export). */
        if (__atomic_load_n(&m->retenida, __ATOMIC_ACQUIRE) == 1) libera_viejas(m);
        trabajos_suelta(s->trabajos, m);
        if (que == LIMPIA) usleep(REPOSO_US);
    }
    return NULL;
}

/* --- gestures --------------------------------------------------------------- */
void stems_gesto(Stems *s, unsigned cual, float v)
{
    Estado *e = s->estado;
    if (cual >= STEMS_CONTROLES) return;
    uint32_t flujo = e_u(&e->stems_flujo);
    if (flujo == FLUJO_APLAZA) {        /* the answer was no: the change is shown with the warning, without applying it */
        e_pon(&e->stems_pendiente, cual);
        e_pon_f(&e->stems_pendiente_valor, v);
        if (cas(&e->stems_flujo, FLUJO_APLAZA, FLUJO_AVISA)) e_pon(s->aviso, 1);
        return;
    }
    if (flujo != FLUJO_REPOSO && flujo != FLUJO_CARGADOS) return;
    if (e_u(&e->stems_fondo)) return;   /* while they are being prepared, the mix is not touched */
    const Muestra *m = estado_muestra(e);
    /* Just loaded and not looked at yet: it is not yet known whether to ask. */
    if (m && m->epoca != __atomic_load_n(&s->vista_epoca, __ATOMIC_ACQUIRE)) return;
    if (!aplica(e, cual, v)) return;
    e_pon(&e->stems_activo, 1);
    __atomic_store_n(&s->error, 0, __ATOMIC_RELEASE);      /* a new gesture tries again */
    e_pon(s->aviso, 1);
    estado_llama(e, TIMBRE_STEMS);              /* the worker sleeps until there is a gesture to handle */
}

void stems_boton(Stems *s, int si)
{
    Estado *e = s->estado;
    int cambia;
    if (si) cambia = cas(&e->stems_flujo, FLUJO_AVISA, FLUJO_ACEPTA) || cas(&e->stems_flujo, FLUJO_CARGADOS, FLUJO_REPOSO) ||
                     cas(&e->stems_flujo, FLUJO_PREGUNTA, FLUJO_EMPIEZA);
    else cambia = cas(&e->stems_flujo, FLUJO_AVISA, FLUJO_APLAZA) || cas(&e->stems_flujo, FLUJO_PREGUNTA, FLUJO_APLAZA);
    if (cambia) e_pon(s->aviso, 1);
    estado_llama(e, TIMBRE_STEMS);              /* the answer is work for the worker, which is asleep */
}

/* --- what is shown ------------------------------------------------------------ */
float stems_valor(const Stems *s, unsigned cual)
{
    const Estado *e = s->estado;
    uint32_t flujo = e_u(&e->stems_flujo);
    if (cual >= STEMS_CONTROLES) return 0;
    if ((flujo == FLUJO_AVISA || flujo == FLUJO_ACEPTA) && e_u(&e->stems_pendiente) == cual) {
        float v = e_f(&e->stems_pendiente_valor);
        return cual < 2 * STEMS ? (float)(v > .5f) : v < 0 ? 0 : v > 1 ? 1 : v;
    }
    if (cual < STEMS) return (float)(e_u(&e->stems_on) >> cual & 1u);
    if (cual < 2 * STEMS) return (float)(e_u(&e->stems_solo) >> (cual - STEMS) & 1u);
    return e_f(&e->stems_nivel[cual - 2 * STEMS]);
}

unsigned stems_dialogo(const Stems *s)
{
    switch (e_u(&s->estado->stems_flujo)) {
    case FLUJO_PREGUNTA: return 1;
    case FLUJO_CARGADOS: return 2;
    case FLUJO_AVISA: return 3;
    default: return 0;
    }
}

float stems_avance(const Stems *s)
{
    float a = e_f(&s->avance);
    return a < 0 ? 0 : a > 1 ? 1 : a;
}

int stems_porcentaje(const Stems *s)
{
    const Estado *e = s->estado;
    if (!e_u(&e->stems_fondo) || e_u(&e->stems_flujo) == FLUJO_MIRA) return -1;
    return (int)(100 * stems_avance(s) + .5f);
}

const char *stems_dice(const Stems *s, const Muestra *m)
{
    const Estado *e = s->estado;
    if (e_u(&e->stems_fondo) || e_u(&e->stems_flujo) == FLUJO_MIRA) return "LOADING STEMS";
    int tiene = m && __atomic_load_n(&m->partes, __ATOMIC_ACQUIRE);
    int error = m && falla(s, m) ? (int)__atomic_load_n(&s->error, __ATOMIC_ACQUIRE) : 0;
    if (m && __atomic_load_n(&s->guardado_fallo, __ATOMIC_ACQUIRE) == m->epoca) error = -6;    /* they could not be saved next to the audio */
    if (!e_u(&e->stems_activo) && !tiene && !error) return "STEMS ON DEMAND";
    switch (error) {
    case -1: return "INVALID AUDIO";
    case -6: return "STEMS DISK ERROR";
    case -2: return "RAM LIMIT";
    case -3: return "MODEL ERROR";
    case -4: return "CANCELLED";
    case -5: return "ENGINE BUSY";
    default: break;
    }
    uint32_t fase = __atomic_load_n(&s->fase, __ATOMIC_ACQUIRE);
    if (fase == STEMS_SEPARA) return "SEPARATING";
    if (fase == STEMS_MEZCLA) return "PREPARING";
    if (!tiene) return "WAITING FOR STEMS";
    const Mezcla *mezcla = __atomic_load_n(&m->mezcla, __ATOMIC_ACQUIRE);
    return mezcla && !__atomic_load_n(&mezcla->onda, __ATOMIC_ACQUIRE) ? "READY NO WAVE" : "READY GLOBAL";
}

void stems_texto_estado(const Stems *s, const Muestra *m, char *destino, size_t cap)
{
    const char *dice = stems_dice(s, m);
    if (e_u(&s->estado->stems_espera)) snprintf(destino, cap, "%s %d%%", dice, (int)(100 * stems_avance(s)));
    else snprintf(destino, cap, "%s", dice);
}

int stems_texto_espera(const Stems *s, char *destino, size_t cap)
{
    if (!e_u(&s->estado->stems_espera)) return 0;
    float avance = stems_avance(s);
    if (avance >= 1.f) snprintf(destino, cap, "FINALISING CACHE");
    else snprintf(destino, cap, "SEPARATING %d%%", (int)(100 * avance));
    return 1;
}

/* --- saving and looking ahead ------------------------------------------------- */
int stems_guarda(Stems *s)
{
    Estado *e = s->estado;
    char trabajo[RUTA_MAX + 96];
    estado_entra(e);
    Muestra *m = estado_muestra(e);
    if (m && __atomic_load_n(&m->partes, __ATOMIC_ACQUIRE)) __atomic_fetch_add(&m->retenida, 1, __ATOMIC_ACQ_REL);
    else m = NULL;
    estado_sale(e);
    if (!m) return 1;
    int bien = ruta_de_trabajo(trabajo, sizeof trabajo, m->partes_de) &&
               sf_guarda(m->ruta, trabajo, m->partes_de, m->frames, m->rate);
    uint64_t fallo = bien ? 0 : m->epoca;
    if (__atomic_exchange_n(&s->guardado_fallo, fallo, __ATOMIC_ACQ_REL) != fallo) e_pon(s->aviso, 1);
    trabajos_suelta(s->trabajos, m);
    return bien;
}

void stems_mira_elegida(Stems *s, const char *ruta)
{
    Estado *e = s->estado;
    unsigned char cab[SF_CABECERA];
    estado_entra(e);
    const Muestra *m = estado_muestra(e);
    uint32_t lista = ruta[0] && m && __atomic_load_n(&m->partes, __ATOMIC_ACQUIRE) && !strcmp(ruta, m->ruta);
    estado_sale(e);
    if (!strcmp(ruta, s->elegida) && s->elegida_lista == lista) return;     /* looked at once per selection */
    snprintf(s->elegida, sizeof s->elegida, "%s", ruta);
    s->elegida_lista = lista;
    uint32_t aviso = 0;
    if (lista) aviso = 3;
    else if (ruta[0] && strlen(ruta) < sizeof s->elegida) {
        FILE *f = sf_abre(ruta, 0, 0, 0, cab);
        aviso = f ? 2 : strstr(ruta, "/Temporary ") ? 4 : 1;
        if (f) fclose(f);
    }
    __atomic_store_n(&s->aviso_elegida, aviso, __ATOMIC_RELEASE);
}

const char *stems_aviso_elegida(const Stems *s)
{
    static const char *const avisos[] = {"", "NO SAVED STEMS", "STEMS FILE FOUND", "STEMS READY", "CHECK STEMS ON LOAD"};
    return avisos[__atomic_load_n(&s->aviso_elegida, __ATOMIC_ACQUIRE) % 5u];
}

void stems_olvida(Muestra *m)
{
    int tenia = m->partes != NULL;
    rcu_stems010_destroy(m->partes);
    m->partes = NULL;
    if (tenia) uso_deja(m->partes_de);          /* the working copy is deleted with the last one using it */
    mezcla_libera(m->mezcla);
    m->mezcla = NULL;
    libera_viejas(m);
}

int stems_arranca(Stems *s, Estado *estado, Trabajos *trabajos, uint32_t *aviso)
{
    memset(s, 0, sizeof *s);
    s->estado = estado;
    s->trabajos = trabajos;
    s->aviso = aviso;
    if (pthread_create(&s->hilo, NULL, hilo, s)) return 0;
    s->en_marcha = 1;
    return 1;
}

void stems_para(Stems *s)
{
    if (!s->en_marcha) return;
    __atomic_store_n(&s->parar, 1, __ATOMIC_RELEASE);
    estado_llama(s->estado, TIMBRE_STEMS);      /* the worker wakes up and finishes */
    pthread_join(s->hilo, NULL);
    s->en_marcha = 0;
}
