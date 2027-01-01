/* Crash diagnostics: see diag.h. Without RECUE_DIAG this unit is left empty. */
#include "diag.h"

#ifdef RECUE_DIAG
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include "estado.h"
#include "identidad.h"
#include "paginas.h"
#include "mpc_vst2_abi.h"

#if defined(__arm__)
#define ARQ "arm32"
#elif defined(__aarch64__)
#define ARQ "arm64"
#else
#define ARQ "nativo"
#endif

/* The stamp of this build: it goes into the crash file and into the binary, to match
 * the file with the unstripped copy that is kept on the test bench. */
#ifdef RECUE_PROCEDENCIA      /* the commit and the fingerprint of src/ it was built with */
#define MARCA RECUE_NOMBRE " " ARQ " compilado " __DATE__ " " __TIME__ " " RECUE_PROCEDENCIA
#else
#define MARCA RECUE_NOMBRE " " ARQ " compilado " __DATE__ " " __TIME__
#endif

enum { ANILLO = 512, SENALES = 5, PILAS = 4, PILA_BYTES = 64 * 1024, RUTA = 1024, FICHEROS = 2, CAIDAS_MAX = 3, MARCOS = 48,
       TRAMOS = 384, PALABRAS = 2048, AJENAS = 160, CRUDAS = 256, REPETIDAS_MAX = 6, GENERACIONES = 8, ENTREGAS_MAX = 16, RACHA_S = 2, CALMA_S = 3 };
enum { D_LECTURAS, D_TEXTOS, D_ESCRITURAS, D_DESPACHOS, D_CUENTAS };

typedef struct {
    uint32_t bloque;        /* audio block in progress when it was recorded */
    uint16_t idle;          /* idle turn in progress (the low 16 bits) */
    uint8_t clase, veces;   /* veces: how many identical ones in a row it sums up (up to 255) */
    int32_t a;
    uint32_t b;
} Suceso;

static struct {
    Suceso anillo[ANILLO];
    uint32_t puestos;                       /* how many have been recorded in total */
    uint32_t bloques, idles;
    uint32_t en_audio, en_idle;
    int32_t host_op, host_indice;           /* call to the host in progress; -1, none */
    uint32_t dentro[D_CUENTAS];             /* what the host has asked of us inside that call, before it has returned */
    int32_t despacho;                       /* last opcode received */
    uintptr_t base, fin;                    /* where this library is loaded */
    char ficheros[FICHEROS][RUTA];          /* where a crash is written */
    const Estado *estado;
    pthread_t hilo_audio, hilo_idle;
    uint32_t hay_audio, hay_idle;
    struct sigaction debajo[SENALES][GENERACIONES];     /* what each entry of ours covered when it was installed, signal by signal */
    uint32_t generaciones[SENALES], repasando, entregas, racha, retirado;
    uint32_t cayendo, caidas, repetidas;
    struct timespec primera;                /* when the last complete crash was written */
} d = {.host_op = -1, .despacho = -1};

/* Where the code of each module of the process is (the program, libc, the other libraries): to say
 * which module each return address on the stack belongs to. It is rebuilt on every open, in the table that is
 * not in use, and then the tables are swapped. */
typedef struct {
    uintptr_t desde, hasta, base;
    char nombre[40];
} Tramo;
static Tramo tramos[2][TRAMOS];
static uint32_t n_tramos[2], tabla_viva;

/* The message glibc leaves before aborting (an assert, a corrupted heap, a smashed stack). */
struct mensaje_de_abort {
    unsigned tam;
    char texto[];
};
static struct mensaje_de_abort **mensaje_glibc;     /* &__abort_msg, or NULL if this glibc does not expose it */

static const int senales[SENALES] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
static const char *const nombres[SENALES] = {"SIGSEGV", "SIGBUS", "SIGILL", "SIGFPE", "SIGABRT"};

/* A separate stack for the handler in each thread of ours that does not already have one: if what
 * fails is the thread's stack, the handler would not fit on it. */
static char pilas[PILAS][PILA_BYTES];
static pthread_t duenas[PILAS];
static uint32_t n_pilas;

/* --- the ring: memory only -------------------------------------------------- */
void diag_apunta(unsigned clase, int32_t a, uint32_t b)
{
    uint32_t n = __atomic_load_n(&d.puestos, __ATOMIC_RELAXED);
    /* The same thing again is folded into the one already there, with the latest value: a drag or the
     * pressure on a pad does not push everything else out. Continuous data (pressure, controllers,
     * pitch bend) is also looked for a few events back, in case several pads alternate. */
    unsigned atras = 1;
    if (clase == DIAG_MIDI) {
        unsigned orden = (unsigned)a & 0xf0u;
        if (orden == 0xa0 || orden == 0xb0 || orden == 0xd0 || orden == 0xe0) atras = 8;
    }
    for (unsigned k = 1; k <= atras && k <= n; k++) {
        Suceso *s = &d.anillo[(n - k) % ANILLO];
        if (s->clase != clase || s->a != a || (clase == DIAG_DESPACHO && s->b != b)) continue;
        s->b = b;
        s->bloque = __atomic_load_n(&d.bloques, __ATOMIC_RELAXED);
        s->idle = (uint16_t)__atomic_load_n(&d.idles, __ATOMIC_RELAXED);
        if (s->veces < 255) s->veces++;
        return;
    }
    n = __atomic_fetch_add(&d.puestos, 1, __ATOMIC_RELAXED);
    Suceso *s = &d.anillo[n % ANILLO];
    s->bloque = __atomic_load_n(&d.bloques, __ATOMIC_RELAXED);
    s->idle = (uint16_t)__atomic_load_n(&d.idles, __ATOMIC_RELAXED);
    s->clase = (uint8_t)clase;
    s->veces = 1;
    s->a = a;
    s->b = b;
}

/* Whether the caller is the idle thread and is inside a call of ours to the host (a 42 or a change
 * notification) that has not returned yet: whatever arrives this way, the host is asking for from inside that call. */
