/* MP3 reading: the decoder of RE:CUE 0.5.1 (dr_mp3), with its same limits.
 *
 * Two passes: the first counts the frames that really come out (the lengths in the
 * header may be missing or wrong) and the second decodes onto the sample already
 * allocated, with no intermediate copy. Runs in a worker, never on the audio thread. */
#include "muestra.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define DR_MP3_NO_STDIO
#define DR_MP3_FLOAT_OUTPUT
#define DR_MP3_IMPLEMENTATION
#include "../third_party/dr_mp3/dr_mp3.h"
#pragma GCC diagnostic pop

enum { MP3_OK, MP3_ABRIR, MP3_FORMATO, MP3_LIMITE, MP3_CANCELADO, MP3_LECTURA, MP3_MEMORIA, MP3_CAMBIO };
enum { MP3_FRAMES_MAX = 16000000, MP3_BYTES_MAX = 128 * 1024 * 1024 };

typedef struct {
    int fd, error, cancelado;
    off_t largo;
    const Carga *aviso;
} Entrada;

static int parada(Entrada *e)
{
    if (e->aviso && e->aviso->parar && e->aviso->parar(e->aviso->contexto)) e->cancelado = 1;
    return e->cancelado;
}

static size_t lee(void *de, void *zona, size_t bytes)
{
    Entrada *e = de;
    size_t hecho = 0;
    while (hecho < bytes && !parada(e)) {
        size_t pide = bytes - hecho;
        if (pide > 16384) pide = 16384;
        ssize_t n = read(e->fd, (char *)zona + hecho, pide);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { e->error = 1; break; }
        if (!n) break;
        hecho += (size_t)n;
    }
    return hecho;
}

static drmp3_bool32 salta(void *de, int desplazamiento, drmp3_seek_origin origen)
{
    Entrada *e = de;
    if (parada(e)) return DRMP3_FALSE;
    off_t aqui = origen == DRMP3_SEEK_SET ? 0 : origen == DRMP3_SEEK_END ? e->largo : lseek(e->fd, 0, SEEK_CUR);
    if (aqui < 0) return DRMP3_FALSE;
    int64_t destino = (int64_t)aqui + desplazamiento;
    /* A malicious tag does not lead beyond the file. */
    if (destino < 0 || destino > e->largo || destino > LONG_MAX) return DRMP3_FALSE;
    if (lseek(e->fd, (off_t)destino, SEEK_SET) < 0) { e->error = 1; return DRMP3_FALSE; }
    return DRMP3_TRUE;
}

static drmp3_bool32 donde(void *de, drmp3_int64 *cursor)
{
    Entrada *e = de;
    off_t p = lseek(e->fd, 0, SEEK_CUR);
    if (p < 0) { e->error = 1; return DRMP3_FALSE; }
    *cursor = p;
    return DRMP3_TRUE;
}

static int fallo(const Entrada *e, int si_no) { return e->cancelado ? MP3_CANCELADO : e->error ? MP3_LECTURA : si_no; }

static void avanza(const Carga *aviso, unsigned fase, unsigned frames, unsigned total)
{
    if (aviso && aviso->avance) aviso->avance(aviso->contexto, fase, frames, total);
}

