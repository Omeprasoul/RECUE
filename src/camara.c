/* Camera and gestures on the waveform: zoom, wheel and drag.
 *
 * The destination of each gesture is that of RE:CUE 0.5.1. What changes is when it
 * gets there: there the view covered the distance in stages; here the gesture leaves the
 * destination in the state and the view shows it in the next idle.
 *
 * All of this is called by whoever delivers the parameter changes (on the MPC, the
 * audio thread between blocks): it neither allocates memory nor waits for anyone.
 */
#include "camara.h"
#include "muestra.h"
#include <math.h>

enum { DEDO_VIVO_MS = 170 };

/* The button faces that light up when pressed are turned off here, from idle, once their moment has passed. */
void camara_caras(Estado *e)
{
    uint32_t caras = e_u(&e->caras), ahora = reloj_ms(), apaga = 0;
    if ((caras & CARA_ZOOM_MENOS) && (uint32_t)(ahora - e_u(&e->pulso_zoom[0])) >= CARA_MS) apaga |= CARA_ZOOM_MENOS;
    if ((caras & CARA_ZOOM_MAS) && (uint32_t)(ahora - e_u(&e->pulso_zoom[1])) >= CARA_MS) apaga |= CARA_ZOOM_MAS;
    if ((caras & CARA_BORRA_TODO) && (uint32_t)(ahora - e_u(&e->pulso_borra_todo)) >= CARA_MS) apaga |= CARA_BORRA_TODO;
    if (apaga) __atomic_fetch_and(&e->caras, ~apaga, __ATOMIC_ACQ_REL);
}

void camara_nueva(Estado *e, unsigned frames)
{
    e_pon(&e->gesto.zona, 0);
    e_pon(&e->zoom, 0);
    e_pon(&e->camara, frames / 2);
    e_pon_f(&e->manual, .5f);
    e_pon(&e->dueno, DUENO_SUENA);
    e_pon(&e->sigue, 0);
    e_pon(&e->centra, 0);
}

double camara_edicion(const Estado *e, const Muestra *sm)
{
    uint32_t bits = e_u(&e->edicion);
    if (!bits) return 0;
    union { uint32_t u; float f; } x = {bits & 0x7fffffffu};
    return round((double)x.f * (sm->frames - 1.));
}

/* Which stretch is visible. Without TRACK the manual centre rules. With TRACK, the edit point
 * while the musician is moving it; otherwise, what is being followed; and if there is nothing, the view at rest. */
Ventana camara_ventana(const Estado *e, const Muestra *sm)
{
    unsigned zoom = e_u(&e->zoom);
    if (!zoom) return ventana_de(sm->frames, 0, 0);
    if (!e_u(&e->track)) return ventana_de(sm->frames, zoom, (uint32_t)round((double)e_f(&e->manual) * (sm->frames - 1.)));
    if (e_u(&e->edicion) && e_u(&e->dueno)) return ventana_de(sm->frames, zoom, (uint32_t)camara_edicion(e, sm));
    uint32_t sigue = e_u(&e->sigue);
    if (sigue && sigue - 1 < sm->frames) return ventana_de(sm->frames, zoom, sigue - 1);
    Ventana v = ventana_de(sm->frames, zoom, e_u(&e->camara));
    if (ventana_se_mueve(&v)) {         /* at rest the view does not stick out past the ends */
        if (v.b < 0) v.b = 0;
        if (v.b + v.s > v.d * (int64_t)v.frames) v.b = v.d * (int64_t)v.frames - v.s;
    }
    return v;
}

static double centro_de(const Ventana *v)
{
    return ventana_principio(v) + ventana_duracion(v) * .5;
}

int camara_dedo(const Estado *e)
{
    return e_u(&e->gesto.zona) && (uint32_t)(reloj_ms() - e_u(&e->gesto.reloj)) < DEDO_VIVO_MS;
}

/* The musician moves the edit point: it takes over the view. It is stored as
 * a fraction of the recording, the same as in RE:CUE 0.5.1. */