static int dentro_de_host(void)
{
    return __atomic_load_n(&d.host_op, __ATOMIC_RELAXED) >= 0 && __atomic_load_n(&d.hay_idle, __ATOMIC_RELAXED) &&
           pthread_equal(pthread_self(), d.hilo_idle);
}

void diag_setter(int32_t indice, float valor)
{
    union { float f; uint32_t u; } v = {valor};
    if (dentro_de_host()) __atomic_fetch_add(&d.dentro[D_ESCRITURAS], 1, __ATOMIC_RELAXED);
    diag_apunta(DIAG_SETTER, indice, v.u);
}

void diag_lectura(void)
{
    if (dentro_de_host()) __atomic_fetch_add(&d.dentro[D_LECTURAS], 1, __ATOMIC_RELAXED);
}

void diag_eventos(const void *eventos)
{
    const struct VstEvents *lista = eventos;
    if (!lista) return;
    int cuenta = lista->numEvents;
    if (cuenta > 256) cuenta = 256;
    for (int i = 0; i < cuenta; i++) {
        const struct VstEvent *v = lista->events[i];
        if (!v) continue;
        if (v->type != 1 || v->byteSize < 32) {     /* not MIDI: its type and the size it claims */
            diag_apunta(DIAG_EVENTO, v->type, (uint32_t)v->byteSize);
            continue;
        }
        const struct VstMidiEvent *m = (const struct VstMidiEvent *)v;
        unsigned estado = (unsigned char)m->midiData[0], uno = (unsigned char)m->midiData[1], dos = (unsigned char)m->midiData[2];
        unsigned orden = estado & 0xf0u;
        /* The key: the command and, where it names a note or a controller, which one. */
        int32_t clave = (int32_t)(orden == 0x80 || orden == 0x90 || orden == 0xa0 || orden == 0xb0 ? estado | uno << 8 : estado);
        uint32_t desfase = m->deltaFrames < 0 ? 0x7fffu : m->deltaFrames > 0x7ffe ? 0x7ffeu : (uint32_t)m->deltaFrames;
        diag_apunta(DIAG_MIDI, clave, uno | dos << 8 | (uint32_t)(m->flags & 1) << 16 | desfase << 17);
    }
}

void diag_despacho(int32_t op)
{
    __atomic_store_n(&d.despacho, op, __ATOMIC_RELAXED);
    int en_host = dentro_de_host();
    if (en_host) __atomic_fetch_add(&d.dentro[op >= 6 && op <= 8 ? D_TEXTOS : D_DESPACHOS], 1, __ATOMIC_RELAXED);
    /* Idle turns, events (recorded separately) and the three text queries are not recorded: there are thousands. */
    if (op == 19 || op == 53 || op == 25 || (op >= 6 && op <= 8)) return;
    /* Where it comes from: bit 0, inside our idle and on its thread; bit 1, from the audio thread; bit 2,
     * inside a call of ours to the host, and then which one (bits 8 to 15) and with which index (16 to 31). */
    pthread_t yo = pthread_self();
    uint32_t b = 0;
    if (__atomic_load_n(&d.hay_idle, __ATOMIC_RELAXED) && __atomic_load_n(&d.en_idle, __ATOMIC_RELAXED) && pthread_equal(yo, d.hilo_idle)) b |= 1;
    if (__atomic_load_n(&d.hay_audio, __ATOMIC_RELAXED) && pthread_equal(yo, d.hilo_audio)) b |= 2;
    if (en_host)
        b |= 4 | ((uint32_t)__atomic_load_n(&d.host_op, __ATOMIC_RELAXED) & 0xffu) << 8 |
             ((uint32_t)__atomic_load_n(&d.host_indice, __ATOMIC_RELAXED) & 0xffffu) << 16;
    diag_apunta(DIAG_DESPACHO, op, b);
}

static void pila_propia(void)
{
    pthread_t yo = pthread_self();
    uint32_t n = __atomic_load_n(&n_pilas, __ATOMIC_ACQUIRE);
    for (uint32_t k = 0; k < n && k < PILAS; k++)
        if (pthread_equal(duenas[k], yo)) return;
    if (n >= PILAS) return;
    uint32_t mia = __atomic_fetch_add(&n_pilas, 1, __ATOMIC_ACQ_REL);
    if (mia >= PILAS) return;
    duenas[mia] = yo;
    stack_t hay;
    if (sigaltstack(NULL, &hay) || !(hay.ss_flags & SS_DISABLE)) return;    /* it already has its own */
    stack_t nueva = {.ss_sp = pilas[mia], .ss_size = PILA_BYTES, .ss_flags = 0};
    sigaltstack(&nueva, NULL);
}

void diag_audio(int dentro)
{
    if (dentro) {
        d.hilo_audio = pthread_self();
        __atomic_store_n(&d.hay_audio, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&d.bloques, 1, __ATOMIC_RELAXED);
        pila_propia();
    }
    __atomic_store_n(&d.en_audio, (uint32_t)dentro, __ATOMIC_RELAXED);
}

static void repasa(void);

void diag_idle(int dentro)
{
    if (dentro) {
        repasa();
        d.hilo_idle = pthread_self();
        __atomic_store_n(&d.hay_idle, 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&d.idles, 1, __ATOMIC_RELAXED);
        pila_propia();
    }
    __atomic_store_n(&d.en_idle, (uint32_t)dentro, __ATOMIC_RELAXED);
}

