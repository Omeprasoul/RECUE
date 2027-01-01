/* WAV reader. The conversions to float are those of RE:CUE 0.5.1, so that the
 * same recording gives the same PCM. */
#include "analisis.h"
#include "muestra.h"
#include "stems.h"
#include "variantes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned le16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned le32(const unsigned char *p) { return le16(p) | (le16(p + 2) << 16); }
static int es(const unsigned char *p, const char *s) { return !memcmp(p, s, 4); }
static void di(char *motivo, size_t cap, const char *texto)
{
    if (motivo && cap) snprintf(motivo, cap, "%s", texto);
}

Muestra *muestra_reserva(unsigned frames, unsigned rate)
{
    size_t total = sizeof(Muestra) + (size_t)frames * 2 * sizeof(float);
    Muestra *m = calloc(1, total);
    if (!m) return NULL;
    m->frames = frames;
    m->rate = rate;
    m->bytes = total;
    for (unsigned k = 0; k < 4; k++) m->ganancias[k] = 1.f;
    return m;
}

Muestra *muestra_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos, const Carga *aviso)
{
    if (!ruta || !*ruta) { di(motivo, cap, "OPEN FAIL"); return NULL; }
    if (aviso && aviso->parar && aviso->parar(aviso->contexto)) { di(motivo, cap, "CANCELLED"); return NULL; }
    size_t n = strlen(ruta);
    int mp3 = n >= 4 && ruta[n - 4] == '.' && (ruta[n - 3] | 32) == 'm' && (ruta[n - 2] | 32) == 'p' && ruta[n - 1] == '3';
    Muestra *m = mp3 ? mp3_carga(ruta, motivo, cap, segundos, aviso) : wav_carga(ruta, motivo, cap, segundos);
    if (m) snprintf(m->ruta, sizeof m->ruta, "%s", ruta);
    return m;
}

Muestra *wav_carga(const char *ruta, char *motivo, size_t cap, unsigned segundos)
{
    FILE *f = fopen(ruta, "rb");
    if (!f) { di(motivo, cap, "OPEN FAIL"); return NULL; }
    Muestra *m = NULL;
    unsigned char cabecera[12];
    if (fread(cabecera, 1, 12, f) != 12 || !es(cabecera, "RIFF") || !es(cabecera + 8, "WAVE")) {
        di(motivo, cap, "NOT A WAV");
        goto fuera;
    }
    unsigned rate = 0, canales = 0, bits = 0, formato = 0, datos = 0;
    long inicio = -1;
    for (int vuelta = 0; vuelta < 128; vuelta++) {
        unsigned char h[8];
        if (fread(h, 1, 8, f) != 8) break;
        unsigned tam = le32(h + 4);
        long aqui = ftell(f);
        if (aqui < 0 || tam > 512u * 1024u * 1024u) break;
        if (es(h, "fmt ") && tam >= 16 && tam < 128) {
            unsigned char fmt[128];
            if (fread(fmt, 1, tam, f) != tam) break;
            formato = le16(fmt);
            canales = le16(fmt + 2);
            rate = le32(fmt + 4);
            bits = le16(fmt + 14);
            if (formato == 0xfffe && tam >= 40) formato = le16(fmt + 24);   /* extensible: PCM or float subtype */
        } else if (es(h, "data")) {
            inicio = aqui;
            datos = tam;
            break;
        }
        long fin = aqui + (long)tam + (long)(tam & 1);
        if (fin < aqui || fseek(f, fin, SEEK_SET)) break;
    }
    unsigned bytes = bits / 8;
    if (inicio < 0 || !((formato == 1 && (bits == 16 || bits == 24 || bits == 32)) || (formato == 3 && bits == 32)) ||
        !(canales == 1 || canales == 2) || rate < 8000 || rate > 192000 || datos > 128u * 1024u * 1024u ||
        !bytes || datos % (canales * bytes)) {
        di(motivo, cap, "WAV FORMAT");
        goto fuera;
    }
    unsigned frames = datos / (canales * bytes);
    if (segundos && frames > rate * segundos) frames = rate * segundos;
    if (!frames || frames > 16000000u) { di(motivo, cap, "WAV TOO LONG"); goto fuera; }
    if (sizeof(Muestra) + (size_t)frames * 2 * sizeof(float) > 256u * 1024u * 1024u) { di(motivo, cap, "RAM LIMIT"); goto fuera; }
    m = muestra_reserva(frames, rate);
    if (!m) { di(motivo, cap, "OUT OF RAM"); goto fuera; }
    if (fseek(f, inicio, SEEK_SET)) { di(motivo, cap, "READ FAIL"); goto falla; }
    unsigned char zona[16384];
    unsigned quedan = frames, por_frame = canales * bytes;
    size_t k = 0;
    while (quedan) {
        unsigned n = quedan > sizeof(zona) / por_frame ? (unsigned)(sizeof(zona) / por_frame) : quedan;
        if (fread(zona, por_frame, n, f) != n) { di(motivo, cap, "TRUNCATED"); goto falla; }
        for (unsigned i = 0; i < n; i++) {
            float v[2] = {0, 0};
            for (unsigned c = 0; c < canales; c++) {
                const unsigned char *p = zona + i * por_frame + c * bytes;
                if (formato == 1 && bits == 16) v[c] = (float)(int16_t)le16(p) / 32768.f;
                else if (formato == 1 && bits == 24) {
                    int32_t x = (int32_t)(p[0] | p[1] << 8 | p[2] << 16);
                    if (x & 0x800000) x |= ~0xffffff;
                    v[c] = (float)x / 8388608.f;
                } else if (formato == 1) v[c] = (float)(int32_t)le32(p) / 2147483648.f;
                else {
                    union { uint32_t u; float f; } x;
                    x.u = le32(p);
                    v[c] = (x.f > -4.f && x.f < 4.f) ? x.f : 0;
                }
            }
            m->pcm[k++] = v[0];
            m->pcm[k++] = canales == 2 ? v[1] : v[0];
        }
        quedan -= n;
    }
    fclose(f);
    di(motivo, cap, "LOADED");
    return m;
falla:
    free(m);
    m = NULL;
fuera:
    fclose(f);
    return m;
}

void muestra_libera(Muestra *m)
{
    if (!m) return;
    variantes_destruye(m->variantes);
    analisis_suelta(m->analisis);
    stems_olvida(m);
    free(m);
}