static void mueve(Estado *e, const Muestra *sm, double frame)
{
    union { float f; uint32_t u; } x;
    x.f = limita01((float)(round(frame) / (sm->frames - 1.)));
    e_pon(&e->dueno, DUENO_EDICION);
    if (!e_u(&e->track)) e_pon(&e->manual, x.u);
    e_pon(&e->edicion, x.u | 0x80000000u);
}

/* The edit point and the view go to one end of the cut: to its START, or to its END if it has one. */
void camara_a_corte(Estado *e, const Muestra *sm, unsigned pad, int al_fin)
{
    if (!sm || sm->frames < 2 || pad >= PADS || !e_u(&e->pad[pad].asignado)) return;
    union { float f; uint32_t u; } x;
    x.f = al_fin ? fin_de(e, pad) : e_f(&e->pad[pad].start);
    if (al_fin && x.f >= 1) x.f = e_f(&e->pad[pad].start);
    e_pon(&e->manual, x.u);
    e_pon(&e->edicion, x.u | 0x80000000u);
    e_pon(&e->centra, 0);
    e_pon(&e->dueno, DUENO_CORTE);
}

/* Selecting a pad with everything stopped takes the edit point to its START. With the
 * project or the audition running, it waits until what is playing falls silent. */
void camara_selecciona(Estado *e, const Muestra *sm, unsigned pad, int cambia)
{
    TempoHost tempo = {0};
    if (e_u(&e->play) || (estado_tempo_lee(&e->tempo, &tempo) && (tempo.marcas & 2u))) {
        if (cambia) e_pon(&e->centra, pad + 1);
        return;
    }
    camara_a_corte(e, sm, pad, 0);
}

void camara_arranca(Estado *e)
{
    if (e_u(&e->track) && !camara_dedo(e)) e_pon(&e->dueno, DUENO_SUENA);
}

void camara_track(Estado *e, const Muestra *sm, int activo)
{
    int antes = e_u(&e->track) != 0;
    if (sm && sm->frames > 1) {
        if (!activo && antes) {         /* the view stays where it is */
            Ventana v = camara_ventana(e, sm);
            e_pon_f(&e->manual, limita01((float)(centro_de(&v) / (sm->frames - 1.))));
        }
        if (activo && !antes) e_pon(&e->sigue, (uint32_t)round((double)e_f(&e->manual) * (sm->frames - 1.)) + 1);
    }
    if (activo && !antes) e_pon(&e->dueno, DUENO_SUENA);
    e_pon(&e->track, (uint32_t)(activo != 0));
}

void camara_sigue(Estado *e, const Muestra *sm)
{
    if (!sm || sm->frames < 2) return;
    const uint32_t track = e_u(&e->track), sonando = e_u(&e->sonando), lider = e_u(&e->lider);
    uint32_t centra = e_cambia(&e->centra, 0);
    if (centra && track && centra <= PADS && centra - 1 == e_u(&e->seleccion) && !sonando)
        camara_a_corte(e, sm, centra - 1, 0);
    if (track && lider <= PADS && (sonando & (1u << lider)) && !e_u(&e->dueno)) {
        /* A pad is followed by its entry point; only the song audition drags the view along. */
        double en = (double)(lider == PADS ? e_f(&e->posicion) : e_f(&e->pad[lider].start)) * (sm->frames - 1.);
        uint32_t frame = (uint32_t)round(fmax(0., fmin(en, sm->frames - 1.)));
        if (e_u(&e->sigue) != frame + 1) e_pon(&e->sigue, frame + 1);
    }
    if (e_u(&e->zoom) && track) {       /* the view at rest remembers where it ended up */
        Ventana v = camara_ventana(e, sm);
        if (ventana_se_mueve(&v)) {
            double centro = fmax(ventana_duracion(&v) * .5, fmin(sm->frames - ventana_duracion(&v) * .5, centro_de(&v)));
            uint32_t reposo = (uint32_t)floor(centro);
            if (e_u(&e->camara) != reposo) e_pon(&e->camara, reposo);
        }
    }
}

