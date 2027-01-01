/* Audio engine. See motor.h.
 *
 * The order of operations in each block and the arithmetic of each sample
 * are those of RE:CUE 0.5.1: the same input has to give the same PCM.
 */
#include "camara.h"
#include "motor.h"
#include <math.h>
#include <string.h>

/* Bank A in Pad Perform, NOTES, C Major, C0 (MIDI 24): the pads are diatonic. */
static const unsigned char notas_banco_a[PADS] = {24, 26, 28, 29, 31, 33, 35, 36, 38, 40, 41, 43, 45, 47, 48, 50};

static int pad_de_nota(unsigned nota)
{
    for (int pad = 0; pad < PADS; pad++)
        if (nota == notas_banco_a[pad]) return pad;
    return -1;
}

void motor_inicia(Motor *m, Estado *estado)
{
    memset(m, 0, sizeof *m);
    m->estado = estado;
    m->frecuencia = 44100;
}

void motor_frecuencia(Motor *m, double hz)
{
    if (hz >= 8000 && hz <= 192000) m->frecuencia = hz;
}

/* --- selection on release ------------------------------------------------ */
static void suelta_encola(EntradaSuelta *entrada, const struct VstMidiEvent *evento, int pad, unsigned estado, unsigned velocidad, unsigned *perdida)
{
    if (estado != 0x80 && estado != 0x90 && estado != 0xa0 && estado != 0xd0) return;
    /* Pressure uses up room in the block but says nothing to the selection. */
    if (entrada->admitidos == MOTOR_FLANCOS) { *perdida = 1; return; }
    ++entrada->admitidos;
    if (pad < 0 || (estado != 0x80 && estado != 0x90)) return;
    int baja = estado == 0x90 && velocidad != 0;
    int apta = baja ? evento->deltaFrames == 0 && !(evento->flags & 1) : evento->deltaFrames == 1;
    entrada->flancos[entrada->cuenta++] = (Flanco){(unsigned char)(evento->midiData[0] & 15), (unsigned char)pad, (unsigned char)baja, (unsigned char)apta};
}

static int suelta_elige(PadsSueltos *p, const EntradaSuelta *entrada, int en_marcha, int descarta, int perdida, int frames)
{
    if (!en_marcha || descarta) {
        if (p->activas) memset(p->teclas, 0, sizeof(p->teclas));
        p->activas = 0;
        p->dudosa = 0;
        return -1;
    }
    if (perdida) p->dudosa = 1;
    if (p->dudosa) return -1;
    int elegido = -1;
    for (unsigned i = 0; i < entrada->cuenta; ++i) {
        const Flanco *f = &entrada->flancos[i];
        TeclaSuelta *tecla = &p->teclas[f->canal][f->pad];
        if (f->baja) {
            if (tecla->fondo == 0) {
                ++p->activas;
                tecla->bloque_inicio = entrada->bloque;
                tecla->billete = 0;
                if (f->apta) {
                    if (!++p->serie) ++p->serie;
                    tecla->billete = p->serie;
                }
            } else {
                tecla->billete = 0;
            }
            if (tecla->fondo == UINT32_MAX) { p->dudosa = 1; return -1; }
            ++tecla->fondo;
        } else if (tecla->fondo && --tecla->fondo == 0) {
            --p->activas;
            if (tecla->billete && (int32_t)(tecla->billete - p->ultima_seleccion) > 0 &&
                f->apta && frames > 1 && tecla->bloque_inicio != entrada->bloque) {
                elegido = f->pad;
                p->ultima_seleccion = tecla->billete;
            }
            tecla->billete = 0;
        }
    }
    return elegido;
}

