/* The audio of a pad, played in full off the audio thread: the same path as its voice in the engine.
 *
 * It reads from the final PCM of the recording, stretches or transposes the span if there is KEY, TUNE or SYNC (the
 * same stretching as the variants), resamples to the output rate and applies the pad's level and
 * FX. Ported from RE:CUE 0.5.1: the same snapshot gives the same WAV.
 */
#include "exporta_interno.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
extern "C" {
#include "fx.h"
#include "warp.h"
}

namespace {
constexpr size_t BLOQUE = 2048;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559, "the WAV is 32-bit IEEE floating point");
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the WAV is written in the byte order of the machine, which has to be little-endian"
#endif

/* What the voice has at hand of its span: the source audio as is or, if it is stretched, the stretched audio
 * that is produced ahead of the read position. */
struct Ventana {
    const ExportaVoz &voz;
    const float *pcm;
    size_t inicio, cuenta, longitud;
    bool estirada;
    void *cursor = nullptr;
    size_t primero = 0;
    std::vector<float> muestras;

    ~Ventana() { warp_destruye(cursor); }

    static int anade(void *de, size_t primero, size_t cuenta, const float *pcm)
    {
        auto &yo = *static_cast<Ventana *>(de);
        if (primero != yo.primero + yo.muestras.size() / 2) return 0;
        yo.muestras.insert(yo.muestras.end(), pcm, pcm + 2 * cuenta);
        return 1;
    }

    bool dame(size_t indice, size_t siguiente, const float *&a, const float *&b)
    {
        size_t fin = primero + muestras.size() / 2;
        if (indice < primero || siguiente >= longitud) return false;
        if (siguiente >= fin) {
            size_t meta = siguiente + std::min(BLOQUE, longitud - siguiente);
            if (estirada) {
                size_t sobra = std::min(indice, fin) - primero;
                muestras.erase(muestras.begin(), muestras.begin() + 2 * sobra);
                primero += sobra;
                if (warp_paso(&cursor, pcm, inicio, cuenta, longitud, voz.semitonos, voz.relacion, meta, anade, this)) return false;
            } else {
                primero = indice;
                muestras.resize(2 * (meta - indice));
                memcpy(muestras.data(), pcm + 2 * indice, 2 * (meta - indice) * sizeof(float));
            }
        }
        if (siguiente - primero >= muestras.size() / 2) return false;
        a = muestras.data() + 2 * (indice - primero);
        b = muestras.data() + 2 * (siguiente - primero);
        return true;
    }
};

bool cabecera(FILE *fichero, unsigned frecuencia, uint32_t frames)
{
    uint32_t bytes = frames * 8;
    unsigned char h[44] = {};
    auto palabra = [&](size_t i, uint32_t valor) { std::memcpy(h + i, &valor, 4); };
    std::memcpy(h, "RIFF", 4);
    palabra(4, bytes + 36);
    std::memcpy(h + 8, "WAVEfmt ", 8);
    palabra(16, 16);
    h[20] = 3;
    h[22] = 2;
    palabra(24, frecuencia);
    palabra(28, frecuencia * 8);
    h[32] = 8;
    h[34] = 32;
    std::memcpy(h + 36, "data", 4);
    palabra(40, bytes);
    return std::fseek(fichero, 0, SEEK_SET) == 0 && std::fwrite(h, 1, sizeof(h), fichero) == sizeof(h);
}
}

int exporta::toca_voz(FILE *fichero, const ExportaVoz *v, const float *pcm, uint64_t max_frames, Parar parar, void *de)
{
    if (!fichero || !v || !pcm || v->frames < 2 || v->frames > UINT32_MAX || v->frecuencia_origen < 8000 ||
        v->frecuencia_origen > 192000 || v->frecuencia_salida < 8000 || v->frecuencia_salida > 192000 ||
        !(v->start >= 0 && v->end <= 1 && v->start < v->end) || !(v->relacion >= .5 && v->relacion <= 2) ||
        v->semitonos < -24 || v->semitonos > 24 || !std::isfinite(v->level) || !max_frames)
        return 0;
    for (float valor : v->fx)
        if (!(valor >= 0 && valor <= 1)) return 0;
    try {
        const double start = double(v->start) * (v->frames - 1), end = double(v->end) * (v->frames - 1);
        size_t inicio = size_t(std::floor(start)), cuenta = size_t(std::ceil(end)) - inicio + 1;
        bool estirada = v->relacion != 1 || v->semitonos != 0;
        size_t longitud = v->frames;
        if (estirada && warp_longitud(cuenta, v->relacion, &longitud)) return 0;
        Ventana origen{*v, pcm, inicio, cuenta, longitud, estirada, nullptr, 0, {}};
        FxPlan plan {};
        FxVoz fx {};
        fx_planifica(&plan, v->fx, v->frecuencia_salida);
        fx_reinicia(&fx);
        double pos = start, paso = (double(v->frecuencia_origen) / v->frecuencia_salida) / v->relacion;
        uint32_t escritos = 0;
        std::array<float, 2 * BLOQUE> salida;
        if (!cabecera(fichero, v->frecuencia_salida, 0)) return 0;
        while (pos < end && escritos < max_frames) {
            if (parar && parar(de)) return 0;
            size_t n = 0;
            for (; n < BLOQUE && pos < end && escritos + n < max_frames; ++n, pos += paso) {
                double en = estirada ? (pos - inicio) * v->relacion : pos;
                size_t indice = std::min(size_t(en), longitud - 1), siguiente = std::min(indice + 1, longitud - 1);
                const float *a, *b;
                if (!origen.dame(indice, siguiente, a, b)) return 0;
                float mezcla = std::clamp(float(en - indice), 0.f, 1.f);
                float l = 0.f, r = 0.f;
                l += (a[0] * (1.f - mezcla) + b[0] * mezcla) * v->level;
                r += (a[1] * (1.f - mezcla) + b[1] * mezcla) * v->level;
                fx_aplica(&fx, &plan, plan.releaseInv ? (end - pos) / paso : 0, &l, &r);
                if (!std::isfinite(l) || !std::isfinite(r)) return 0;
                salida[2 * n] = l;
                salida[2 * n + 1] = r;
            }
            if (n > (UINT32_MAX - 36) / 8 - escritos || std::fwrite(salida.data(), 8, n, fichero) != n) return 0;
            escritos += uint32_t(n);
        }
        return escritos && cabecera(fichero, v->frecuencia_salida, escritos) && std::fflush(fichero) == 0;
    } catch (...) {
        return 0;
    }
}