void diag_host(int32_t op, int32_t indice)
{
    if (op < 0) {
        /* It has returned. If it asked us for anything while inside, that is recorded: a, the call; b, how many reads (12 bits),
         * texts (12), writes (4) and other dispatches (4). */
        int32_t era = __atomic_exchange_n(&d.host_op, -1, __ATOMIC_RELAXED);
        uint32_t c[D_CUENTAS], hubo = 0;
        for (int k = 0; k < D_CUENTAS; k++) hubo |= c[k] = __atomic_exchange_n(&d.dentro[k], 0, __ATOMIC_RELAXED);
        if (hubo)
            diag_apunta(DIAG_REENTRADA, era,
                        (c[D_LECTURAS] > 0xfff ? 0xfff : c[D_LECTURAS]) | (c[D_TEXTOS] > 0xfff ? 0xfff : c[D_TEXTOS]) << 12 |
                        (c[D_ESCRITURAS] > 0xf ? 0xf : c[D_ESCRITURAS]) << 24 | (c[D_DESPACHOS] > 0xf ? 0xfu : c[D_DESPACHOS]) << 28);
        return;
    }
    /* Identical calls within one idle are folded into one event: how many, and the first index and the last. */
    uint32_t n = __atomic_load_n(&d.puestos, __ATOMIC_RELAXED);
    uint16_t idle = (uint16_t)__atomic_load_n(&d.idles, __ATOMIC_RELAXED);
    Suceso *ultimo = n ? &d.anillo[(n - 1) % ANILLO] : NULL;
    if (ultimo && ultimo->clase == DIAG_HOST && ultimo->a == op && ultimo->idle == idle) {
        ultimo->b = (ultimo->b & 0xffff0000u) | ((uint32_t)indice & 0xffffu);
        if (ultimo->veces < 255) ultimo->veces++;
    } else {
        n = __atomic_fetch_add(&d.puestos, 1, __ATOMIC_RELAXED);
        Suceso *s = &d.anillo[n % ANILLO];
        s->bloque = __atomic_load_n(&d.bloques, __ATOMIC_RELAXED);
        s->idle = idle;
        s->clase = DIAG_HOST;
        s->veces = 1;
        s->a = op;
        s->b = ((uint32_t)indice & 0xffffu) << 16 | ((uint32_t)indice & 0xffffu);
    }
    for (int k = 0; k < D_CUENTAS; k++) __atomic_store_n(&d.dentro[k], 0, __ATOMIC_RELAXED);
    __atomic_store_n(&d.host_indice, indice, __ATOMIC_RELAXED);
    __atomic_store_n(&d.host_op, op, __ATOMIC_RELAXED);
}

/* --- writing inside the handler: only open, write, read, pipe, fsync and close ---------- */
static int salidas[FICHEROS];
static char linea[512];
static unsigned n_linea;

static void vuelca(void)
{
    for (int k = 0; k < FICHEROS; k++)
        if (salidas[k] >= 0) {
            ssize_t r = write(salidas[k], linea, n_linea);
            (void)r;
        }
    n_linea = 0;
}

static void pon(const char *s)
{
    for (; *s; s++) {
        if (n_linea == sizeof linea) vuelca();
        linea[n_linea++] = *s;
    }
}