/* --- MIDI events: they arrive on the audio thread, just before the block -- */
void motor_eventos(Motor *m, const struct VstEvents *eventos)
{
    Estado *e = m->estado;
    if (e_u(&e->ocupado)) {     /* with the source busy the hits are discarded, not deferred */
        m->n_golpes = 0;
        m->entrada.cuenta = m->entrada.admitidos = 0;
        e_pon(&e->cancela_suelta, 1);
        return;
    }
    if (!eventos) return;
    int cuenta = eventos->numEvents;
    if (cuenta > 256) { m->perdida = 1; cuenta = 256; }
    for (int i = 0; i < cuenta; i++) {
        if (m->n_golpes >= MOTOR_GOLPES) { m->perdida = 1; break; }
        const struct VstEvent *v = eventos->events[i];
        if (!v || v->type != 1 || v->byteSize < 32) continue;
        const struct VstMidiEvent *midi = (const struct VstMidiEvent *)v;
        unsigned estado = (unsigned char)midi->midiData[0] & 0xf0, nota = (unsigned char)midi->midiData[1], velocidad = (unsigned char)midi->midiData[2];
        if (estado == 0xb0 && (nota == 120 || nota == 123)) {
            e_pon(&e->cancela_suelta, 1);
            e_pon(&e->panico, 1);
        }
        int pad = pad_de_nota(nota);
        suelta_encola(&m->entrada, midi, pad, estado, velocidad, &m->perdida);
        if ((estado == 0x90 || estado == 0x80) && pad >= 0) {
            Golpe *g = &m->golpes[m->n_golpes++];
            g->pad = pad;
            g->velocidad = estado == 0x80 ? 0 : (int)velocidad;
            g->en_vivo = !!(midi->flags & 1);
            g->desplazamiento = midi->deltaFrames < 0 ? 0 : midi->deltaFrames;
        }
    }
}

/* --- voices -------------------------------------------------------------- */
static void voz_suelta(Voz *v, const Muestra *duena)
{
    /* The variant is only touched if its owner is still alive: it is the block's sample. */
    if (duena && v->duena == duena && v->epoca == duena->epoca && v->variante) {
        paginas_reposo(v->variante->respaldo, v->ranura);
        variante_suelta(v->variante);
    }
    v->variante = NULL;
    v->duena = NULL;
    v->epoca = 0;
}

static void voces_para(Motor *m, const Muestra *sm)
{
    for (int pad = 0; pad < PADS; pad++) {
        voz_suelta(&m->voces[pad], sm);
        m->voces[pad].sonando = 0;
    }
}

static float fin_render(const Motor *m, unsigned pad)
{
    const EstadoPad *c = &m->estado->pad[pad];
    return e_u(&c->fin) ? m->fin_bloque[pad] : limita01(e_f(&c->end));
}

/* The ENDs that depend on other pads are fixed once per block. */
static void fines_del_bloque(Motor *m)
{
    for (unsigned pad = 0; pad < PADS; pad++)
        if (e_u(&m->estado->pad[pad].fin)) m->fin_bloque[pad] = fin_de(m->estado, pad);
}

static double voz_fin(const Motor *m, const Voz *v, unsigned pad, const Muestra *sm)
{
    double fin = (double)fin_render(m, pad) * (sm->frames - 1);
    if (v->variante) {
        double disponible = v->variante->inicio + v->variante->frames_origen - 1;
        if (fin > disponible) fin = disponible;
    }
    return fin;
}

static int duracion(const Motor *m, const Muestra *sm, unsigned ranura, double *d)
{
    return duracion_de(m->estado, sm, ranura, &m->tempo, 1, d);
}

static Variante *toma_variante(const Motor *m, const Muestra *sm, int pad)
{
    if (!sm) return NULL;
    const Estado *e = m->estado;
    double relacion;
    if (!duracion(m, sm, (unsigned)pad, &relacion)) return NULL;
    int semitonos = tono_activo(e, (unsigned)pad) ? key_de(e, (unsigned)pad) : 0;
    Variante *v = variantes_receta(sm->variantes, (unsigned)pad, e_f(&e->pad[pad].start), fin_de(e, (unsigned)pad), semitonos, relacion);
    if (!v || __atomic_load_n(&v->lista, __ATOMIC_ACQUIRE) < (v->frames < sm->rate ? v->frames : sm->rate) ||
        !paginas_disponible(v->respaldo, (unsigned)pad, 0)) return NULL;
    variante_retiene(v);
    return v;
}

/* The pad needs a variant: it sounds when it is ready, not dry. */
static int espera_variante(const Motor *m, const Muestra *sm, int pad)
{
    double relacion;
    return !duracion(m, sm, (unsigned)pad, &relacion) || relacion != 1 ||
           (tono_activo(m->estado, (unsigned)pad) && key_de(m->estado, (unsigned)pad));
}