void corte_pon_end(Estado *e, const Muestra *sm, unsigned pad, float end)
{
    double ultimo = sm && sm->frames > 1 ? sm->frames - 1 : 0;
    float start = e_f(&e->pad[pad].start);
    int en_start = ultimo > 0 ? round((double)end * ultimo) <= round((double)start * ultimo) : end <= start;
    e_pon_f(&e->pad[pad].end, en_start ? 1.f : end);
    e_pon(&e->pad[pad].fin, FIN_MANUAL);
}

/* The edges snap to whole samples of the recording. START never reaches END. */
void camara_borde(Estado *e, const Muestra *sm, unsigned pad, int fin, double en)
{
    double ultimo = sm->frames - 1.;
    double frame = floor(fmax(0, fmin(ultimo, en)) + .5);
    double tope = (double)fin_de(e, pad) * ultimo;
    if (fin) corte_pon_end(e, sm, pad, (float)(frame / ultimo));
    else {
        if (frame > tope - 1) frame = fmax(0, tope - 1);
        e_pon_f(&e->pad[pad].start, (float)(frame / ultimo));
    }
    camara_a_corte(e, sm, pad, fin);
}

void camara_empuja(Estado *e, const Muestra *sm, int fin, int resolucion, double pasos)
{
    unsigned pad = e_u(&e->seleccion);
    if (!sm || sm->frames < 2 || !pasos || pad >= PADS || !e_u(&e->pad[pad].asignado)) return;
    const double ultimo = sm->frames - 1.;
    float extremo = fin ? fin_de(e, pad) : e_f(&e->pad[pad].start);
    /* An open cut has no END of its own: the first nudge makes it grow from START. */
    if (fin && extremo >= 1) extremo = e_f(&e->pad[pad].start);
    double paso = sm->rate;
    if (resolucion == 1) {
        Ventana v = camara_ventana(e, sm);
        paso = fmax(1, fmin(ventana_duracion(&v) / 1024, sm->rate * .001));
    }
    const double delta = copysign(fmax(1, round(fabs(pasos) * paso)), pasos);
    camara_borde(e, sm, pad, fin, round((double)extremo * ultimo) + delta);
}

/* Where a gesture starts from: the centre of the view, or the edit point if the whole recording is visible. */
static double ancla(const Estado *e, const Muestra *sm, const Ventana *v)
{
    return ventana_se_mueve(v) ? centro_de(v) : camara_edicion(e, sm);
}

static double limita(double frame, const Muestra *sm)
{
    return fmax(0., fmin(sm->frames - 1., frame));
}

void camara_zoom(Estado *e, const Muestra *sm, int pasos)
{
    if (!sm || sm->frames < 2) return;
    Ventana v = camara_ventana(e, sm);          /* the zoom keeps the centre of what is visible */
    e_pon(&e->camara, (uint32_t)fmax(0., fmin(sm->frames - 1., floor(centro_de(&v)))));
    int zoom = (int)e_u(&e->zoom) + pasos;
    e_pon(&e->zoom, (uint32_t)(zoom < 0 ? 0 : zoom > ZOOM_MAXIMO ? ZOOM_MAXIMO : zoom));
}

int camara_zoom_encendido(const Estado *e, int mas)
{
    return (e_u(&e->caras) & (mas ? CARA_ZOOM_MAS : CARA_ZOOM_MENOS)) != 0;
}

void camara_suelta(Estado *e)
{
    e_pon(&e->gesto.zona, 0);
}

/* Each wheel step is added as it arrives, even if nothing was drawn between one and the next. */
void camara_rueda(Estado *e, const Muestra *sm, float valor)
{
    if (!sm || sm->frames < 2 || valor == .5f) return;
    Ventana v = camara_ventana(e, sm);
    camara_suelta(e);
    double duracion = ventana_duracion(&v), delta = ((double)valor - .5) * duracion;
    if (fabs(delta) < 1) delta = copysign(1., delta);
    if (duracion <= VISTA_MINIMA && fabs((double)valor - .5) <= 1. / 64) delta = copysign(1., delta);
    double paso = round(delta);
    if (paso == 0) return;
    mueve(e, sm, limita(ancla(e, sm, &v) + paso, sm));
}