static void pon_numero(unsigned long long v, unsigned base, unsigned ancho)
{
    char cifras[24];
    unsigned n = 0;
    do {
        cifras[n++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v && n < sizeof cifras);
    while (n < ancho && n < sizeof cifras) cifras[n++] = '0';
    char al_reves[25];
    for (unsigned k = 0; k < n; k++) al_reves[k] = cifras[n - 1 - k];
    al_reves[n] = 0;
    pon(al_reves);
}

static void pon_entero(long long v)
{
    if (v < 0) {
        pon("-");
        pon_numero(0ull - (unsigned long long)v, 10, 1);
    } else pon_numero((unsigned long long)v, 10, 1);
}

static void pon_hex(uintptr_t v)
{
    pon("0x");
    pon_numero(v, 16, 8);
}

/* An address: inside this library, with its offset, or outside. */
static void pon_lugar(uintptr_t v)
{
    pon_hex(v);
    if (v >= d.base && v < d.fin) {
        pon(" dentro +");
        pon_hex(v - d.base);
    } else pon(" fuera");
}

static void registros(const ucontext_t *uc, uintptr_t *pc, uintptr_t *sp, uintptr_t *lr)
{
#if defined(__arm__)
    const unsigned long *r = &uc->uc_mcontext.arm_r0;       /* r0 to r10, fp, ip, sp, lr, pc and cpsr, consecutive */
    *pc = uc->uc_mcontext.arm_pc;
    *sp = uc->uc_mcontext.arm_sp;
    *lr = uc->uc_mcontext.arm_lr;
    pon("registros:");
    for (unsigned k = 0; k < 17; k++) {
        pon(" ");
        pon_hex(r[k]);
    }
    pon("\n");
#elif defined(__aarch64__)
    *pc = (uintptr_t)uc->uc_mcontext.pc;
    *sp = (uintptr_t)uc->uc_mcontext.sp;
    *lr = (uintptr_t)uc->uc_mcontext.regs[30];
    pon("registros:");
    for (unsigned k = 0; k < 31; k++) {
        pon(" ");
        pon_hex((uintptr_t)uc->uc_mcontext.regs[k]);
    }
    pon(" pstate ");
    pon_hex((uintptr_t)uc->uc_mcontext.pstate);
    pon("\n");
#elif defined(__x86_64__)
    *pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    *sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    *lr = 0;
    pon("registros:");
    for (unsigned k = 0; k < NGREG; k++) {
        pon(" ");
        pon_hex((uintptr_t)uc->uc_mcontext.gregs[k]);
    }
    pon("\n");
#else
    (void)uc;
    *pc = *sp = *lr = 0;
#endif
}

/* Copies memory that may not be readable: it goes through a pipe, and if a piece cannot be read,
 * write says so instead of faulting here. Returns the bytes copied (0 if none). */
static size_t copia_segura(void *destino, const void *origen, size_t bytes)
{
    int tubo[2];
    if (!origen || pipe(tubo)) return 0;
    ssize_t n = write(tubo[1], origen, bytes);
    while (n <= 0 && bytes > 64) {
        bytes /= 2;
        n = write(tubo[1], origen, bytes);
    }
    if (n > 0) n = read(tubo[0], destino, (size_t)n);
    close(tubo[0]);
    close(tubo[1]);
    return n > 0 ? (size_t)n : 0;
}

/* The module whose code contains an address, or NULL. */
static const Tramo *de_quien(uintptr_t v)
{
    uint32_t viva = __atomic_load_n(&tabla_viva, __ATOMIC_ACQUIRE) & 1, n = n_tramos[viva];
    for (uint32_t k = 0; k < n && k < TRAMOS; k++)
        if (v >= tramos[viva][k].desde && v < tramos[viva][k].hasta) return &tramos[viva][k];
    return NULL;
}

/* The stack of the thread that crashed, in three ways: the words that point inside this library (our
 * return addresses, even if the frame walk does not get past the signal), the ones that point to the code of
 * another module (the program, libc...: who called us and what the host called afterwards, with its offset) and
 * the beginning, raw. */
static void *ajenas[AJENAS];
static int n_ajenas;

static void rastrea(uintptr_t sp)
{
    static uintptr_t copia[PALABRAS];
    sp &= ~(uintptr_t)(sizeof(uintptr_t) - 1);
    size_t n = sp ? copia_segura(copia, (const void *)sp, sizeof copia) / sizeof(uintptr_t) : 0;
    pon("pila, direcciones de esta biblioteca en sus primeros ");
    pon_entero((long long)(n * sizeof(uintptr_t)));
    pon(" bytes:\n");
    for (size_t k = 0; k < n; k++)
        if (copia[k] >= d.base && copia[k] < d.fin) {
            pon("  sp+");
            pon_entero((long long)(k * sizeof(uintptr_t)));
            pon(" +");
            pon_hex(copia[k] - d.base);
            pon("\n");
        }
    vuelca();
    pon("pila, direcciones de codigo de otros modulos:\n");
    n_ajenas = 0;
    for (size_t k = 0; k < n && n_ajenas < AJENAS; k++) {
        if (copia[k] >= d.base && copia[k] < d.fin) continue;
        const Tramo *t = de_quien(copia[k]);
        if (!t) continue;
        ajenas[n_ajenas++] = (void *)copia[k];
        pon("  sp+");
        pon_entero((long long)(k * sizeof(uintptr_t)));
        pon(" ");
        pon(t->nombre);
        pon(" +");
        pon_hex(copia[k] - t->base);
        pon("\n");
        if ((n_ajenas & 15) == 15) vuelca();
    }
    vuelca();
    size_t crudas = n < CRUDAS ? n : CRUDAS;
    pon("pila, en crudo, ");
    pon_entero((long long)crudas);
    pon(" palabras:\n");
    for (size_t k = 0; k < crudas; k++) {
        if (k % 8 == 0) {
            pon("  sp+");
            pon_entero((long long)(k * sizeof(uintptr_t)));
            pon(":");
        }
        pon(" ");
        pon_hex(copia[k]);
        if (k % 8 == 7 || k + 1 == crudas) {
            pon("\n");
            vuelca();
        }
    }
}

/* What glibc left behind before aborting, if glibc was the one that aborted. */
static void pon_mensaje(void)
{
    static char texto[400];
    struct mensaje_de_abort *m = NULL;
    pon("mensaje de glibc: ");
    if (!mensaje_glibc) {
        pon("no disponible\n");
        return;
    }
    if (copia_segura(&m, mensaje_glibc, sizeof m) != sizeof m || !m) {
        pon("ninguno\n");
        return;
    }
    size_t n = copia_segura(texto, m->texto, sizeof texto - 1);
    texto[n] = 0;
    for (size_t k = 0; k < n && texto[k]; k++)
        if ((unsigned char)texto[k] < 32) texto[k] = ' ';
    pon(n ? texto : "ilegible");
    pon("\n");
}

static void pon_anillo(void)
{
    uint32_t n = __atomic_load_n(&d.puestos, __ATOMIC_RELAXED), desde = n > ANILLO ? n - ANILLO : 0;
    pon("anillo: ");
    pon_entero(n - desde);
    pon(" de ");
    pon_entero(n);
    pon(" sucesos, el mas antiguo primero (clase bloque idle veces a b)\n");
    for (uint32_t k = desde; k != n; k++) {
        const Suceso *s = &d.anillo[k % ANILLO];
        pon(s->clase == DIAG_SETTER ? "  setter " : s->clase == DIAG_MIDI ? "  midi " : s->clase == DIAG_EVENTO ? "  evento " :
            s->clase == DIAG_HOST ? "  host " : s->clase == DIAG_REENTRADA ? "  reentrada " : "  despacho ");
        pon_entero(s->bloque);
        pon(" ");
        pon_entero(s->idle);
        pon(" ");
        pon_entero(s->veces);
        pon(" ");
        pon_entero(s->a);
        pon(" ");
        pon_hex(s->b);
        pon("\n");
        if ((k & 15) == 15) vuelca();
    }
}

static void pon_mapas(void)
{
    int mapas = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (mapas < 0) return;
    pon("mapas:\n");
    vuelca();
    for (;;) {
        ssize_t n = read(mapas, linea, sizeof linea);
        if (n <= 0) break;
        n_linea = (unsigned)n;
        vuelca();
    }
    close(mapas);
    pon("\n");
}

/* --- handing the signal back -----------------------------------------------------------------
 * Once the file is written, the process has to end just as it would without the diagnostics. The handler
 * that was there is not called like a function: it is put back as it was and the signal reaches it from the
 * kernel, with its context and on its stack, as if nobody had been here. Crashpad, which is what the MPC
 * has installed, does the same (Signals::RestoreHandlerAndReraiseSignalOnReturn).
 *
 * What was underneath: the MPC does not leave the handlers alone. Around each creation of an instance it
 * saves those of four signals with signal(), sets one of its own and, when done, restores what it saved with
 * signal(): the bare function, without SA_SIGINFO or SA_ONSTACK. If what it saved was ours, ours comes back
 * without its flags, and what we noted meanwhile (its temporary one) is no longer valid. That is why ours is
 * not one function but several identical entries: each time something different is covered a different entry
 * is used, and each entry knows what it covered. The one the kernel calls tells, by itself, whom the signal
 * has to be handed back to, whichever copy of ours somebody may have saved and restored. */
#define ENTRADA(g) static void entrada_##g(int senal, siginfo_t *info, void *contexto);
ENTRADA(0) ENTRADA(1) ENTRADA(2) ENTRADA(3) ENTRADA(4) ENTRADA(5) ENTRADA(6) ENTRADA(7)
#undef ENTRADA
static void (*const entradas[GENERACIONES])(int, siginfo_t *, void *) = {entrada_0, entrada_1, entrada_2, entrada_3,
                                                                         entrada_4, entrada_5, entrada_6, entrada_7};

/* Which entry of ours this handler is, whatever flags it carries; -1 if it is someone else's. */
static int generacion_de(const struct sigaction *a)
{
    for (int g = 0; g < GENERACIONES; g++)
        if (a->sa_sigaction == entradas[g]) return g;
    return -1;
}

/* The sigaction of a handler as its owner set it. What we find when covering it may be what the MPC left when it
 * restored it with signal(): the bare function, without SA_SIGINFO, without SA_ONSTACK and with another mask. Crashpad sets
 * the same sigaction on eight signals and the MPC only saves and restores four: on the others it stays as Crashpad set it. If
 * that same function is set with SA_SIGINFO on another signal (right now, or when we covered it), that one is the owner's,
 * whole, and it is the one put back; not the MPC's nor one made up here. If it is nowhere, what was found. */
static void el_de_su_dueno(const struct sigaction *hallado, struct sigaction *suyo)
{
    *suyo = *hallado;
    if ((hallado->sa_flags & SA_SIGINFO) || hallado->sa_handler == SIG_DFL || hallado->sa_handler == SIG_IGN) return;
    for (int s = 1; s <= 64; s++) {
        struct sigaction hay;
        if (s == SIGKILL || s == SIGSTOP || sigaction(s, NULL, &hay)) continue;
        if ((hay.sa_flags & SA_SIGINFO) && hay.sa_sigaction == hallado->sa_sigaction) {
            *suyo = hay;
            return;
        }
    }
    for (int k = 0; k < SENALES; k++) {
        const uint32_t n = __atomic_load_n(&d.generaciones[k], __ATOMIC_ACQUIRE);
        for (uint32_t g = 0; g < n && g < GENERACIONES; g++) {
            const struct sigaction *p = &d.debajo[k][g];
            if ((p->sa_flags & SA_SIGINFO) && p->sa_sigaction == hallado->sa_sigaction) {
                *suyo = *p;
                return;
            }
        }
    }
}

/* Gets us out of the way: each signal goes back to the handler we covered, with its owner's sigaction. */
static void retira(void)
{
    for (int k = 0; k < SENALES; k++) {
        struct sigaction hay, suyo;
        if (sigaction(senales[k], NULL, &hay)) continue;
        int g = generacion_de(&hay);
        if (g < 0) continue;
        el_de_su_dueno(&d.debajo[k][g], &suyo);
        sigaction(senales[k], &suyo, NULL);
    }
}

/* If an instruction caused it, it faults again on return: nothing has to be sent. If someone sent it (abort),
 * it is sent again to this thread, with the same data if they can be trusted; it stays pending until we return. */
static void reenvia(int senal, const siginfo_t *info)
{
    if (info && info->si_code > 0 && (senal == SIGSEGV || senal == SIGBUS || senal == SIGILL || senal == SIGFPE)) return;
    long yo = getpid(), hilo = syscall(SYS_gettid);
    if (!info || syscall(SYS_rt_tgsigqueueinfo, yo, hilo, senal, info)) syscall(SYS_tgkill, yo, hilo, senal);
}

static void entrega(int k, unsigned g, int senal, siginfo_t *info, void *contexto, int del_nucleo, int fiable)
{
    struct timespec ahora = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &ahora);
    const uint32_t s = (uint32_t)ahora.tv_sec;
    if (s - __atomic_load_n(&d.racha, __ATOMIC_RELAXED) > RACHA_S) {
        __atomic_store_n(&d.racha, s, __ATOMIC_RELAXED);
        __atomic_store_n(&d.entregas, 0, __ATOMIC_RELAXED);
    }
    if (__atomic_add_fetch(&d.entregas, 1, __ATOMIC_SEQ_CST) > ENTREGAS_MAX) {
        /* The signal comes through here again and again within a couple of seconds: it is a loop, and we are in it.
         * Whatever happens, the process ends: an MPC that dies restarts by itself; one that spins does not. */
        struct sigaction sistema;
        memset(&sistema, 0, sizeof sistema);
        sistema.sa_handler = SIG_DFL;
        sigaction(senal, &sistema, NULL);
        syscall(SYS_tgkill, (long)getpid(), syscall(SYS_gettid), senal);
        return;
    }
    if (del_nucleo) {
        /* From now on and for a few seconds nobody puts us in front again: otherwise an idle turn on another
         * thread could cover it again between our restoring it and its arrival. */
        __atomic_store_n(&d.retirado, s | 1, __ATOMIC_RELEASE);
        retira();
        reenvia(senal, fiable ? info : NULL);
        return;
    }
    /* We are being called as a function: someone who installed itself later saved our address and is following its chain.
     * Without us it would have called the one we covered: that one is called all the same, with what we were passed. */
    const struct sigaction *p = &d.debajo[k][g];
    if (p->sa_flags & SA_SIGINFO) {
        if (p->sa_sigaction) p->sa_sigaction(senal, info, contexto);
    } else if (p->sa_handler != SIG_DFL && p->sa_handler != SIG_IGN) p->sa_handler(senal);
}

