/* Stretching in chunks. The processor configuration, the seed, the size
 * of each step and the final flush are those of RE:CUE 0.5.1: the same slice with
 * the same recipe gives the same PCM, whether it is prepared in one go or in pieces. */
#include "warp.h"
#include "signalsmith-stretch.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

extern "C" int warp_longitud(size_t frames, double relacion, size_t *salida)
{
    if (!salida || !frames || !std::isfinite(relacion)) return -1;
    if (relacion < .5 || relacion > 2 || frames > 16000000) return -3;
    double cuenta = std::floor(frames * relacion + .5);
    if (cuenta < 1 || cuenta > std::numeric_limits<size_t>::max() / (2 * sizeof(float))) return -3;
    *salida = static_cast<size_t>(cuenta);
    return 0;
}

namespace {
struct NoFinito {};

struct Entrada {
    const float *pcm;
    size_t frames, offset;
    struct Canal {
        const Entrada &entrada;
        unsigned canal;
        float operator[](size_t indice) const
        {
            size_t frame = entrada.offset + indice;
            return frame < entrada.frames ? entrada.pcm[2 * frame + canal] : 0.f;
        }
    };
    Canal operator[](unsigned canal) const { return {*this, canal}; }
};

struct Cursor {
    signalsmith::stretch::SignalsmithStretch<float> procesador{1337L};
    std::vector<float> cola;
    Entrada entrada{};
    size_t destino, producidos = 0, consumidos = 0, escritos = 0, salto;
    double relacion;

    Cursor(const float *pcm, size_t inicio, size_t frames, size_t longitud, int semitonos, double duracion)
        : destino(longitud), relacion(duracion)
    {
        procesador.configure(2, 16384, 2048, false);
        cola.resize(2 * static_cast<size_t>(procesador.outputLatency()));
        entrada.pcm = pcm + 2 * inicio;
        entrada.frames = frames;
        procesador.setTransposeSemitones(semitonos);
        procesador.seek(entrada, procesador.inputLatency(), 1 / relacion);
        salto = procesador.outputLatency();
    }

    int avanza(size_t meta, WarpEscribe escribe, void *donde)
    {
        float izquierda[256], derecha[256], intercalado[4096];
        float *canales[] = {izquierda, derecha};
        size_t usados = 0;
        auto emite = [&](size_t tiempo, float l, float r) {
            if (tiempo < salto || escritos >= destino) return;
            if (!std::isfinite(l) || !std::isfinite(r)) throw NoFinito{};
            intercalado[2 * usados] = l;
            intercalado[2 * usados + 1] = r;
            ++escritos;
            ++usados;
            if (usados == 2048) {
                if (!escribe(donde, escritos - usados, usados, intercalado)) throw NoFinito{};
                usados = 0;
            }
        };
        while (escritos < meta && producidos < destino) {
            size_t cuenta = std::min<size_t>(256, destino - producidos);
            size_t fin = uint64_t(producidos + cuenta) * entrada.frames / destino;
            entrada.offset = procesador.inputLatency() + consumidos;
            procesador.process(entrada, int(fin - consumidos), canales, int(cuenta));
            for (size_t i = 0; i < cuenta; ++i) emite(producidos + i, izquierda[i], derecha[i]);
            producidos += cuenta;
            consumidos = fin;
        }
        if (producidos == destino && escritos < destino) {
            /* The flush clears the overlap and the phase: the whole latency at once. */
            float *resto[] = {cola.data(), cola.data() + salto};
            procesador.flush(resto, int(salto), float(1 / relacion));
            for (size_t i = 0; i < salto; ++i) emite(destino + i, resto[0][i], resto[1][i]);
        }
        return !usados || escribe(donde, escritos - usados, usados, intercalado) ? 0 : -6;
    }
};
}

extern "C" void warp_destruye(void *cursor) { delete static_cast<Cursor *>(cursor); }

extern "C" int warp_paso(void **cursor, const float *pcm, size_t inicio, size_t frames, size_t longitud,
                         int semitonos, double relacion, size_t meta, WarpEscribe escribe, void *destino)
{
    try {
        if (!*cursor) *cursor = new Cursor(pcm, inicio, frames, longitud, semitonos, relacion);
        return static_cast<Cursor *>(*cursor)->avanza(meta, escribe, destino);
    } catch (const NoFinito &) {
        return -6;
    } catch (...) {
        return -2;
    }
}