/* Source position of the last thing that started playing: the song playback or a voice. */
static int posicion_viva(const Motor *m, const Muestra *sm, double *posicion)
{
    if (!sm || sm->frames < 2 || !posicion) return 0;
    uint32_t ultima = 0;
    double pos = 0;
    if (m->escucha && m->pos_escucha >= 0 && m->pos_escucha < (double)sm->frames - 1) {
        ultima = m->serie_escucha;
        pos = m->pos_escucha;
    }
    for (int p = 0; p < PADS; p++) {
        const Voz *v = &m->voces[p];
        if (!v->sonando) continue;
        if (!e_u(&m->estado->pad[p].asignado)) continue;
        double fin = voz_fin(m, v, (unsigned)p, sm);
        if (v->pos < 0 || v->pos >= fin || v->pos >= sm->frames - 1) continue;
        if (!ultima || v->serie > ultima) {
            ultima = v->serie;
            pos = v->pos;
        }
    }
    if (!ultima) return 0;
    *posicion = pos;
    return 1;
}

/* What is playing and what was the last to start, for the view: the song playback, or a voice inside its slice. */
static void publica_sonando(const Motor *m, const Muestra *sm)
{
    Estado *e = m->estado;
    uint32_t mascara = 0, lider = 0, ultima = 0;
    if (sm && sm->frames > 1) {
        if (m->escucha && m->pos_escucha >= 0 && m->pos_escucha < (double)sm->frames - 1) {
            ultima = m->serie_escucha;
            lider = RANURA_CANCION;
            mascara = 1u << RANURA_CANCION;
        }
        for (int p = 0; p < PADS; p++) {
            const Voz *v = &m->voces[p];
            if (!v->sonando || !e_u(&e->pad[p].asignado)) continue;
            if (v->pos < 0 || v->pos >= voz_fin(m, v, (unsigned)p, sm) || v->pos >= sm->frames - 1) continue;
            if (!ultima || (int32_t)(v->serie - ultima) > 0) {
                ultima = v->serie;
                lider = (uint32_t)p;
            }
            mascara |= 1u << p;
        }
    }
    if (e_u(&e->sonando) != mascara) e_pon(&e->sonando, mascara);
    if (e_u(&e->lider) != lider) e_pon(&e->lider, lider);
}

static float edicion(const Estado *e)
{
    uint32_t valor = e_u(&e->edicion);
    if (!valor) return e_f(&e->posicion);
    union { uint32_t u; float f; } x;
    x.u = valor & 0x7fffffffu;
    return x.f;
}

/* A new slice runs to the end of the recording and does not touch the others. */
static void asigna(Motor *m, const Muestra *sm, unsigned pad, double pos)
{
    EstadoPad *c = &m->estado->pad[pad];
    e_pon_f(&c->start, limita01((float)(round(pos) / (sm->frames - 1))));
    e_pon_f(&c->end, 1.f);
    e_pon(&c->color, muestra_color(sm, (size_t)((double)e_f(&c->start) * (sm->frames - 1))));
    e_pon(&c->asignado, 1);
    fines_del_bloque(m);
}

