#include "navegador.h"
#include "trabajos.h"
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { ORDEN_ABRIR = 1, ORDEN_SUBIR = 2, ORDEN_LUGAR = 4, ORDEN_LUGARES = 60, ORDEN_PRUEBA = 64, ORDEN_DOBLE = 128 };

static void copia(char *destino, const char *origen, size_t cap) { snprintf(destino, cap, "%s", origen); }

/* --- the published list ---------------------------------------------------- */
static const NavLista *lee(Estado *e, unsigned *hueco)
{
    Navegador *v = &e->nav;
    for (;;) {
        unsigned h = __atomic_load_n(&v->publicada, __ATOMIC_ACQUIRE) & 1u;
        __atomic_fetch_add(&v->lectores[h], 1, __ATOMIC_SEQ_CST);
        if ((__atomic_load_n(&v->publicada, __ATOMIC_SEQ_CST) & 1u) == h) {
            *hueco = h;
            return &v->listas[h];
        }
        __atomic_fetch_sub(&v->lectores[h], 1, __ATOMIC_SEQ_CST);
    }
}

static void suelta(Estado *e, unsigned hueco) { __atomic_fetch_sub(&e->nav.lectores[hueco], 1, __ATOMIC_SEQ_CST); }

/* The draft: a copy of the published list that only idle sees until it publishes it. */
static NavLista *borrador(Estado *e)
{
    Navegador *v = &e->nav;
    unsigned vista = __atomic_load_n(&v->publicada, __ATOMIC_ACQUIRE) & 1u, otra = vista ^ 1u;
    /* Whoever got to look at it while it was the published one leaves right away: there is no writer but this one. */
    while (__atomic_load_n(&v->lectores[otra], __ATOMIC_SEQ_CST)) usleep(50);
    v->listas[otra] = v->listas[vista];
    return &v->listas[otra];
}

static void publica(Estado *e, NavLista *b, int entradas)
{
    if (entradas) ++b->generacion;      /* a message alone does not change the entries: a half-done double tap still counts */
    __atomic_store_n(&e->nav.publicada, (uint32_t)(b - e->nav.listas), __ATOMIC_SEQ_CST);
}

void nav_dice(Estado *e, const char *aviso)
{
    NavLista *b = borrador(e);
    copia(b->aviso, aviso, sizeof b->aviso);
    publica(e, b, 0);
}

/* --- the chosen row and what is visible of the list ------------------------ */
static int fila_de(const Estado *e, int n)
{
    int x = (int)e_u(&e->nav.fila);
    return x < 0 ? 0 : x >= n ? (n ? n - 1 : 0) : x;
}

static int acota_tope(int tope, int n)
{
    int ultimo = n > NAV_FILAS ? n - NAV_FILAS : 0;
    return tope < 0 ? 0 : tope > ultimo ? ultimo : tope;
}

static int tope_de(const Estado *e, int n) { return acota_tope((int)e_u(&e->nav.tope), n); }

static void elige(Estado *e, int n, int fila)
{
    Navegador *v = &e->nav;
    if (n <= 0 || fila < 0) fila = 0;
    else if (fila >= n) fila = n - 1;
    if (fila != fila_de(e, n)) e_pon(&v->toque_entrada, 0);
    /* The chosen row stays in view. */
    int tope = tope_de(e, n);
    if (fila < tope) tope = fila;
    if (fila >= tope + NAV_FILAS) tope = fila - NAV_FILAS + 1;
    e_pon(&v->tope, (uint32_t)acota_tope(tope, n));
    if (e_cambia(&v->fila, (uint32_t)fila) != (uint32_t)fila) estado_calla_prueba(e);
}

void nav_elige(Estado *e, float valor)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    elige(e, b->n, b->n <= 1 ? 0 : (int)(valor * (b->n - 1) + .5f));
    suelta(e, h);
}

void nav_paso(Estado *e, int sentido)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    elige(e, b->n, fila_de(e, b->n) + sentido);
    suelta(e, h);
}

