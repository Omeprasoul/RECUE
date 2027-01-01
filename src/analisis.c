#include "analisis.h"
#include "paginas.h"
#include "muestra.h"
#include "analisis/tempo_estado.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int parado(AnalisisParar parar, void *contexto) { return parar && parar(contexto); }

/* --- identity of the audio ------------------------------------------------ */
static uint64_t mezcla(const void *p, size_t n, uint64_t h)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static uint64_t identidad(const float *pcm, size_t frames, unsigned rate)
{
    uint64_t n = frames, h = mezcla(&n, 8, 14695981039346656037ull);
    uint32_t r = rate;
    h = mezcla(&r, 4, h);
    return mezcla(pcm, frames * 8, h);
}

/* --- record on disk ---------------------------------------------------------
 * What is costly to compute and comes out the same every time is saved in the working
 * folder, keyed by the identity of the audio. Own format. Version 2 has the same fields as version 1:
 * it changes because the load tempo no longer comes from the beat tracker, and an analysis saved with it is
 * not valid. Version 1 files stay where they are: they are neither read nor deleted. */
typedef struct {
    uint32_t magia, version;
    uint64_t identidad;
    uint32_t rate, frames;
    double bpm;
    int32_t bpm_estado, bpm_aproximado;
    int32_t raiz, menor;
    float correlacion, margen, fraccion;
    uint32_t tonalidad_frames;
    float croma[12];
    uint32_t hay_ataques, n_ataques;
    uint32_t ataque_frame[16];
    float ataque_fuerza[16];
    uint64_t suma;
} Registro;

enum { REGISTRO_MAGIA = 0x41524352 /* "RCRA" */, REGISTRO_VERSION = 2 };

static int ruta_registro(const Analisis *a, size_t frames, unsigned rate, char *ruta, size_t cap)
{
    char carpeta[1024];
    if (!carpeta_trabajo(carpeta, sizeof carpeta, "Analisis")) return 0;
    int n = snprintf(ruta, cap, "%s/v%d-%016llx-%zu-%u.bin", carpeta, REGISTRO_VERSION,
                     (unsigned long long)a->identidad, frames, rate);
    return n > 0 && (size_t)n < cap;
}

static int lee_registro(Analisis *a, size_t frames, unsigned rate)
{
    char ruta[1280];
    Registro r;
    if (!ruta_registro(a, frames, rate, ruta, sizeof ruta)) return 0;
    FILE *f = fopen(ruta, "rb");
    if (!f) return 0;
    int ok = fread(&r, 1, sizeof r, f) == sizeof r && fgetc(f) == EOF;
    fclose(f);
    if (!ok || r.magia != REGISTRO_MAGIA || r.version != REGISTRO_VERSION || r.identidad != a->identidad ||
        r.rate != rate || r.frames != frames || r.n_ataques > 16 ||
        r.suma != mezcla(&r, offsetof(Registro, suma), 14695981039346656037ull)) return 0;
    a->bpm = r.bpm;
    a->bpm_estado = r.bpm_estado;
    a->bpm_aproximado = r.bpm_aproximado;
    a->tonalidad.root = r.raiz;
    a->tonalidad.minor = r.menor;
    a->tonalidad.correlation = r.correlacion;
    a->tonalidad.margin = r.margen;
    a->tonalidad.tonal_fraction = r.fraccion;
    a->tonalidad.frames = r.tonalidad_frames;
    memcpy(a->tonalidad.chroma, r.croma, sizeof r.croma);
    a->hay_ataques = (int)r.hay_ataques;
    a->ataques.count = r.n_ataques;
    for (unsigned i = 0; i < r.n_ataques; i++) {
        a->ataques.frame[i] = r.ataque_frame[i];
        a->ataques.strength[i] = r.ataque_fuerza[i];
    }
    return 1;
}

static void guarda_registro(const Analisis *a, size_t frames, unsigned rate)
{
    char ruta[1280], temporal[1300];
    Registro r;
    if (a->bpm_estado == RCU_BPM017_RESOURCES || a->bpm_estado == RCU_BPM017_ANALYSIS_ERROR) return;
    if (!ruta_registro(a, frames, rate, ruta, sizeof ruta)) return;
    memset(&r, 0, sizeof r);
    r.magia = REGISTRO_MAGIA;
    r.version = REGISTRO_VERSION;
    r.identidad = a->identidad;
    r.rate = rate;
    r.frames = (uint32_t)frames;
    r.bpm = a->bpm;
    r.bpm_estado = a->bpm_estado;
    r.bpm_aproximado = a->bpm_aproximado;
    r.raiz = a->tonalidad.root;
    r.menor = a->tonalidad.minor;
    r.correlacion = a->tonalidad.correlation;
    r.margen = a->tonalidad.margin;
    r.fraccion = a->tonalidad.tonal_fraction;
    r.tonalidad_frames = a->tonalidad.frames;
    memcpy(r.croma, a->tonalidad.chroma, sizeof r.croma);
    r.hay_ataques = a->hay_ataques != 0;
    r.n_ataques = a->hay_ataques ? a->ataques.count : 0;
    for (unsigned i = 0; i < r.n_ataques; i++) {
        r.ataque_frame[i] = (uint32_t)a->ataques.frame[i];
        r.ataque_fuerza[i] = a->ataques.strength[i];
    }
    r.suma = mezcla(&r, offsetof(Registro, suma), 14695981039346656037ull);
    if (snprintf(temporal, sizeof temporal, "%s.XXXXXX", ruta) >= (int)sizeof temporal) return;
    int fd = mkstemp(temporal);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        unlink(temporal);
        return;
    }
    int ok = fwrite(&r, 1, sizeof r, f) == sizeof r;
    if (fclose(f) || !ok || rename(temporal, ruta)) unlink(temporal);
}