static void golpe(Motor *m, const Muestra *sm, int pad, int velocidad, int selecciona)
{
    Estado *e = m->estado;
    if (pad < 0 || pad >= PADS || e_u(&e->ocupado)) return;
    /* While exporting, or while a stem separation owns the screen, a pad sounds if it has a slice; nothing is selected or created. */
    if (e_u(&e->extras_ocupado) || e_u(&e->stems_espera)) {
        if (!e_u(&e->pad[pad].asignado)) return;
        selecciona = 0;
    }
    if (selecciona) {
        if (!camara_dedo(e)) camara_selecciona(e, sm, (unsigned)pad, e_u(&e->seleccion) != (uint32_t)pad);
        e_pon(&e->seleccion, (uint32_t)pad);
    }
    if (!sm || sm->frames < 2) return;
    EstadoPad *c = &e->pad[pad];
    if (!e_u(&c->asignado)) {
        /* By design, and taking precedence over RE:CUE 0.5.1: if a pad or the song is playing,
         * the new slice starts where the white cursor is at the sample of this hit, that is, at the
         * last thing that started playing (posicion_viva, the same source that drives the cursor), whether or not
         * there is an edit point and even if the cursor is pinned by a seek or by a return to start. In 0.5.1 the
         * edit point always wins when there is one, and so does a pinned cursor. A hit on an empty pad starts no
         * voice and cuts nothing off, not even in MONO: the position is the one before the hit. If nothing is
         * playing, as in 0.5.1: the edit point or, if there is none, the paused position. */
        double pos = 0;
        if (!posicion_viva(m, sm, &pos)) pos = e_u(&e->edicion) ? (double)edicion(e) * (sm->frames - 1) : m->pos_escucha;
        asigna(m, sm, (unsigned)pad, pos);
        estado_llama(e, TIMBRE_PREPARA);        /* a new slice: its variant, if it needs one, is prepared right away */
        return;
    }
    Variante *variante = toma_variante(m, sm, pad);
    if (!variante && espera_variante(m, sm, pad)) {
        m->pendiente[pad] = (unsigned char)velocidad;
        __atomic_fetch_or(&e->demanda, 1u << pad, __ATOMIC_RELEASE);
        return;
    }
    if (variante && variante->respaldo) {
        /* Variant on disk: if the entry window is not in memory, the hit is lost
         * (it stays requested for the next one). */
        double primero = ((double)limita01(e_f(&c->start)) * (sm->frames - 1) - variante->inicio) * variante->relacion;
        if (!paginas_disponible(variante->respaldo, (unsigned)pad, primero > 0 ? (size_t)primero : 0)) {
            variante_suelta(variante);
            return;
        }
    }
    m->pendiente[pad] = m->suelta[pad] = 0;
    __atomic_fetch_and(&e->demanda, ~(1u << pad), __ATOMIC_RELEASE);
    if (e_u(&e->mono)) {
        memset(m->pendiente, 0, sizeof(m->pendiente));
        voces_para(m, sm);
        m->escucha = 0;
        e_pon(&e->play, 0);
    }
    e_pon(&e->cursor_fijo, 0);
    Voz *v = &m->voces[pad];
    voz_suelta(v, sm);
    v->duena = sm;
    v->epoca = sm->epoca;
    v->variante = variante;
    v->ranura = (unsigned)pad;
    v->fundido = 0;
    v->mezcla = m->mezcla_bloque;
    v->ultima_l = v->ultima_r = 0;
    v->pos = (double)limita01(e_f(&c->start)) * (sm->frames - 1);
    fx_reinicia(&v->fx);
    v->velocidad = (float)velocidad / 127.f;
    v->serie = ++m->serie;
    v->sonando = 1;
    camara_arranca(e);
}

/* A playing voice follows changes of KEY, TUNE and SYNC, and those of the stems mix: it moves to the
 * new variant once it is ready at its position, or to the audio without a variant if none is needed
 * any more, with a 64-sample crossfade. Meanwhile it carries on with the one it had: a voice with a
 * variant keeps the one of the previous mix until the one of the new mix is there, as in 0.5.1. */
static void voz_adopta(Motor *m, const Muestra *sm, Voz *v, unsigned pad)
{
    const Estado *e = m->estado;
    double relacion = 1;
    duracion(m, sm, pad, &relacion);
    int semitonos = tono_activo(e, pad) ? key_de(e, pad) : 0;
    if (v->mezcla == m->mezcla_bloque) {
        if (!v->variante && !semitonos && relacion == 1) return;
        if (v->variante && v->variante->semitonos == semitonos && v->variante->relacion == relacion) return;
    } else if (!v->variante) {
        /* Without a variant the block's PCM is read, which is already that of the new mix: fade from the last output. */
        v->mezcla = m->mezcla_bloque;
        v->fundido = 64;
    }
    Variante *nueva = NULL;
    if (semitonos || relacion != 1) {
        nueva = variantes_receta(sm->variantes, pad, e_f(&e->pad[pad].start), fin_de(e, pad), semitonos, relacion);
        if (!nueva) return;
        double pos = (v->pos - nueva->inicio) * relacion;
        size_t en = pos > 0 ? (size_t)pos : 0;
        if (en + 1 >= __atomic_load_n(&nueva->lista, __ATOMIC_ACQUIRE) || !paginas_disponible(nueva->respaldo, pad, en)) return;
    }
    variante_retiene(nueva);
    if (v->variante) paginas_reposo(v->variante->respaldo, v->ranura);
    variante_suelta(v->variante);
    v->variante = nueva;
    v->ranura = pad;
    v->mezcla = m->mezcla_bloque;
    v->fundido = 64;
}