void nav_boton(Estado *e, unsigned cual, float valor)
{
    Navegador *v = &e->nav;
    if (cual == NAV_B_SUBIR) {
        uint32_t abajo = valor > .5f;
        uint32_t antes = e_cambia(&v->botones[cual], abajo ? 0x3f800000u : 0);
        if (abajo && !antes) {
            estado_calla_prueba(e);
            __atomic_fetch_or(&v->ordenes, ORDEN_SUBIR, __ATOMIC_ACQ_REL);
        }
        return;
    }
    /* The skin's buttons are toggles: both 0→1 and 1→0 are a new press. */
    float antes = e_f(&v->botones[cual]);
    e_pon_f(&v->botones[cual], valor);
    if ((antes > .5f) == (valor > .5f)) return;
    if (cual == NAV_B_ABRIR) {
        estado_calla_prueba(e);
        __atomic_fetch_or(&v->ordenes, ORDEN_ABRIR, __ATOMIC_ACQ_REL);
    } else nav_paso(e, cual == NAV_B_ANTERIOR ? -1 : 1);
}

void nav_lugar(Estado *e, unsigned cual)
{
    estado_calla_prueba(e);
    __atomic_fetch_or(&e->nav.ordenes, (uint32_t)ORDEN_LUGAR << (cual & 3u), __ATOMIC_ACQ_REL);
}

void nav_prueba(Estado *e, int suena)
{
    uint32_t antes = e_u(&e->prueba_pide);
    while ((antes & 1u) != (uint32_t)(suena != 0) &&
           !__atomic_compare_exchange_n(&e->prueba_pide, &antes, antes + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
    if (suena) __atomic_fetch_or(&e->nav.ordenes, ORDEN_PRUEBA, __ATOMIC_ACQ_REL);
}

static uint32_t entrada_de(const NavLista *b, int fila) { return (b->generacion << 8) | (uint32_t)(fila + 1); }

void nav_lista(Estado *e, float valor, int modal)
{
    Navegador *v = &e->nav;
    e_pon_f(&v->dedo, valor);
    if (modal) {
        e_pon(&v->toque_entrada, 0);
        v->lista_abajo = 0;
        return;
    }
    unsigned h;
    const NavLista *b = lee(e, &h);
    int fila = -1;
    if (valor == 0) {                   /* the finger lifts: if it did not drag, it is a tap on the row where it came down */
        if (v->lista_abajo) {
            int dentro = (int)((1 - v->lista_abajo) * NAV_FILAS);
            fila = v->lista_origen + (dentro < NAV_FILAS ? dentro : NAV_FILAS - 1);
            v->lista_abajo = 0;
            if (v->lista_arrastre || fila >= b->n) fila = -1;
        }
    } else if (!v->lista_abajo) {
        v->lista_abajo = valor;
        v->lista_arrastre = 0;
        v->lista_origen = tope_de(e, b->n);
    } else {                            /* the destination comes from where the finger came down, not from adding up steps */
        double filas = ((double)valor - v->lista_abajo) * NAV_FILAS;
        if (fabs(filas) > .18) v->lista_arrastre = 1;
        if (v->lista_arrastre) e_pon(&v->tope, (uint32_t)acota_tope(v->lista_origen + (int)round(filas), b->n));
    }
    if (fila >= 0) {
        elige(e, b->n, fila);
        /* Two taps in a row on the same entry of the same list open it. */
        uint32_t entrada = entrada_de(b, fila), ahora = reloj_ms();
        uint32_t anterior = e_cambia(&v->toque_entrada, 0);
        if (anterior == entrada && ahora - v->toque_ms <= 350) {
            estado_calla_prueba(e);
            e_pon(&v->abre_entrada, entrada);
            __atomic_fetch_or(&v->ordenes, ORDEN_DOBLE, __ATOMIC_ACQ_REL);
        } else {
            v->toque_ms = ahora;
            e_pon(&v->toque_entrada, entrada);
        }
    } else if (v->lista_arrastre || valor == 0) e_pon(&v->toque_entrada, 0);
    suelta(e, h);
}

/* --- what is shown --------------------------------------------------------- */
float nav_valor_fila(Estado *e)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    float r = b->n > 1 ? (float)fila_de(e, b->n) / (float)(b->n - 1) : 0;
    suelta(e, h);
    return r;
}

float nav_valor_boton(const Estado *e, unsigned cual) { return e_f(&e->nav.botones[cual]); }

int nav_resaltada(Estado *e, unsigned fila)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    int si = b->n && fila_de(e, b->n) == tope_de(e, b->n) + (int)fila;
    suelta(e, h);
    return si;
}

