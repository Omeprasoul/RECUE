#include "vista.h"
#include "analisis.h"
#include "muestra.h"
#include <string.h>

int vista_inicia(Vista *v)
{
    memset(v, 0, sizeof *v);
    v->onda = onda_crea();
    for (int i = 0; i < P_TOTAL; i++) {
        v->visible[i] = (unsigned char)parametro_visible(i);
        v->entrada[i] = (unsigned char)parametro_de_entrada(i);
    }
    return v->onda != NULL;
}

void vista_cierra(Vista *v)
{
    onda_destruye(v->onda);
    v->onda = NULL;
}

uint32_t vista_huella(const char *texto)
{
    uint32_t h = 2166136261u;
    for (; *texto; ++texto) h = (h ^ (unsigned char)*texto) * 16777619u;
    return h;
}

/* What has to be known about the state to draw the waveform. */
static void mira(const Estado *e, Escena *s)
{
    memset(s, 0, sizeof *s);
    const Muestra *sm = estado_muestra(e);
    if (!sm || sm->frames < 2) return;
    s->sm = sm;
    s->v = camara_ventana(e, sm);
    s->seleccion = e_u(&e->seleccion);
    s->sonando = e_u(&e->sonando);
    s->lider = e_u(&e->lider);
    s->edicion = camara_edicion(e, sm);
    for (unsigned p = 0; p < PADS; p++) {
        if (!e_u(&e->pad[p].asignado)) continue;
        s->asignados |= 1u << p;
        s->color[p] = rcu_chroma090_index(e_u(&e->pad[p].color));
        s->start[p] = e_f(&e->pad[p].start);
        s->fin[p] = fin_de(e, p);
    }
    for (unsigned r = 0; r < RANURAS; r++) {
        uint32_t cabeza = e_u(&e->cabezas[r]);
        if (cabeza) s->cabeza[r] = cabeza - 1;
        else s->sonando &= ~(1u << r);
    }
}

static uint32_t bits(float f)
{
    union { float f; uint32_t u; } x = {f};
    return x.u;
}

void vista_idle(Vista *v, Estado *e, const VistaHost *h, int entera)
{
    float onda[ONDA_VALORES];
    char texto[TEXTO_MAX + 16];
    Escena escena;

    /* 1. What the page shows right now. */
    estado_entra(e);
    camara_caras(e);
    camara_sigue(e, estado_muestra(e));
    mira(e, &escena);
    onda_dibuja(v->onda, &escena, onda);
    estado_sale(e);
    for (unsigned k = 0; k < ONDA_VALORES; k++)
        if (v->dibujo[k] != bits(onda[k])) e_pon_f(&v->dibujo[k], onda[k]);
    for (int i = 0; i < P_TOTAL; i++) {
        if (!v->visible[i]) continue;
        if (i >= P_GLIFO && i <= P_GRIS_FIN) {
            v->valor[i] = onda[i - P_GLIFO];
            v->firma[i] = bits(v->valor[i]);
            continue;
        }
        v->valor[i] = h->valor(h->de, i);
        texto[0] = 0;
        h->texto(h->de, i, texto);
        v->firma[i] = bits(v->valor[i]) ^ vista_huella(texto);
    }

    /* The relative knobs the host moved off centre: it has to read them again, whether or not the page shows them. */
    v->descentrados |= e_cambia(&e->descentrados, 0);

    /* The waveform strips the host has written: if any no longer says what the host wrote (the gesture
     * ended and it goes back to rest), the host has to reread it. */
    int reposo = 0;
    v->franjas |= e_cambia(&e->franjas_escritas, 0);
    for (unsigned z = 0; z < VISTA_FRANJAS; z++)
        if ((v->franjas >> z & 1u) && bits(h->valor(h->de, P_ONDA_CUERPO + (int)z)) != e_u(&e->franja_host[z])) reposo = 1;

    /* 2. The whole page, once: if the waveform moved, if a knob has to go back to centre or a strip
     * to rest, if what an input parameter shows changed (the host is writing it: those are never
     * notified) or if what has to be said does not fit in two idles. The waveform is its coloured columns and the
     * grey ones behind. */
    int movida = entera || v->descentrados != 0, pendientes = 0;
    if (reposo) movida = 1;
    for (int i = P_GLIFO; i <= P_GRIS_FIN && !movida; i++) movida = (i <= P_GLIFO_FIN || i >= P_GRIS) && v->firma[i] != v->dicho[i];
    for (int i = 0; i < P_TOTAL && !movida; i++)
        if (v->visible[i] && v->firma[i] != v->dicho[i]) movida = v->entrada[i] || ++pendientes > 2 * CAMBIOS_POR_IDLE;
    if (movida) {
        memcpy(v->dicho, v->firma, sizeof v->dicho);
        v->descentrados = 0;            /* on a rebuild, the host reads every value again */
        v->franjas = 0;
        h->pagina(h->de);
        return;
    }

    /* 3. Otherwise, only what changed, and all of it is display-only: the texts and the images (those in front of
     * the waveform and those behind), then the markers and finally the backgrounds. */
    static const int tramos[4][2] = {{0, P_GLIFO - 1}, {P_GRIS_FIN + 1, P_TOTAL - 1}, {P_MARCA, P_MARCA_FIN}, {P_FONDO, P_FONDO_FIN}};
    int dichos = 0;
    for (int t = 0; t < 4; t++)
        for (int i = tramos[t][0]; i <= tramos[t][1]; i++) {
            if (!v->visible[i] || v->firma[i] == v->dicho[i]) continue;
            if (dichos == CAMBIOS_POR_IDLE) return;
            v->dicho[i] = v->firma[i];
            h->cambio(h->de, i, v->valor[i]);
            ++dichos;
        }
}
