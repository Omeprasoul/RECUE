/* Tone and envelope of a pad. The coefficients use the output sample rate.
 * Ported as is from RE:CUE 0.5.1: the same input gives the same PCM. */
#ifndef RECUE_FX_H
#define RECUE_FX_H
#include "estado.h"
#include <math.h>
#include <string.h>

typedef struct {
    float low, mid, high, pole, lowMix, highMix, envelope;
} FxForma;

typedef struct {
    float valores[FX_N], lowPole, highPole, attackInv, releaseInv;
    double frecuencia;
    FxForma forma;
} FxPlan;

typedef struct {
    FxForma forma;
    float low[2], high[2], filtrado[2];
    uint64_t edad;
    unsigned moviendo;
    int nueva;
} FxVoz;

static inline float fx_polo(double hz, double frecuencia)
{
    return (float)-expm1(-6.283185307179586 * fmin(hz, .45 * frecuencia) / frecuencia);
}
static inline float fx_tiempo(float valor) { return 2.f * valor * valor; }    /* output seconds */

static inline void fx_planifica(FxPlan *p, const float valores[FX_N], double frecuencia)
{
    if (frecuencia == p->frecuencia && !memcmp(p->valores, valores, sizeof(p->valores))) return;
    memcpy(p->valores, valores, sizeof(p->valores));
    p->frecuencia = frecuencia;
    p->lowPole = fx_polo(250, frecuencia);
    p->highPole = fx_polo(3200, frecuencia);
    FxForma *g = &p->forma;
    g->high = powf(10.f, (valores[FX_HIGH] - .5f) * 1.2f);
    g->mid = powf(10.f, (valores[FX_MID] - .5f) * 1.2f);
    g->low = powf(10.f, (valores[FX_LOW] - .5f) * 1.2f);
    double f = 2. * valores[FX_FILTER] - 1., fondo = fabs(f);
    double techo = fmin(18000., frecuencia * .45);
    double hz = f < 0 ? techo * pow(35. / techo, fondo) : 35. * pow(techo / 35., fondo);
    g->pole = fx_polo(hz, frecuencia);
    g->lowMix = f < 0 ? (float)fmin(1., fondo * 8.) : 0;
    g->highMix = f > 0 ? (float)fmin(1., fondo * 8.) : 0;
    g->envelope = valores[FX_ENV] > .5f;
    p->attackInv = valores[FX_ATTACK] > 0 ? 1.f / fmaxf(1.f, (float)frecuencia * fx_tiempo(valores[FX_ATTACK])) : 0;
    p->releaseInv = valores[FX_RELEASE] > 0 ? 1.f / fmaxf(1.f, (float)frecuencia * fx_tiempo(valores[FX_RELEASE])) : 0;
}

static inline void fx_reinicia(FxVoz *v)
{
    memset(v, 0, sizeof(*v));
    v->nueva = 1;
}

static inline void fx_aplica(FxVoz *v, const FxPlan *p, double restantes, float *l, float *r)
{
    if (v->nueva) {
        v->forma = p->forma;
        v->moviendo = 0;
        v->nueva = 0;
    }
    FxForma *g = &v->forma;
    if (v->moviendo) {
        float t = 1.f / v->moviendo--;
#define FX_MUEVE(campo) g->campo += (p->forma.campo - g->campo) * t
        FX_MUEVE(high); FX_MUEVE(mid); FX_MUEVE(low); FX_MUEVE(pole);
        FX_MUEVE(lowMix); FX_MUEVE(highMix); FX_MUEVE(envelope);
#undef FX_MUEVE
        if (!v->moviendo) *g = p->forma;
    }
    if (g->low != 1.f || g->mid != 1.f || g->high != 1.f || g->lowMix || g->highMix) {
        float *salida[2] = {l, r};
        for (unsigned ch = 0; ch < 2; ch++) {
            float x = *salida[ch];
            v->low[ch] += p->lowPole * (x - v->low[ch]);
            v->high[ch] += p->highPole * (x - v->high[ch]);
            float tono = x + (g->low - 1) * v->low[ch] + (g->mid - 1) * (v->high[ch] - v->low[ch]) +
                         (g->high - 1) * (x - v->high[ch]);
            v->filtrado[ch] += g->pole * (tono - v->filtrado[ch]);
            *salida[ch] = tono + g->lowMix * (v->filtrado[ch] - tono) - g->highMix * v->filtrado[ch];
        }
    }
    if (g->envelope) {
        float ataque = p->attackInv ? fminf(1.f, (float)v->edad * p->attackInv) : 1.f;
        float salida = p->releaseInv ? fminf(1.f, (float)fmax(0., restantes - 1.) * p->releaseInv) : 1.f;
        float ganancia = 1.f + g->envelope * (fminf(ataque, salida) - 1.f);
        *l *= ganancia;
        *r *= ganancia;
    }
    ++v->edad;
}

#endif