void nav_texto_fila(Estado *e, int fila, char *d, size_t cap)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    int en = fila < 0 ? fila_de(e, b->n) : tope_de(e, b->n) + fila;
    if (en < b->n) snprintf(d, cap, "%s%.39s", b->entradas[en].carpeta ? "/ " : "", b->entradas[en].nombre);
    else if (cap) d[0] = 0;
    suelta(e, h);
}

void nav_texto_indice(Estado *e, char *d, size_t cap)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    snprintf(d, cap, "%d/%d", b->n ? fila_de(e, b->n) + 1 : 0, b->n);
    suelta(e, h);
}

void nav_texto_ruta(Estado *e, char *d, size_t cap)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    copia(d, b->ruta, cap);
    suelta(e, h);
}

void nav_texto_aviso(Estado *e, char *d, size_t cap)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    snprintf(d, cap < 32 ? cap : 32, "%.31s", b->aviso);
    suelta(e, h);
}

/* --- reading a folder ------------------------------------------------------ */
static int es_audio(const char *s)
{
    size_t n = strlen(s);
    if (n < 4 || s[n - 4] != '.') return 0;
    char a = s[n - 3] | 32, b = s[n - 2] | 32, c = s[n - 1] | 32;
    return (a == 'w' && b == 'a' && c == 'v') || (a == 'm' && b == 'p' && c == '3');
}

static int une(char *destino, size_t cap, const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b);
    if (n + m + 2 > cap) return 0;
    memcpy(destino, a, n);
    if (n > 0 && destino[n - 1] != '/') destino[n++] = '/';
    memcpy(destino + n, b, m + 1);
    return 1;
}

void nav_ruta_elegida(Estado *e, char *d, size_t cap)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    int en = fila_de(e, b->n);
    if (cap && (en >= b->n || b->entradas[en].carpeta || !une(d, cap, b->ruta, b->entradas[en].nombre))) d[0] = 0;
    suelta(e, h);
}

static int es_carpeta(const char *base, const char *nombre)
{
    char ruta[NAV_RUTA];
    if (!une(ruta, sizeof ruta, base, nombre)) return 0;
    struct stat s;
    return !stat(ruta, &s) && S_ISDIR(s.st_mode);
}