static void pon_anterior(int k, unsigned g)
{
    const struct sigaction *p = &d.debajo[k][g];
    pon("anterior: ");
    if (!(p->sa_flags & SA_SIGINFO) && p->sa_handler == SIG_DFL) pon("sistema");
    else if (!(p->sa_flags & SA_SIGINFO) && p->sa_handler == SIG_IGN) pon("ignorada");
    else {
        uintptr_t v = (uintptr_t)p->sa_sigaction;
        const Tramo *t = de_quien(v);
        pon_hex(v);
        pon(" ");
        pon(t ? t->nombre : "?");
        pon(" +");
        pon_hex(t ? v - t->base : 0);
    }
    struct sigaction suyo;
    el_de_su_dueno(p, &suyo);
    pon(" banderas ");
    pon_hex((uintptr_t)(unsigned long)p->sa_flags);
    pon(" se repone con ");
    pon_hex((uintptr_t)(unsigned long)suyo.sa_flags);
    pon("\n");
}

/* Walking the stack is the only thing that can fail in here (a pc that belongs to no one brings down
 * whoever walks it): it is done with the signals unblocked and a point to return to if it fails. */
static sigjmp_buf rescate;
static volatile int con_rescate;
static pthread_t hilo_caido;

static void marcos_de_la_pila(void)
{
    static void *marcos[MARCOS];
    int n = backtrace(marcos, MARCOS);
    pon("marcos: ");
    pon_entero(n);
    pon("\n");
    for (int m = 0; m < n; m++) {
        pon("  ");
        pon_lugar((uintptr_t)marcos[m]);
        pon("\n");
    }
    pon("simbolos:\n");
    vuelca();
    for (int f = 0; f < FICHEROS; f++)
        if (salidas[f] >= 0) backtrace_symbols_fd(marcos, n, salidas[f]);
}

