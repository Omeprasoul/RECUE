/* Non-audio side of paginas.h: the temporary file and the read-ahead.
 * A single thread serves all the long variants that exist. */
#include "paginas.h"
#include "identidad.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

/* --- working folder -------------------------------------------------------
 * On the MPC, only the internal storage that is /data: /media/az01-internal, if it is that same
 * device and it is eMMC (the name of the mount point is not enough: the device is checked).
 * Not the card, not a tmpfs, not any other mount: if that folder is no good there is no working
 * folder, and whatever needs it fails without writing anywhere else.
 * On the test bench, the root given by RECUE_R_TRABAJO, which is then the only one. */
static int es_interno(const char *montaje)
{
    struct stat disp, padre, datos;
    char sys[160], tipo[16];
    if (stat(montaje, &disp) || stat("/media", &padre) || disp.st_dev == padre.st_dev) return 0;
    if (stat("/data", &datos) || disp.st_dev != datos.st_dev) return 0;
    snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u/../device/type", major(disp.st_dev), minor(disp.st_dev));
    FILE *f = fopen(sys, "r");
    if (!f) return 0;
    int ok = fgets(tipo, sizeof tipo, f) && !strcmp(tipo, "MMC\n");
    fclose(f);
    return ok;
}

static int directorio(char *destino, size_t cap, const char *padre, const char *nombre)
{
    int n = snprintf(destino, cap, "%s/%s", padre, nombre);
    if (n < 0 || (size_t)n >= cap || (mkdir(destino, 0700) && errno != EEXIST)) return 0;
    int fd = open(destino, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

int carpeta_trabajo(char *destino, size_t cap, const char *nombre)
{
    const char *raiz = getenv("RECUE_R_TRABAJO"), *interna = "/media/az01-internal";
    char local[1024];
    if (!raiz && es_interno(interna) && directorio(local, sizeof local, interna, RECUE_CARPETA)) raiz = local;
    return raiz && raiz[0] == '/' && directorio(destino, cap, raiz, nombre);
}

/* --- windows -------------------------------------------------------------- */
static int hueco_reserva(PaginaHueco *h)
{
    if (h->datos) return 1;
    void *p = mmap(NULL, PAGINA_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    h->datos = p;
    (void)mlock(p, PAGINA_BYTES);   /* if the system will not let it be locked, it is still anonymous memory */
    return 1;
}

static void hueco_descarta(PaginaHueco *h)
{
    if (h->datos) munmap(h->datos, PAGINA_BYTES);
    h->datos = NULL;
}

/* Brings a page into a free slot. 1 if it is already there or was brought in. */
static int trae(Paginas *p, unsigned pagina)
{
    if (pagina >= p->paginas || __atomic_load_n(&p->directorio[pagina], __ATOMIC_ACQUIRE) >= 0) return 1;
    size_t primero = (size_t)pagina * PAGINA_FRAMES;
    size_t cuenta = p->frames - primero < PAGINA_FRAMES + 1 ? p->frames - primero : PAGINA_FRAMES + 1;
    if (__atomic_load_n(&p->escritos, __ATOMIC_ACQUIRE) < primero + cuenta) return 0;   /* not fully written yet */
    for (unsigned i = 0; i < p->capacidad; ++i) {
        PaginaHueco *h = &p->huecos[i];
        unsigned vieja = __atomic_load_n(&h->pagina, __ATOMIC_ACQUIRE);
        if (vieja != PAGINA_AUSENTE && p->queridas[vieja]) continue;
        int cero = 0;
        if (!__atomic_compare_exchange_n(&h->fijada, &cero, -1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) continue;
        if (vieja != PAGINA_AUSENTE) __atomic_store_n(&p->directorio[vieja], -1, __ATOMIC_RELEASE);
        __atomic_store_n(&h->pagina, PAGINA_AUSENTE, __ATOMIC_RELEASE);
        int bien = hueco_reserva(h);
        for (size_t hecho = 0; bien && hecho < cuenta * 8;) {
            ssize_t n = pread(p->fichero, (char *)h->datos + hecho, cuenta * 8 - hecho, (off_t)(primero * 8 + hecho));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) bien = 0;
            else hecho += (size_t)n;
        }
        if (!bien) {
            __atomic_store_n(&p->fallo, 1, __ATOMIC_RELEASE);
            __atomic_store_n(&h->fijada, 0, __ATOMIC_RELEASE);
            return 0;
        }
        __atomic_store_n(&h->pagina, pagina, __ATOMIC_RELEASE);
        __atomic_store_n(&h->fijada, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&p->directorio[pagina], (int)i, __ATOMIC_RELEASE);
        return 1;
    }
    return 0;   /* an audio block still holds the window that was going to be reused: next time */
}

/* One pass: brings in what the voices are reading (and what comes next) and the entry point of
 * each, and releases the windows nobody wants any more. */
static void atiende(Paginas *p, int solo_lo_urgente)
{
    unsigned ahora[PAGINA_VOCES], entrada[PAGINA_VOCES];
    for (unsigned i = 0; i < PAGINA_VOCES; ++i) {
        ahora[i] = __atomic_load_n(&p->en_curso[i], __ATOMIC_ACQUIRE);
        entrada[i] = __atomic_load_n(&p->entrada[i], __ATOMIC_ACQUIRE);
    }
    if (p->al_dia && !memcmp(ahora, p->visto_en_curso, sizeof ahora) && !memcmp(entrada, p->visto_entrada, sizeof entrada)) return;
    p->al_dia = 0;
    memset(p->queridas, 0, p->paginas);
    for (unsigned i = 0; i < PAGINA_VOCES; ++i) {
        if (entrada[i] < p->paginas) {
            p->queridas[entrada[i]] = 1;
            if (entrada[i] + 1 < p->paginas) p->queridas[entrada[i] + 1] = 1;
        }
        if (ahora[i] < p->paginas)
            for (unsigned j = 0; j <= p->adelanto && ahora[i] + j < p->paginas; ++j) p->queridas[ahora[i] + j] = 1;
    }
    int bien = 1;
    if (solo_lo_urgente) {
        for (unsigned i = 0; i < PAGINA_VOCES; ++i) if (ahora[i] < p->paginas) trae(p, ahora[i]);
        for (unsigned i = 0; i < PAGINA_VOCES; ++i) if (entrada[i] < p->paginas) trae(p, entrada[i]);
        return;
    }
    for (unsigned j = 0; j <= p->adelanto; ++j)
        for (unsigned i = 0; i < PAGINA_VOCES; ++i)
            if (ahora[i] < p->paginas) bien = trae(p, ahora[i] + j) && bien;
    for (unsigned i = 0; i < PAGINA_VOCES; ++i)
        if (entrada[i] < p->paginas) {
            bien = trae(p, entrada[i]) && bien;
            bien = trae(p, entrada[i] + 1) && bien;
        }
    for (unsigned i = 0; i < p->capacidad; ++i) {
        PaginaHueco *h = &p->huecos[i];
        unsigned pagina = __atomic_load_n(&h->pagina, __ATOMIC_ACQUIRE);
        int cero = 0;
        if (pagina >= p->paginas || p->queridas[pagina]) continue;
        if (!__atomic_compare_exchange_n(&h->fijada, &cero, -1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            bien = 0;
            continue;
        }
        __atomic_store_n(&p->directorio[pagina], -1, __ATOMIC_RELEASE);
        __atomic_store_n(&h->pagina, PAGINA_AUSENTE, __ATOMIC_RELEASE);
        hueco_descarta(h);
        __atomic_store_n(&h->fijada, 0, __ATOMIC_RELEASE);
    }
    if (bien) {
        memcpy(p->visto_en_curso, ahora, sizeof ahora);
        memcpy(p->visto_entrada, entrada, sizeof entrada);
        p->al_dia = 1;
    }
}

/* Is any voice missing the window it is reading or the one it enters at? */
static int urge(const Paginas *p)
{
    for (unsigned i = 0; i < PAGINA_VOCES; ++i) {
        unsigned ahora = __atomic_load_n(&p->en_curso[i], __ATOMIC_ACQUIRE), entrada = __atomic_load_n(&p->entrada[i], __ATOMIC_ACQUIRE);
        if ((ahora < p->paginas && __atomic_load_n(&p->directorio[ahora], __ATOMIC_ACQUIRE) < 0) ||
            (entrada < p->paginas && __atomic_load_n(&p->directorio[entrada], __ATOMIC_ACQUIRE) < 0)) return 1;
    }
    return 0;
}

/* --- the read-ahead thread ------------------------------------------------ */
static pthread_mutex_t vida = PTHREAD_MUTEX_INITIALIZER, lista = PTHREAD_MUTEX_INITIALIZER;
static Paginas *todas;
static pthread_t hilo;

static void *lectura(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&lista);
        if (!todas) {
            pthread_mutex_unlock(&lista);
            return NULL;
        }
        /* First what is already needed in any of them; then, the read-ahead of all of them. */
        for (Paginas *p = todas; p; p = p->siguiente)
            if (!__atomic_load_n(&p->fallo, __ATOMIC_ACQUIRE) && urge(p)) {
                p->al_dia = 0;
                atiende(p, 1);
            }
        for (Paginas *p = todas; p; p = p->siguiente)
            if (!__atomic_load_n(&p->fallo, __ATOMIC_ACQUIRE)) atiende(p, 0);
        pthread_mutex_unlock(&lista);
        struct timespec pausa = {0, 5000000};
        nanosleep(&pausa, NULL);
    }
}

static int apunta(Paginas *p)
{
    int bien = 1;
    pthread_mutex_lock(&vida);
    pthread_mutex_lock(&lista);
    int primera = !todas;
    p->siguiente = todas;
    todas = p;
    pthread_mutex_unlock(&lista);
    if (primera && pthread_create(&hilo, NULL, lectura, NULL)) {
        pthread_mutex_lock(&lista);
        todas = NULL;
        pthread_mutex_unlock(&lista);
        bien = 0;
    }
    pthread_mutex_unlock(&vida);
    return bien;
}

static void borra(Paginas *p)
{
    pthread_mutex_lock(&vida);
    pthread_mutex_lock(&lista);
    Paginas **enlace = &todas;
    while (*enlace && *enlace != p) enlace = &(*enlace)->siguiente;
    int estaba = *enlace == p;
    if (estaba) *enlace = p->siguiente;
    int vacia = !todas;
    pthread_mutex_unlock(&lista);
    if (estaba && vacia) pthread_join(hilo, NULL);
    pthread_mutex_unlock(&vida);
}

/* --- lifetime -------------------------------------------------------------- */
size_t paginas_cargo(size_t frames)
{
    /* Short cuts stay in memory. Long ones only charge the entry point
     * and the read-ahead windows. */
    if (frames <= PAGINAS_RESIDENTE) return 0;
    size_t paginas = (frames + PAGINA_FRAMES - 1) / PAGINA_FRAMES;
    return (paginas < 5 ? paginas : 5) * PAGINA_BYTES;
}

static void libera(Paginas *p)
{
    if (!p) return;
    if (p->huecos) for (unsigned i = 0; i < p->capacidad; ++i) hueco_descarta(&p->huecos[i]);
    if (p->fichero >= 0) close(p->fichero);
    free(p->huecos);
    free(p->directorio);
    free(p->queridas);
    free(p);
}

Paginas *paginas_crea(size_t frames, int *error)
{
    char carpeta[1024], ruta[1100];
    *error = -6;
    if (!frames || frames > 0xffffffffu - PAGINA_FRAMES || !carpeta_trabajo(carpeta, sizeof carpeta, "Warp")) return NULL;
    Paginas *p = calloc(1, sizeof *p);
    if (!p) {
        *error = -2;
        return NULL;
    }
    p->fichero = -1;
    p->frames = (unsigned)frames;
    p->paginas = (unsigned)((frames + PAGINA_FRAMES - 1) / PAGINA_FRAMES);
    p->adelanto = 2;
    p->capacidad = PAGINA_VOCES * (p->adelanto + 3) + 1;
    if (p->capacidad > p->paginas) p->capacidad = p->paginas;
    p->huecos = calloc(p->capacidad, sizeof *p->huecos);
    p->directorio = malloc(p->paginas * sizeof *p->directorio);
    p->queridas = calloc(p->paginas, 1);
    if (!p->huecos || !p->directorio || !p->queridas) {
        *error = -2;
        libera(p);
        return NULL;
    }
    for (unsigned i = 0; i < p->paginas; ++i) p->directorio[i] = -1;
    for (unsigned i = 0; i < p->capacidad; ++i) p->huecos[i].pagina = PAGINA_AUSENTE;
    for (unsigned i = 0; i < PAGINA_VOCES; ++i) p->en_curso[i] = p->entrada[i] = PAGINA_AUSENTE;
    p->entrada[0] = 0;
    /* The file is nameless from the start: it goes away by itself, whatever happens. */
    snprintf(ruta, sizeof ruta, "%s/corte-XXXXXX", carpeta);
    p->fichero = mkstemp(ruta);
    if (p->fichero < 0 || unlink(ruta)) {
        libera(p);
        return NULL;
    }
    if (!apunta(p)) {
        *error = -2;
        libera(p);
        return NULL;
    }
    *error = 0;
    return p;
}

void paginas_destruye(Paginas *p)
{
    if (!p) return;
    borra(p);
    libera(p);
}

int paginas_escribe(Paginas *p, size_t primero, size_t cuenta, const float *pcm)
{
    if (!p || primero != p->escritos || cuenta > p->frames - primero) return 0;
    const char *origen = (const char *)pcm;
    for (size_t hecho = 0; hecho < 8 * cuenta;) {
        ssize_t n = pwrite(p->fichero, origen + hecho, 8 * cuenta - hecho, (off_t)(8 * primero + hecho));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        hecho += (size_t)n;
    }
    __atomic_store_n(&p->escritos, (unsigned)(primero + cuenta), __ATOMIC_RELEASE);
    return 1;
}