/* Folders before audio files; within each group, by name, case-insensitive. */
static int compara(const NavEntrada *a, const NavEntrada *b)
{
    if (a->carpeta != b->carpeta) return b->carpeta - a->carpeta;
    int i = 0;
    while (a->nombre[i] && b->nombre[i]) {
        char x = a->nombre[i], y = b->nombre[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return x < y ? -1 : 1;
        i++;
    }
    return a->nombre[i] ? 1 : b->nombre[i] ? -1 : 0;
}

static void lista(NavLista *b)
{
    b->n = 0;
    DIR *carpeta = opendir(b->ruta);
    if (!carpeta) {
        copia(b->aviso, "FOLDER ERROR", sizeof b->aviso);
        return;
    }
    int incompleta = 0;
    struct dirent *d;
    while ((d = readdir(carpeta))) {
        const char *nombre = d->d_name;
        size_t largo = strlen(nombre);
        if (!largo || largo >= NAV_NOMBRE || nombre[0] == '.') continue;
        int dir = d->d_type == DT_DIR || (d->d_type == DT_UNKNOWN && es_carpeta(b->ruta, nombre));
        if (!dir && !es_audio(nombre)) continue;
        if (b->n < NAV_MAX) {
            NavEntrada *x = &b->entradas[b->n++];
            copia(x->nombre, nombre, sizeof x->nombre);
            x->carpeta = dir;
        } else incompleta = 1;
    }
    closedir(carpeta);
    for (int i = 1; i < b->n; i++) {
        NavEntrada x = b->entradas[i];
        int j = i;
        while (j > 0 && compara(&x, &b->entradas[j - 1]) < 0) {
            b->entradas[j] = b->entradas[j - 1];
            --j;
        }
        b->entradas[j] = x;
    }
    copia(b->aviso, incompleta ? "LIST LIMIT 192" : "BROWSE READY", sizeof b->aviso);
}

static void sube(NavLista *b)
{
    size_t n = strlen(b->ruta);
    if (n <= 1) return;
    if (b->ruta[n - 1] == '/') b->ruta[--n] = 0;
    while (n > 1 && b->ruta[n - 1] != '/') --n;
    if (n <= 1) b->ruta[1] = 0;
    else b->ruta[n - 1] = 0;
    lista(b);
}

/* The MPC's temporary files folder, if it exists on this device. */
static int carpeta_de_proyecto(char ruta[NAV_RUTA])
{
    static const char *const raices[] = {"/media/az01-internal-sd", "/media/az01-internal-sd/User", "/sdcard", "/sdcard/User",
                                         "/media/az01-internal"};
    struct stat s;
    for (unsigned i = 0; i < sizeof raices / sizeof *raices; ++i) {
        snprintf(ruta, NAV_RUTA, "%s/MPC Documents/Temporary Files", raices[i]);
        if (!stat(ruta, &s) && S_ISDIR(s.st_mode)) return 1;
    }
    ruta[0] = 0;
    return 0;
}

/* Where the browser opens: in MEDIA, where the MPC mounts the drives. This is by design
 * and differs from RE:CUE 0.5.1 (there it opens at the root and, when a project is reopened, in the saved folder):
 * it holds for a new instance, for the second one and for a reopened project. From there FOLDER UP still
 * reaches the root. If MEDIA cannot be read, it opens at the root. */
static void abre_en_media(NavLista *b)
{
    copia(b->ruta, "/media", sizeof b->ruta);
    lista(b);
    if (b->n) return;
    DIR *hay = opendir(b->ruta);
    if (hay) closedir(hay);
    else {
        copia(b->ruta, "/", sizeof b->ruta);
        lista(b);
    }
}

void nav_inicia(Estado *e)
{
    Navegador *v = &e->nav;
    memset(v, 0, sizeof *v);
    abre_en_media(&v->listas[0]);
    e_pon(&e->falta, 0);
}

/* --- idle turn ------------------------------------------------------------- */
void nav_atiende(Estado *e, struct Trabajos *t)
{
    Navegador *v = &e->nav;
    /* What the worker finished since the previous turn. */
    char motivo[64];
    int nueva;
    uint32_t fase = trabajos_novedad(t, motivo, sizeof motivo, &nueva);
    if (fase == CARGA_HECHA) {
        e_pon(&e->falta, 0);
        nav_dice(e, "AUDIO LOADED");
    } else if (fase == CARGA_FALLO && !nueva) {
        e_pon(&e->falta, 1);
        nav_dice(e, "MISSING: SELECT FILE + OPEN");
    } else if (fase == CARGA_FALLO) nav_dice(e, motivo[0] ? motivo : "LOAD CANCELLED");
    uint32_t prueba = trabajos_novedad_prueba(t);
    if (prueba == PRUEBA_LISTA || prueba == PRUEBA_FUERA) nav_dice(e, "BROWSE READY");
    else if (prueba == PRUEBA_FALLO) nav_dice(e, "PREVIEW UNAVAILABLE");

    /* With the worker busy the orders wait: they are handled when it finishes. */
    if (trabajos_ocupado(t)) return;
    uint32_t orden = e_cambia(&v->ordenes, 0);
    if (!orden) return;
    unsigned antes = __atomic_load_n(&v->publicada, __ATOMIC_ACQUIRE) & 1u;
    NavLista *b = borrador(e);
    int fila = fila_de(e, b->n);
    if (orden & ORDEN_LUGARES) {
        static const char *const lugares[] = {"/", "/media", "/mnt"};
        for (unsigned k = 0; k < 4; k++) {
            if (!(orden & ((uint32_t)ORDEN_LUGAR << k))) continue;
            char proyecto[NAV_RUTA];
            if (k == 3 && !carpeta_de_proyecto(proyecto)) {
                copia(b->aviso, "PROJECT UNAVAILABLE", sizeof b->aviso);
                continue;
            }
            copia(b->ruta, k == 3 ? proyecto : lugares[k], sizeof b->ruta);
            lista(b);
            fila = 0;
        }
    }
    if (orden & ORDEN_SUBIR) {
        if (strlen(b->ruta) > 1) fila = 0;
        sube(b);
        e_pon(&v->botones[NAV_B_SUBIR], 0);
    }
    if ((orden & ORDEN_DOBLE) && !(orden & 63u) && e_u(&v->abre_entrada) == entrada_de(b, fila)) orden |= ORDEN_ABRIR;
    if ((orden & ORDEN_ABRIR) && fila < b->n) {
        char ruta[NAV_RUTA];
        const NavEntrada *x = &b->entradas[fila];
        if (!une(ruta, sizeof ruta, b->ruta, x->nombre)) copia(b->aviso, "PATH TOO LONG", sizeof b->aviso);
        else if (x->carpeta) {
            copia(b->ruta, ruta, sizeof b->ruta);
            lista(b);
            fila = 0;
        } else {
            /* If the project's recording is missing, the one being opened replaces it and the pads are left alone. */
            trabajos_carga(t, ruta, !e_u(&e->falta), 1);
            copia(b->aviso, "LOADING AUDIO", sizeof b->aviso);
        }
    }
    if ((orden & ORDEN_PRUEBA) && !trabajos_ocupado(t)) {
        uint32_t ficha = e_u(&e->prueba_pide);
        if ((ficha & 1u) && !trabajos_prueba_pedida(t, ficha)) {
            char ruta[NAV_RUTA];
            if (fila >= b->n || b->entradas[fila].carpeta || !une(ruta, sizeof ruta, b->ruta, b->entradas[fila].nombre)) {
                estado_calla_prueba(e);
                copia(b->aviso, "SELECT AUDIO TO PREVIEW", sizeof b->aviso);
            } else {
                trabajos_prueba(t, ruta, ficha);
                copia(b->aviso, "PREPARING PREVIEW", sizeof b->aviso);
            }
        }
    }
    if (strcmp(b->ruta, v->listas[antes].ruta)) e_pon(&v->tope, (uint32_t)((fila / NAV_FILAS) * NAV_FILAS));
    e_pon(&v->fila, (uint32_t)fila);
    publica(e, b, 1);
}

/* --- saving and restoring -------------------------------------------------- */
void nav_guarda(Estado *e, char ruta[NAV_RUTA], uint32_t *fila, uint32_t *tope)
{
    unsigned h;
    const NavLista *b = lee(e, &h);
    memset(ruta, 0, NAV_RUTA);
    copia(ruta, b->ruta, NAV_RUTA);
    *fila = (uint32_t)fila_de(e, b->n);
    *tope = (uint32_t)tope_de(e, b->n);
    suelta(e, h);
}

/* A reopened project also opens in MEDIA, on the first row: the folder that was saved with the project
 * is no longer recovered (by design). Whatever was pending from the previous job is forgotten. */
void nav_restaura(Estado *e)
{
    Navegador *v = &e->nav;
    e_pon(&v->ordenes, 0);
    e_pon(&v->toque_entrada, 0);
    e_pon(&v->abre_entrada, 0);
    estado_calla_prueba(e);
    NavLista *b = borrador(e);
    abre_en_media(b);
    e_pon(&v->fila, 0);
    e_pon(&v->tope, 0);
    publica(e, b, 1);
}