/* The exported symbol nearest to each foreign address on the stack, one line per address and in their order. */
static void simbolos_de_la_pila(void)
{
    pon("simbolos de la pila:\n");
    vuelca();
    for (int f = 0; f < FICHEROS; f++)
        if (salidas[f] >= 0) backtrace_symbols_fd(ajenas, n_ajenas, salidas[f]);
}

static void con_las_senales_abiertas(void (*que)(void), const char *si_falla)
{
    sigset_t nuestras;
    sigemptyset(&nuestras);
    for (int k = 0; k < SENALES; k++) sigaddset(&nuestras, senales[k]);
    if (sigsetjmp(rescate, 1)) {            /* it failed: it comes back with the signals blocked again */
        con_rescate = 0;
        n_linea = 0;
        pon(si_falla);
        return;
    }
    con_rescate = 1;
    pthread_sigmask(SIG_UNBLOCK, &nuestras, NULL);
    que();
    con_rescate = 0;
    pthread_sigmask(SIG_BLOCK, &nuestras, NULL);
}

/* The same crash can come back to this handler: someone who saved our address calls it or reinstalls it.
 * If it comes back on the same thread and right away, it is not written again: one line is enough. */
static int es_la_misma(void)
{
    struct timespec ahora = {0, 0};
    if (!d.caidas || !pthread_equal(pthread_self(), hilo_caido)) return 0;
    clock_gettime(CLOCK_MONOTONIC, &ahora);
    return ahora.tv_sec - d.primera.tv_sec <= 2;
}