/* Finger on the waveform. The first contact sets the anchor; each movement computes
 * the destination from it, not from the previous drawing. Value 0: the finger lifts. */
void camara_franja(Estado *e, const Muestra *sm, unsigned zona, float valor)
{
    Gesto *g = &e->gesto;
    if (valor == 0 || !sm || sm->frames < 2) {
        if (valor != 0 || e_u(&g->zona) == zona + 1) camara_suelta(e);
        return;
    }
    const double x = ((double)valor * 1272. - 12.) / 1248.;
    if (e_u(&g->zona) != zona + 1 || g->epoca != sm->epoca) {
        Ventana v = camara_ventana(e, sm);
        g->epoca = sm->epoca;
        g->ancla_x = x;
        g->duracion = ventana_duracion(&v);
        g->ancla = ancla(e, sm, &v);
        g->arrastra = 0;
        g->pad = PADS;
        /* On the START and END strips, touching within 24 px of the selected pad's
         * marker grabs that edge. Anywhere else the view is scrolled. */
        unsigned pad = e_u(&e->seleccion);
        if (zona && pad < PADS && e_u(&e->pad[pad].asignado)) {
            double start = e_f(&e->pad[pad].start);
            double posicion = zona == 2 ? (double)fin_de(e, pad) : start;
            if (zona == 2 && posicion >= 1) posicion = start;
            double frame = posicion * (sm->frames - 1.);
            double visible = (frame - ventana_principio(&v)) / g->duracion;
            if (visible >= 0 && visible <= 1 && fabs(visible - x) <= 24. / 1248) {
                g->pad = pad;
                g->fin = zona == 2;
                g->ancla = frame;
                camara_a_corte(e, sm, pad, (int)g->fin);
            }
        }
        e_pon_f(&g->valor, valor);
        e_pon(&g->reloj, reloj_ms());
        e_pon(&g->zona, zona + 1);
        return;
    }
    double distancia = x - g->ancla_x;
    if (g->pad < PADS) {        /* the finger is carrying an edge: it responds from the first movement */
        if (g->pad != e_u(&e->seleccion) || !e_u(&e->pad[g->pad].asignado)) {
            camara_suelta(e);
            return;
        }
        e_pon_f(&g->valor, valor);
        e_pon(&g->reloj, reloj_ms());
        if (!g->arrastra && fabs(distancia * g->duracion) < .5) return;
        g->arrastra = 1;
        double en = g->ancla + distancia * g->duracion;
        if (g->fin) {           /* END does not go below START */
            double ultimo = sm->frames - 1., start = e_f(&e->pad[g->pad].start);
            en = fmax(en, round(start * ultimo) + fmax(1, ultimo * 1.1920928955078125e-7 * start));
        }
        camara_borde(e, sm, g->pad, (int)g->fin, en);
        return;
    }
    e_pon_f(&g->valor, valor);
    e_pon(&g->reloj, reloj_ms());
    if (!g->arrastra && fabs(distancia) < 5. / 1248) return;
    g->arrastra = 1;
    mueve(e, sm, round(limita(g->ancla - distancia * g->duracion, sm)));
}

float camara_valor_franja(const Estado *e, const Muestra *sm, unsigned zona)
{
    if (!sm || sm->frames < 2) return 0;
    if (e_u(&e->gesto.zona) == zona + 1) return e_f(&e->gesto.valor);
    Ventana v = camara_ventana(e, sm);
    /* At rest, the body marks the edit point and each strip, its edge of the selected pad. */
    double frame = camara_edicion(e, sm);
    unsigned pad = e_u(&e->seleccion);
    if (zona && pad < PADS && e_u(&e->pad[pad].asignado)) {
        float fin = fin_de(e, pad);
        frame = (double)(zona == 1 || fin >= 1 ? e_f(&e->pad[pad].start) : fin) * (sm->frames - 1.);
    }
    double en = (frame - ventana_principio(&v)) / ventana_duracion(&v);
    return (limita01((float)en) * 1248 + 12) / 1272;
}