static int descodifica(const char *ruta, unsigned segundos, const Carga *aviso, Muestra **salida)
{
    Entrada entrada = {-1, 0, 0, 0, aviso};
    *salida = NULL;
    if (parada(&entrada)) return MP3_CANCELADO;
    entrada.fd = open(ruta, O_RDONLY | O_CLOEXEC);
    if (entrada.fd < 0) return MP3_ABRIR;
    entrada.largo = lseek(entrada.fd, 0, SEEK_END);
    int resultado = MP3_FORMATO;
    drmp3 *mp3 = NULL;
    Muestra *m = NULL;
    int iniciado = 0;
    if (entrada.largo < 0) { resultado = MP3_LECTURA; goto fin; }
    if ((uint64_t)entrada.largo > MP3_BYTES_MAX) { resultado = MP3_LIMITE; goto fin; }
    if (entrada.largo < 4 || lseek(entrada.fd, 0, SEEK_SET) < 0) goto fin;
    mp3 = calloc(1, sizeof *mp3);
    if (!mp3) { resultado = MP3_MEMORIA; goto fin; }
    if (!drmp3_init(mp3, lee, salta, donde, NULL, &entrada, NULL)) { resultado = fallo(&entrada, MP3_FORMATO); goto fin; }
    iniciado = 1;
    unsigned rate = mp3->sampleRate, canales = mp3->channels;
    if ((canales != 1 && canales != 2) || rate < 8000 || rate > 48000) goto fin;
    uint32_t retraso = mp3->delayInPCMFrames, relleno = mp3->paddingInPCMFrames;
    float bloque[2048 * 2];
    uint64_t frames = 0;
    uint64_t prefijo = (uint64_t)rate * segundos;
    for (;;) {
        if (parada(&entrada)) { resultado = MP3_CANCELADO; goto fin; }
        uint64_t pide = prefijo && prefijo - frames < 2048 ? prefijo - frames : 2048;
        if (!pide) break;
        drmp3_uint64 n = drmp3_read_pcm_frames_f32(mp3, pide, bloque);
        if (mp3->channels != canales || mp3->sampleRate != rate) { resultado = MP3_CAMBIO; goto fin; }
        if (!n) break;
        frames += n;
        if (frames > MP3_FRAMES_MAX || frames * 2 * sizeof(float) > MP3_BYTES_MAX) { resultado = MP3_LIMITE; goto fin; }
        for (size_t k = 0; k < (size_t)n * canales; k++)
            if (!isfinite(bloque[k])) goto fin;
        avanza(aviso, 1, (unsigned)frames, 0);
    }
    if (entrada.cancelado || entrada.error) { resultado = fallo(&entrada, MP3_FORMATO); goto fin; }
    if (!frames) goto fin;
    /* If the header announces how many frames there are, decoding fewer is an error. */
    const int parcial = prefijo && frames == prefijo;
    if (!parcial && mp3->totalPCMFrameCount != DRMP3_UINT64_MAX) {
        uint64_t recorte = (uint64_t)retraso + relleno;
        if (mp3->totalPCMFrameCount < recorte || frames != mp3->totalPCMFrameCount - recorte) goto fin;
    }
    if (!drmp3_seek_to_pcm_frame(mp3, 0)) { resultado = fallo(&entrada, MP3_FORMATO); goto fin; }
    if (parada(&entrada)) { resultado = MP3_CANCELADO; goto fin; }
    m = muestra_reserva((unsigned)frames, rate);
    if (!m) { resultado = MP3_MEMORIA; goto fin; }
    uint32_t escritos = 0;
    while (escritos < frames) {
        if (parada(&entrada)) { resultado = MP3_CANCELADO; goto fin; }
        uint32_t pide = (uint32_t)frames - escritos;
        if (pide > 2048) pide = 2048;
        drmp3_uint64 n = drmp3_read_pcm_frames_f32(mp3, pide, bloque);
        if (!n || entrada.error || entrada.cancelado) { resultado = fallo(&entrada, MP3_FORMATO); goto fin; }
        if (mp3->channels != canales || mp3->sampleRate != rate) { resultado = MP3_CAMBIO; goto fin; }
        for (size_t k = 0; k < (size_t)n; k++) {
            float l = bloque[k * canales], r = canales == 2 ? bloque[k * 2 + 1] : l;
            if (!isfinite(l) || !isfinite(r)) goto fin;
            m->pcm[(size_t)(escritos + k) * 2] = l;
            m->pcm[(size_t)(escritos + k) * 2 + 1] = r;
        }
        escritos += (uint32_t)n;
        avanza(aviso, 2, escritos, (unsigned)frames);
    }
    if (parada(&entrada)) { resultado = MP3_CANCELADO; goto fin; }
    if ((!parcial && drmp3_read_pcm_frames_f32(mp3, 1, bloque) != 0) || entrada.error || entrada.cancelado) {
        resultado = fallo(&entrada, MP3_CAMBIO);
        goto fin;
    }
    resultado = MP3_OK;
fin:
    if (iniciado) drmp3_uninit(mp3);
    free(mp3);
    close(entrada.fd);
    if (resultado != MP3_OK) {
        free(m);
        m = NULL;
    }
    *salida = m;
    return resultado;
}

Muestra *mp3_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos, const Carga *aviso)
{
    static const char *const textos[] = {"MP3 LOADED", "OPEN FAIL", "MP3 FORMAT", "MP3 RAM/LENGTH LIMIT",
                                         "CANCELLED",  "READ FAIL", "OUT OF RAM", "MP3 CHANGED"};
    Muestra *m;
    int resultado = descodifica(ruta, segundos, aviso, &m);
    if (motivo && cap) snprintf(motivo, cap, "%s", textos[resultado]);
    return m;
}