/* --- the block ----------------------------------------------------------- */
void motor_bloque(Motor *m, float *l, float *r, int n)
{
    Estado *e = m->estado;
    /* Odd while rendering: whoever retires a sample waits for the
     * block that may have seen it to finish. */
    __atomic_fetch_add(&e->en_bloque, 1, __ATOMIC_SEQ_CST);

    TempoHost leido;
    if (estado_tempo_lee(&e->tempo, &leido)) m->tempo = leido;
    int en_marcha = m->tempo.conocido ? !!(m->tempo.marcas & kVstTransportPlaying) : -1;

    const Muestra *sm = __atomic_load_n(&e->activa, __ATOMIC_SEQ_CST);
    /* The PCM that plays and the serial of its stems mix, once per block. */
    m->mezcla_bloque = 0;
    const float *pcm = sm ? muestra_pcm_serie(sm, &m->mezcla_bloque) : NULL;
    unsigned cancelada = e_cambia(&e->cancela_suelta, 0);
    int pad_suelto = suelta_elige(&m->sueltos, &m->entrada, en_marcha == 1,
                                  cancelada || e_u(&e->ocupado) || e_u(&e->apagar), (int)m->perdida, n);
    m->perdida = 0;
    ++m->entrada.bloque;
    m->entrada.cuenta = m->entrada.admitidos = 0;

    fines_del_bloque(m);
    for (int pad = 0; pad < PADS; pad++) {
        Voz *v = &m->voces[pad];
        if (v->duena != sm || (sm && v->epoca != sm->epoca)) {
            m->pendiente[pad] = m->suelta[pad] = 0;
            v->variante = NULL;
            v->duena = sm;
            v->epoca = sm ? sm->epoca : 0;
            v->sonando = 0;
        }
    }
    if (e_cambia(&e->panico, 0)) {
        memset(m->pendiente, 0, sizeof(m->pendiente));
        voces_para(m, sm);
    }
    if (e_cambia(&e->apagar, 0)) {
        voces_para(m, sm);
        m->escucha = 0;
        m->pos_escucha = 0;
        m->edicion_escucha = 0;
        m->fundido_escucha = 0;
        m->mezcla_escucha = m->mezcla_bloque;
        m->ultima_l = m->ultima_r = 0;
        e_pon(&e->play, 0);
    }
    if (sm)
        for (unsigned p = 0; p < PADS; p++)
            if (m->voces[p].sonando) voz_adopta(m, sm, &m->voces[p], p);
    uint32_t borrados = e_cambia(&e->borrados, 0);
    for (int pad = 0; pad < PADS; pad++)
        if (borrados & (1u << pad)) {
            m->pendiente[pad] = 0;
            voz_suelta(&m->voces[pad], sm);
            m->voces[pad].sonando = 0;
        }
    if (sm)
        for (int p = 0; p < PADS; ++p)
            if (m->pendiente[p]) golpe(m, sm, p, m->pendiente[p], 0);
    unsigned rejilla_sueltas = e_cambia(&e->rejilla_sueltas, 0);
    unsigned rejilla_golpes = e_cambia(&e->rejilla_golpes, 0);
    if (sm && !e_u(&e->ocupado)) {
        for (unsigned pad = 0; rejilla_golpes && pad < PADS; ++pad)
            if (rejilla_golpes & (1u << pad)) golpe(m, sm, (int)pad, 127, 1);
        rejilla_sueltas &= ~e_u(&e->rejilla_abajo);
        if (!e_u(&e->sostener)) {
            __atomic_fetch_and(&e->demanda, ~rejilla_sueltas, __ATOMIC_RELEASE);
            for (unsigned pad = 0; rejilla_sueltas && pad < PADS; ++pad)
                if (rejilla_sueltas & (1u << pad)) {
                    m->pendiente[pad] = 0;
                    if (m->voces[pad].sonando) m->suelta[pad] = 64;
                }
        }
    }
    int toque = (int)e_cambia(&e->toque_pad, 0);
    int n_golpes = e_u(&e->ocupado) ? 0 : m->n_golpes;

    /* Return to start and seek are handled here, whether the song playback is running or not. They never touch pads. */
    if (e_cambia(&e->toques_inicio, 0)) {
        m->pos_escucha = 0.;
        e_pon(&e->cursor_fijo, 1);
        e_pon_f(&e->posicion, 0.f);
    }
    if (e_cambia(&e->orden_buscar, 0) && sm) {
        m->pos_escucha = (double)e_f(&e->posicion) * (sm->frames - 1);
        m->fundido_escucha = 64;
    }
    unsigned toques = e_cambia(&e->toques_play, 0);
    if (toques & 1u) {
        if (m->escucha) m->escucha = 0;
        else if (sm) {
            uint32_t punto = e_u(&e->edicion);
            float desde = punto && punto != m->edicion_escucha ? edicion(e) : e_f(&e->posicion);
            m->edicion_escucha = punto;
            if (desde >= .999f) desde = 0.f;
            m->pos_escucha = limita01(desde) * (sm->frames - 1);
            if (e_u(&e->mono)) voces_para(m, sm);
            m->serie_escucha = ++m->serie;
            m->escucha = 1;
            camara_arranca(e);
        }
        e_pon(&e->play, m->escucha ? 1 : 0);
    }

    double paso_base = sm ? (double)sm->rate / (m->frecuencia > 8000 ? m->frecuencia : 44100) : 1;
    if (sm)
        for (int pad = 0; pad < PADS; pad++) {
            float valores[FX_N];
            for (int k = 0; k < FX_N; k++) valores[k] = e_f(&e->pad[pad].fx[k]);
            FxPlan *plan = &m->planes[pad];
            double frecuencia = m->frecuencia > 8000 ? m->frecuencia : 44100.;
            if (frecuencia != plan->frecuencia || memcmp(valores, plan->valores, sizeof(valores))) {
                fx_planifica(plan, valores, frecuencia);
                m->voces[pad].fx.moviendo = 64;
                const FxForma *forma = &plan->forma;
                m->neutro[pad] = forma->low == 1.f && forma->mid == 1.f && forma->high == 1.f &&
                                 !forma->lowMix && !forma->highMix && !forma->envelope;
            }
        }

    /* Browser preview: the beginning of an audio file, separate from the recording and its pads. */
    uint32_t ficha_prueba = e_u(&e->prueba_pide);
    const Muestra *prueba = NULL;
    if ((ficha_prueba & 1u) && ficha_prueba == e_u(&e->prueba_lista)) {
        if (m->prueba_sonando != ficha_prueba) {
            m->prueba_sonando = ficha_prueba;
            m->pos_prueba = 0;
        }
        prueba = __atomic_load_n(&e->prueba, __ATOMIC_SEQ_CST);
    }
    double paso_prueba = prueba ? prueba->rate / (m->frecuencia > 8000 ? m->frecuencia : 44100) : 1;

    Cesion cesiones[RANURAS];
    memset(cesiones, 0, sizeof cesiones);
    double relacion_cancion = 1;
    int cancion_valida = !sm || duracion(m, sm, RANURA_CANCION, &relacion_cancion);
    Variante *cancion = sm && relacion_cancion != 1 ? variantes_receta(sm->variantes, RANURA_CANCION, 0, 1, 0, relacion_cancion) : NULL;

    int primero = PADS, ultimo = -1;
    for (int p = 0; p < PADS; p++)
        if (m->voces[p].sonando) {
            if (p < primero) primero = p;
            ultimo = p;
        }
    int proximo = n;
    for (int h = 0; h < n_golpes; h++)
        if (m->golpes[h].desplazamiento < proximo) proximo = m->golpes[h].desplazamiento;

    for (int i = 0; i < n; i++) {
        if (i == proximo) {
            proximo = n;
            for (int h = 0; h < n_golpes; h++) {
                int desplazamiento = m->golpes[h].desplazamiento;
                if (desplazamiento != i) {
                    if (desplazamiento > i && desplazamiento < proximo) proximo = desplazamiento;
                    continue;
                }
                const Golpe *g = &m->golpes[h];
                if (!g->velocidad) {
                    if (!(e_u(&e->sostener) & (1u << g->pad))) {
                        m->pendiente[g->pad] = 0;
                        __atomic_fetch_and(&e->demanda, ~(1u << g->pad), __ATOMIC_RELEASE);
                        if (m->voces[g->pad].sonando) m->suelta[g->pad] = 64;
                    }
                    continue;
                }
                if (g->en_vivo) {
                    pad_suelto = -1;
                    m->sueltos.ultima_seleccion = m->sueltos.serie;
                }
                golpe(m, sm, g->pad, g->velocidad, en_marcha == 0 || g->en_vivo);
                if (g->pad < primero) primero = g->pad;
                if (g->pad > ultimo) ultimo = g->pad;
            }
        }
        if (toque && i == 0) {
            golpe(m, sm, toque - 1, 127, 1);
            if (toque - 1 < primero) primero = toque - 1;
            if (toque - 1 > ultimo) ultimo = toque - 1;
        }
        float a = 0, b = 0;
        if (sm) {
            for (int pad = primero; pad <= ultimo; pad++) {
                Voz *v = &m->voces[pad];
                if (!v->sonando) continue;
                EstadoPad *c = &e->pad[pad];
                double fin = voz_fin(m, v, (unsigned)pad, sm);
                if (v->pos >= fin || v->pos >= sm->frames - 1) {
                    voz_suelta(v, sm);
                    v->sonando = 0;
                    continue;
                }
                unsigned pos = (unsigned)v->pos;
                float f = (float)(v->pos - pos);
                float ganancia = e_f(&c->level) * v->velocidad;
                float va = 0, vb = 0;
                int falta = 0;          /* the disk window is missing: the last output is held, decaying */
                Variante *variante = v->variante;
                if (variante) {
                    double en = (v->pos - variante->inicio) * variante->relacion;
                    size_t indice = en > 0 ? (size_t)en : 0;
                    if (indice >= variante->frames) indice = variante->frames - 1;
                    size_t siguiente = indice + 1 < variante->frames ? indice + 1 : indice;
                    float ganancia_frente = 1;
                    const size_t lista = __atomic_load_n(&variante->lista, __ATOMIC_ACQUIRE);
                    if (siguiente >= lista) {
                        voz_suelta(v, sm);
                        v->sonando = 0;
                        continue;
                    }
                    /* The voice catches up with the stretcher: it fades down before running out of audio. */
                    if (lista < variante->frames && lista - siguiente < 256 &&
                        (fin - variante->inicio) * variante->relacion + 2 >= lista)
                        ganancia_frente = (lista - siguiente - 1) / 255.f;
                    float mezcla = (float)(en - indice);
                    if (mezcla < 0) mezcla = 0;
                    if (mezcla > 1) mezcla = 1;
                    const float *par = variante->respaldo ? paginas_frame(variante->respaldo, (unsigned)pad, (unsigned)indice, &cesiones[pad])
                                                          : variante->pcm + 2 * indice;
                    unsigned salto = (unsigned)(2 * (siguiente - indice));
                    if (par) {
                        va += (par[0] * (1.f - mezcla) + par[salto] * mezcla) * ganancia;
                        vb += (par[1] * (1.f - mezcla) + par[salto + 1] * mezcla) * ganancia;
                    } else {
                        falta = 1;
                        va = v->ultima_l * .9375f;
                        vb = v->ultima_r * .9375f;
                        v->fundido = 64;
                    }
                    va *= ganancia_frente;
                    vb *= ganancia_frente;
                } else {
                    const float *par = pcm + 2 * pos;
                    va += (par[0] * (1.f - f) + par[2] * f) * ganancia;
                    vb += (par[1] * (1.f - f) + par[3] * f) * ganancia;
                }
                if (!falta && v->fundido) {
                    float mezcla = (65 - v->fundido) / 64.f;
                    va = v->ultima_l * (1 - mezcla) + va * mezcla;
                    vb = v->ultima_r * (1 - mezcla) + vb * mezcla;
                    v->fundido--;
                }
                v->ultima_l = va;
                v->ultima_r = vb;
                double paso = paso_base / (variante ? variante->relacion : 1);
                if (m->neutro[pad] && !v->fx.moviendo && !v->fx.nueva) {
                    ++v->fx.edad;
                } else {
                    double restantes = m->planes[pad].releaseInv ? (fmin(fin, sm->frames - 1) - v->pos) / paso : 0.;
                    fx_aplica(&v->fx, &m->planes[pad], restantes, &va, &vb);
                }
                if (m->suelta[pad]) {
                    float g = m->suelta[pad] / 64.f;
                    va *= g;
                    vb *= g;
                    if (!--m->suelta[pad]) {
                        voz_suelta(v, sm);
                        v->sonando = 0;
                    }
                }
                a += va;
                b += vb;
                v->pos += paso;
            }
            if (m->escucha) {
                if (m->pos_escucha >= sm->frames - 1) {
                    m->escucha = 0;
                    m->pos_escucha = sm->frames - 1;
                    e_pon_f(&e->posicion, 1.f);
                    e_pon(&e->play, 0);
                } else {
                    unsigned pos = (unsigned)m->pos_escucha;
                    float f = (float)(m->pos_escucha - pos);
                    const float *par = NULL;
                    unsigned salto = 2;
                    if (relacion_cancion == 1 && cancion_valida) par = pcm + 2 * pos;
                    else if (cancion) {
                        double en = m->pos_escucha * relacion_cancion;
                        unsigned indice = (unsigned)en;
                        if (indice >= cancion->frames) indice = (unsigned)cancion->frames - 1;
                        unsigned siguiente = indice + 1 < cancion->frames ? indice + 1 : indice;
                        if (siguiente < __atomic_load_n(&cancion->lista, __ATOMIC_ACQUIRE)) {
                            f = (float)fmin(1, en - indice);
                            salto = 2 * (siguiente - indice);
                            par = cancion->respaldo ? paginas_frame(cancion->respaldo, RANURA_CANCION, indice, &cesiones[RANURA_CANCION])
                                                    : cancion->pcm + 2 * indice;
                        }
                    }
                    /* If the stems mix changed since the last thing it output, fade as well. */
                    if (m->mezcla_bloque != m->mezcla_escucha) {
                        m->mezcla_escucha = m->mezcla_bloque;
                        m->fundido_escucha = 64;
                    }
                    float va, vb;
                    if (par) {
                        va = (par[0] * (1 - f) + par[salto] * f) * .5f;
                        vb = (par[1] * (1 - f) + par[salto + 1] * f) * .5f;
                    } else {
                        va = m->ultima_l * .9375f;
                        vb = m->ultima_r * .9375f;
                        m->fundido_escucha = 64;
                    }
                    /* After a seek, the song playback fades over 64 samples from the last thing it output. */
                    if (par && m->fundido_escucha) {
                        float mezcla = (65 - m->fundido_escucha) / 64.f;
                        va = m->ultima_l * (1 - mezcla) + va * mezcla;
                        vb = m->ultima_r * (1 - mezcla) + vb * mezcla;
                        m->fundido_escucha--;
                    }
                    m->ultima_l = va;
                    m->ultima_r = vb;
                    a += va;
                    b += vb;
                    if (par) m->pos_escucha += paso_base / relacion_cancion;
                }
            }
        }
        if (prueba) {
            size_t en = (size_t)m->pos_prueba;
            if (en + 1 >= prueba->frames) {     /* finished: it stops being requested, unless another one is already requested */
                __atomic_compare_exchange_n(&e->prueba_pide, &ficha_prueba, ficha_prueba + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
                prueba = NULL;
            } else {
                float f = (float)(m->pos_prueba - en);
                const float *par = prueba->pcm + 2 * en;
                a += .5f * (par[0] + f * (par[2] - par[0]));
                b += .5f * (par[1] + f * (par[3] - par[1]));
                m->pos_prueba += paso_prueba;
            }
        }
        l[i] = a;
        r[i] = b;
    }
    for (unsigned i = 0; i < RANURAS; ++i) paginas_suelta(&cesiones[i]);
    m->n_golpes = 0;

    if (sm && !m->escucha && !e_u(&e->cursor_fijo)) {
        double en;
        if (posicion_viva(m, sm, &en)) m->pos_escucha = en;
    }
    if (sm) e_pon_f(&e->posicion, limita01((float)(m->pos_escucha / (sm->frames - 1))));
    if (pad_suelto >= 0 && !toque && !e_u(&e->ocupado) && !e_u(&e->extras_ocupado) && !e_u(&e->stems_espera) &&
        !e_u(&e->cancela_suelta)) {
        if (!e_u(&e->track)) camara_selecciona(e, sm, (unsigned)pad_suelto, e_u(&e->seleccion) != (uint32_t)pad_suelto);
        e_pon(&e->seleccion, (uint32_t)pad_suelto);
    }

    publica_sonando(m, sm);
    unsigned suena = e_u(&e->demanda);
    for (unsigned i = 0; i < RANURAS; ++i) {
        unsigned cabeza = 0;
        if (sm && i == RANURA_CANCION && m->escucha) cabeza = 1 + (unsigned)m->pos_escucha;
        if (sm && i < PADS && m->voces[i].sonando) cabeza = 1 + (unsigned)m->voces[i].pos;
        e_pon(&e->cabezas[i], cabeza);
        suena |= cabeza;
    }
    /* While something is playing or a hit is waiting for its variant, the preparer stays ahead and does not sleep.
     * If it is asleep (a hit, PLAY starting, or it fell asleep just before), it is called: without blocking (sem_post). */
    if (suena && e_u(&e->prepara_duerme)) estado_llama(e, TIMBRE_PREPARA);
    __atomic_fetch_add(&e->en_bloque, 1, __ATOMIC_SEQ_CST);
}