__attribute__((noinline)) static void manejador(unsigned g, int senal, siginfo_t *info, void *contexto)
{
    int k = 0;
    while (k < SENALES - 1 && senales[k] != senal) k++;
    /* Who is calling us. If the signal has this very entry installed, it is the kernel; and only if it is installed with
     * SA_SIGINFO do info and contexto carry anything: reinstalled by the MPC without flags, what arrives in their place is whatever
     * was in the registers. If it is not installed, someone is calling us as a function. */
    struct sigaction puesto;
    siginfo_t *const info_dado = info;
    void *const contexto_dado = contexto;
    int del_nucleo = !sigaction(senal, NULL, &puesto) && generacion_de(&puesto) == (int)g;
    int fiable = del_nucleo && (puesto.sa_flags & SA_SIGINFO) != 0;
    if (!fiable) {
        info = NULL;
        contexto = NULL;
    }
    /* Only one at a time and only a few per process. If what fails is the stack walk of
     * the crash in progress, the walk is abandoned and we carry on. */
    if (__atomic_exchange_n(&d.cayendo, 1, __ATOMIC_SEQ_CST) || d.caidas >= CAIDAS_MAX) {
        if (con_rescate && pthread_equal(pthread_self(), hilo_caido)) siglongjmp(rescate, 1);
        entrega(k, g, senal, info_dado, contexto_dado, del_nucleo, fiable);
        return;
    }
    if (es_la_misma()) {
        if (d.repetidas++ < REPETIDAS_MAX)
            for (int f = 0; f < FICHEROS; f++) {
                int fd = d.ficheros[f][0] ? open(d.ficheros[f], O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644) : -1;
                if (fd < 0) continue;
                static const char otra[] = "=== otra vez: la misma caida vuelve por la cadena de manejadores ===\n";
                ssize_t r = write(fd, otra, sizeof otra - 1);
                (void)r;
                close(fd);
            }
        __atomic_store_n(&d.cayendo, 0, __ATOMIC_SEQ_CST);
        entrega(k, g, senal, info_dado, contexto_dado, del_nucleo, fiable);
        return;
    }
    hilo_caido = pthread_self();
    d.caidas++;
    clock_gettime(CLOCK_MONOTONIC, &d.primera);
    int abiertos = 0;
    for (int f = 0; f < FICHEROS; f++) {
        salidas[f] = d.ficheros[f][0] ? open(d.ficheros[f], O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644) : -1;
        abiertos += salidas[f] >= 0;
    }
    if (abiertos) {
        n_linea = 0;
        struct timespec ahora = {0, 0};
        clock_gettime(CLOCK_REALTIME, &ahora);
        pon("=== caida de " MARCA " ===\nformato: 2\nhora: ");
        pon_entero((long long)ahora.tv_sec);
        pon("\nsenal: ");
        pon_entero(senal);
        pon(" ");
        pon(senales[k] == senal ? nombres[k] : "?");
        pon(" codigo ");
        pon_entero(info ? info->si_code : 0);
        pon("\ndireccion: ");
        pon_hex(info ? (uintptr_t)info->si_addr : 0);
        pon("\n");
        uintptr_t pc = 0, sp = 0, lr = 0;
        if (contexto) registros(contexto, &pc, &sp, &lr);
        pon("pc: ");
        pon_lugar(pc);
        pon("\nlr: ");
        pon_lugar(lr);
        pon("\nsp: ");
        pon_hex(sp);
        pon("\nbiblioteca: ");
        pon_hex(d.base);
        pon(" a ");
        pon_hex(d.fin);
        pthread_t yo = pthread_self();
        pon("\nhilo: ");
        pon_entero((long long)syscall(SYS_gettid));
        pon(d.hay_audio && pthread_equal(yo, d.hilo_audio) ? " audio" : d.hay_idle && pthread_equal(yo, d.hilo_idle) ? " interfaz" : " otro");
        pon("\nen: audio ");
        pon_entero(d.en_audio);
        pon(" idle ");
        pon_entero(d.en_idle);
        pon(" host ");
        pon_entero(d.host_op);
        pon(" ");
        pon_entero(d.host_indice);
        pon(" despacho ");
        pon_entero(d.despacho);
        pon("\ndentro de la llamada al host: lecturas ");
        pon_entero(d.dentro[D_LECTURAS]);
        pon(" textos ");
        pon_entero(d.dentro[D_TEXTOS]);
        pon(" escrituras ");
        pon_entero(d.dentro[D_ESCRITURAS]);
        pon(" despachos ");
        pon_entero(d.dentro[D_DESPACHOS]);
        pon("\nbloques: ");
        pon_entero(d.bloques);
        pon(" idles: ");
        pon_entero(d.idles);
        const Estado *e = d.estado;
        if (e) {
            pon("\nestado: zoom ");
            pon_entero(e_u(&e->zoom));
            pon(" track ");
            pon_entero(e_u(&e->track));
            pon(" play ");
            pon_entero(e_u(&e->play));
            pon(" pad ");
            pon_entero(e_u(&e->seleccion));
            pon(" sync ");
            pon_entero(e_u(&e->sync));
            pon(" mono ");
            pon_entero(e_u(&e->mono));
            pon(" ocupado ");
            pon_entero(e_u(&e->ocupado));
            pon(" menu ");
            pon_entero(e_u(&e->menu_tempo));
        }
        pon("\nllegada: generacion ");
        pon_entero(g);
        pon(" nucleo ");
        pon_entero(del_nucleo);
        pon(" fiable ");
        pon_entero(fiable);
        pon("\n");
        pon_anterior(k, g);
        pon_mensaje();
        vuelca();
        pon_anillo();
        vuelca();
        /* Without a context there is no knowing where the stack of whoever crashed was: we look from here. Installed without SA_ONSTACK
         * (reinstalled by the MPC) we are on that very stack, just above. */
        rastrea(sp ? sp : (uintptr_t)__builtin_frame_address(0));
        vuelca();
        /* The stack, frame by frame, and the symbols. It is the least safe part of all: it goes after everything else. */
        con_las_senales_abiertas(marcos_de_la_pila, "marcos: no se pudieron recorrer\n");
        vuelca();
        con_las_senales_abiertas(simbolos_de_la_pila, "simbolos de la pila: no se pudieron buscar\n");
        vuelca();
        pon_mapas();
        pon("=== fin ===\n");
        vuelca();
        for (int f = 0; f < FICHEROS; f++)
            if (salidas[f] >= 0) {
                fsync(salidas[f]);
                close(salidas[f]);
            }
    }
    __atomic_store_n(&d.cayendo, 0, __ATOMIC_SEQ_CST);
    entrega(k, g, senal, info_dado, contexto_dado, del_nucleo, fiable);
}

#define ENTRADA(g) static void entrada_##g(int senal, siginfo_t *info, void *contexto) { manejador(g, senal, info, contexto); }
ENTRADA(0) ENTRADA(1) ENTRADA(2) ENTRADA(3) ENTRADA(4) ENTRADA(5) ENTRADA(6) ENTRADA(7)
#undef ENTRADA

/* Puts our handler in front of whatever is there, signal by signal. It is gone over again when the instance is created, on every
 * open and on every idle turn, because the MPC changes the handlers on its own (above). */
static void repasa(void)
{
    const uint32_t retirado = __atomic_load_n(&d.retirado, __ATOMIC_ACQUIRE);
    if (retirado) {                 /* we have just handed a signal back: it is allowed to arrive (entrega) */
        struct timespec ahora = {0, 0};
        clock_gettime(CLOCK_MONOTONIC, &ahora);
        if ((int32_t)((uint32_t)ahora.tv_sec - retirado) <= CALMA_S) return;
        __atomic_store_n(&d.retirado, 0, __ATOMIC_RELEASE);
    }
    if (__atomic_exchange_n(&d.repasando, 1, __ATOMIC_ACQUIRE)) return;
    for (int k = 0; k < SENALES; k++) {
        struct sigaction hay, mio;
        if (sigaction(senales[k], NULL, &hay)) continue;
        int g = generacion_de(&hay);
        if (g >= 0 && (hay.sa_flags & (SA_SIGINFO | SA_ONSTACK)) == (SA_SIGINFO | SA_ONSTACK)) continue;   /* ours, complete */
        if (g < 0) {
            /* Someone else's. If we have covered it before, the same entry will do: it leads to the same place. */
            const uint32_t n = d.generaciones[k];
            for (g = 0; g < (int)n; g++)
                if (d.debajo[k][g].sa_sigaction == hay.sa_sigaction && d.debajo[k][g].sa_flags == hay.sa_flags) break;
            if (g == (int)n) {
                if (n == GENERACIONES) continue;        /* no room for more: it stays as it is, uncovered */
                d.debajo[k][g] = hay;
                __atomic_store_n(&d.generaciones[k], n + 1, __ATOMIC_RELEASE);
            }
        }
        /* (Ours without its flags: someone reinstalled a copy. They are given back to it, without touching what was recorded.) */
        memset(&mio, 0, sizeof mio);
        mio.sa_sigaction = entradas[g];
        mio.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&mio.sa_mask);
        sigaction(senales[k], &mio, NULL);
    }
    __atomic_store_n(&d.repasando, 0, __ATOMIC_RELEASE);
}