/* --- load -------------------------------------------------------------------
 * The order is that of RE:CUE 0.5.1: tempo, tempo review, review by passages (which
 * also leaves the cut candidates), key, waveform, chroma and onsets.
 * By design, and unlike RE:CUE 0.5.1: the beat tracker of 0.5.1 is not
 * here. The tempo starts with no reading (BPM 0, "no path") and is set by the two reviews, which are those of
 * 0.5.1, untouched. The load BPM may differ from that of 0.5.1. */
int analisis_de_carga(const float *pcm, size_t frames, unsigned rate, int ataques, Analisis *a,
                      AnalisisParar parar, AnalisisEtapa etapa, void *contexto)
{
    if (etapa) etapa(contexto, 0);
    a->identidad = identidad(pcm, frames, rate);
    int guardado = lee_registro(a, frames, rate), escribir = 0;
    if (!guardado) {
        int aproximado = 0;
        RcuBpm017State estado = RCU_BPM017_NO_PATH;
        a->bpm = 0;
        if (parado(parar, contexto)) return -1;
        int repasado = !rcu_review_tempo18(pcm, frames, rate, &a->bpm, &aproximado, &estado, parar, contexto);
        if (repasado && !parado(parar, contexto))
            repasado = !rc19_analyze(pcm, frames, rate, &a->candidatos, &a->bpm, &aproximado, &estado, parar, contexto);
        if (parado(parar, contexto)) return -1;
        a->bpm_estado = (int32_t)estado;
        a->bpm_aproximado = aproximado;
        if (etapa) etapa(contexto, 1);
        int con_tonalidad = !rcu_musical_key_v2(pcm, frames, rate, &a->tonalidad);
        escribir = repasado && con_tonalidad;
    }
    if (parado(parar, contexto)) return -1;
    if (etapa) etapa(contexto, 2);
    a->onda = rcu_wave_create(pcm, frames, rate);
    a->croma = rcu_chroma090_create(a->onda);
    if (ataques && !a->hay_ataques) {
        a->hay_ataques = !rcu_interest013(a->onda, frames, rate, &a->ataques);
        escribir = escribir || (guardado && a->hay_ataques);
    }
    if (parado(parar, contexto)) return -1;
    if (escribir) guarda_registro(a, frames, rate);
    return 0;
}

/* --- draw -------------------------------------------------------------------
 * The seed of each round comes from /dev/urandom, as in RE:CUE 0.5.1; if it cannot
 * be read, from the identity of the audio and the clock. */
static uint64_t semilla(uint64_t identidad_audio)
{
    uint64_t s = 0;
    FILE *azar = fopen("/dev/urandom", "rb");
    if (azar) {
        size_t leidos = fread(&s, 1, sizeof s, azar);
        fclose(azar);
        if (leidos == sizeof s) return s;
    }
    struct timespec ahora;
    clock_gettime(CLOCK_MONOTONIC, &ahora);
    return identidad_audio ^ ((uint64_t)ahora.tv_sec << 32) ^ (uint64_t)ahora.tv_nsec;
}

int analisis_sortea(Analisis *a, const float *pcm, size_t frames, unsigned rate, unsigned modo,
                    const size_t conservados[16], unsigned n_conservados, size_t puntos[16], unsigned *mascara,
                    AnalisisParar parar, void *contexto)
{
    *mascara = 0;
    if (parado(parar, contexto)) return -1;
    if (!a->candidatos.ready && rc19_analyze(pcm, frames, rate, &a->candidatos, NULL, NULL, NULL, parar, contexto)) return -1;
    RcuInterest013 ataques = a->ataques;
    if (!a->hay_ataques && rcu_interest013(a->onda, frames, rate, &ataques)) return -1;
    if (parado(parar, contexto)) return -1;
    unsigned candidatos = 0;
    for (unsigned r = 0; r < a->candidatos.passages; r++)
        for (unsigned k = 0; k < RC19_FAMILIES; k++) candidatos += a->candidatos.region[r][k].count;
    if (!candidatos) ataques.count = 0;
    *mascara = rc_mode_shuffle(&a->candidatos, &ataques, semilla(a->identidad), ++a->candidatos.round, rate, puntos,
                               conservados, n_conservados, modo);
    return 0;
}

const char *analisis_tonalidad(const Analisis *a) { return a ? rcu_key_display_name(&a->tonalidad) : NULL; }

void analisis_suelta(Analisis *a)
{
    if (!a) return;
    rcu_chroma090_destroy(a->croma);
    rcu_wave_destroy(a->onda);
    free(a);
}

uint32_t muestra_color(const Muestra *m, size_t frame)
{
    return m && m->analisis && m->analisis->croma ? rcu_chroma090_at(m->analisis->croma, frame) : 0;
}