/* --- installing: outside the handler, from the thread that creates or opens the instance ------------ */
static int esta_biblioteca(struct dl_phdr_info *info, size_t tam, void *dato)
{
    (void)tam;
    uintptr_t aqui = (uintptr_t)&esta_biblioteca, fin = 0;
    int dentro = 0;
    for (int k = 0; k < info->dlpi_phnum; k++) {
        if (info->dlpi_phdr[k].p_type != PT_LOAD) continue;
        uintptr_t desde = info->dlpi_addr + info->dlpi_phdr[k].p_vaddr, hasta = desde + info->dlpi_phdr[k].p_memsz;
        if (aqui >= desde && aqui < hasta) dentro = 1;
        if (hasta > fin) fin = hasta;
    }
    if (!dentro) return 0;
    d.base = info->dlpi_addr;
    d.fin = fin;
    snprintf(dato, RUTA, "%s", info->dlpi_name ? info->dlpi_name : "");
    return 1;
}

/* Records where the code of each loaded module is. */
typedef struct {
    Tramo *tabla;
    uint32_t n, vistos;
} Censo;

static int censa(struct dl_phdr_info *info, size_t tam, void *dato)
{
    (void)tam;
    Censo *c = dato;
    const char *nombre = info->dlpi_name ? info->dlpi_name : "";
    if (!nombre[0])                         /* the first one is the program, and its name does not come here */
        nombre = !c->vistos && program_invocation_short_name && program_invocation_short_name[0] ? program_invocation_short_name : "(sin_nombre)";
    c->vistos++;
    const char *barra = strrchr(nombre, '/');
    for (int k = 0; k < info->dlpi_phnum && c->n < TRAMOS; k++) {
        if (info->dlpi_phdr[k].p_type != PT_LOAD || !(info->dlpi_phdr[k].p_flags & PF_X)) continue;
        Tramo *t = &c->tabla[c->n++];
        t->base = info->dlpi_addr;
        t->desde = info->dlpi_addr + info->dlpi_phdr[k].p_vaddr;
        t->hasta = t->desde + info->dlpi_phdr[k].p_memsz;
        snprintf(t->nombre, sizeof t->nombre, "%s", barra ? barra + 1 : nombre);
        for (char *p = t->nombre; *p; p++)
            if (*p == ' ') *p = '_';        /* one word: the reader splits the line on spaces */
    }
    return 0;
}

static void censa_los_modulos(void)
{
    uint32_t otra = (__atomic_load_n(&tabla_viva, __ATOMIC_ACQUIRE) & 1) ^ 1;
    Censo c = {tramos[otra], 0, 0};
    dl_iterate_phdr(censa, &c);
    n_tramos[otra] = c.n;
    __atomic_store_n(&tabla_viva, otra, __ATOMIC_RELEASE);
}

static void aviso_de_activo(const char *carpeta, const char *biblioteca)
{
    char ruta[RUTA + 32];
    snprintf(ruta, sizeof ruta, "%s/RECUE-R-diag-activo.txt", carpeta);
    FILE *f = fopen(ruta, "w");
    if (!f) return;
    fprintf(f, MARCA "\ncargado: %lld\nbiblioteca: %s\nSi el proceso cae, la caida queda en RECUE-R-diag-caida.txt, en esta carpeta.\n",
            (long long)time(NULL), biblioteca);
    fclose(f);
}

void diag_instala(const struct Estado *estado)
{
    static int hecho;
    d.estado = estado;
    if (!hecho) {
        hecho = 1;
        char biblioteca[RUTA] = "", entera[RUTA], carpeta[RUTA];
        dl_iterate_phdr(esta_biblioteca, biblioteca);
        snprintf(entera, sizeof entera, "%s", biblioteca);
        /* The library is never unloaded: the handler and its stacks stay in place even if
         * the host closes the instrument. */
        if (biblioteca[0] == '/') (void)dlopen(biblioteca, RTLD_NOW | RTLD_NODELETE);
        /* Two places, in case one cannot be written to: our own working folder (on the
         * MPC's internal storage) and the package folder (the one that hangs from "VST2 Plugins"). */
        int n = 0;
        if (carpeta_trabajo(carpeta, sizeof carpeta, "diag")) {
            snprintf(d.ficheros[n++], RUTA, "%.990s/RECUE-R-diag-caida.txt", carpeta);
            aviso_de_activo(carpeta, biblioteca);
        }
        char *barra = strrchr(biblioteca, '/');
        if (barra && biblioteca[0] == '/') {
            *barra = 0;
            barra = strrchr(biblioteca, '/');
            if (barra && barra != biblioteca) {
                *barra = 0;
                snprintf(d.ficheros[n++], RUTA, "%.990s/RECUE-R-diag-caida.txt", biblioteca);
                aviso_de_activo(biblioteca, entera);
            }
        }
        void *marco[2];
        backtrace(marco, 2);        /* the first call loads what it needs: better not inside the handler */
        mensaje_glibc = dlsym(RTLD_DEFAULT, "__abort_msg");
    }
    censa_los_modulos();            /* on every open: the host may have loaded more libraries */
    repasa();
    pila_propia();
}
#else
typedef int diag_sin_nada;      /* a C unit cannot be left empty */
#endif
