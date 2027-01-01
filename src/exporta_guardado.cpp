/* The project SAVE, seen from inside the host.
 *
 * The host does not announce that it is saving or say where: it asks each instance for its state and writes its XPJ.
 * So, every time an instance hands out its state, for one second a watch is kept on which .xpj file
 * the process has open for writing. If only one is seen in that window, that is the project; the
 * export waits for the host to close it before reading it. Ported from RE:CUE 0.5.1.
 *
 * It is a single observation for all the instances in the library: a SAVE asks all of them for their state.
 *
 * To export without SAVE (by design, 2027-01-01) the last project seen being saved is
 * remembered, with the number of its window: the MPC asks for the state on its own, and those windows, in which no
 * project is written, do not erase it. The autosave ("_[AutoSave]") is not the project: it is not watched.
 */
#include "exporta_interno.h"
extern "C" {
#include "analisis/sha040.h"
}
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <mutex>
#include <strings.h>
#include <sys/random.h>
#include <unistd.h>

namespace {
using Reloj = std::chrono::steady_clock;
std::mutex observacion;
std::condition_variable cambiado;
Reloj::time_point plazo, proxima;
char candidato[PATH_MAX];
bool ambiguo;
unsigned long reloj;            /* counts, in order, the save windows and the restored states */
unsigned long ventana;          /* the open window, or the last one */
unsigned long visto_en;         /* that of the last save in which a project was seen being written */
unsigned long visto_cuando;     /* and the clock the last time it was seen being written */
char visto[PATH_MAX];           /* that project; empty if in that window it was not clear which */
unsigned long serie;            /* counts the marks handed out, in order */
unsigned long visto_serie;      /* the last mark handed out when that project was last seen being written */

/* What has just been seen in this window is the last save. The marks handed out in it so far may
 * be in that project; those handed out once writing has stopped cannot. */
void anota_visto()
{
    visto_en = ventana;
    visto_cuando = ++reloj;     /* not the window's number: a state restored with it already open is earlier */
    visto_serie = serie;
    if (ambiguo) visto[0] = 0;
    else strcpy(visto, candidato);
}

/* Looks at the process's open files. Returns whether any of them is a project .xpj that is being
 * written. With `anota`, what is seen counts towards the save in progress. */
bool mira_escritores(bool anota = true)
{
    DIR *carpeta = opendir("/proc/self/fd");
    if (!carpeta) {
        if (anota) {
            ambiguo = true;
            anota_visto();
        }
        return false;
    }
    bool escribiendo = false;
    unsigned vistos = 0;
    while (auto *entrada = readdir(carpeta)) {
        char *fin = entrada->d_name;
        long n = 0;
        while (*fin >= '0' && *fin <= '9' && n <= (INT_MAX - 9) / 10) n = n * 10 + (*fin++ - '0');
        if (*fin || n < 0 || n > INT_MAX || n == dirfd(carpeta)) continue;
        if (++vistos > 4096) {
            if (anota) ambiguo = true;
            break;
        }
        char ruta[PATH_MAX];
        ssize_t largo = readlinkat(dirfd(carpeta), entrada->d_name, ruta, sizeof(ruta) - 1);
        if (largo <= 4 || largo >= ssize_t(sizeof(ruta) - 1) || ruta[0] != '/') continue;
        ruta[largo] = 0;
        if (strcasecmp(ruta + largo - 4, ".xpj") || exporta::de_autoguardado(ruta)) continue;
        /* A copy of the descriptor is taken and checked to still name the file that is seen. */
        int copia = fcntl(int(n), F_DUPFD_CLOEXEC, 0);
        if (copia < 0) continue;
        int modo = fcntl(copia, F_GETFL);
        struct stat del_descriptor {}, del_nombre {};
        bool escritor = modo >= 0 && (modo & O_ACCMODE) != O_RDONLY && !fstat(copia, &del_descriptor) &&
                        S_ISREG(del_descriptor.st_mode) && !lstat(ruta, &del_nombre) &&
                        del_nombre.st_dev == del_descriptor.st_dev && del_nombre.st_ino == del_descriptor.st_ino;
        close(copia);
        if (!escritor) continue;
        escribiendo = true;
        if (!anota) continue;
        if (*candidato && strcmp(candidato, ruta)) ambiguo = true;
        else memcpy(candidato, ruta, size_t(largo) + 1);
    }
    closedir(carpeta);
    if (anota && (escribiendo || ambiguo)) anota_visto();
    return escribiendo;
}
}

extern "C" void exporta_huella(const void *datos, size_t bytes, unsigned char huella[EXP_HUELLA])
{
    sha40 sha;
    sha40_init(&sha);
    sha40_update(&sha, datos, bytes);
    sha40_final(&sha, huella);
}

extern "C" int exporta_guardando(unsigned char marca[EXP_MARCA], unsigned long *de_ventana, unsigned long *orden)
{
    memset(marca, 0, EXP_MARCA);
    *de_ventana = *orden = 0;
    if (getrandom(marca, EXP_MARCA, GRND_NONBLOCK) != EXP_MARCA) return 0;
    std::lock_guard<std::mutex> cerrojo(observacion);
    auto ahora = Reloj::now();
    if (ahora >= plazo) {       /* a new save: what was seen in the previous one no longer counts */
        candidato[0] = 0;
        ambiguo = false;
        proxima = ahora;
        ventana = ++reloj;
    }
    *de_ventana = ventana;
    *orden = ++serie;
    plazo = ahora + std::chrono::seconds(1);
    /* A look is taken with every mark, without waiting for the next turn: if the project is already being written, this
     * mark is one of those that may be in it. */
    mira_escritores();
    proxima = ahora + std::chrono::milliseconds(20);
    cambiado.notify_all();
    return 1;
}

extern "C" void exporta_observa(void)
{
    std::lock_guard<std::mutex> cerrojo(observacion);
    auto ahora = Reloj::now();
    if (ahora >= plazo || ahora < proxima) return;
    proxima = ahora + std::chrono::milliseconds(20);
    mira_escritores();
}

bool exporta::ruta_guardada(char *ruta, size_t cap)
{
    std::unique_lock<std::mutex> cerrojo(observacion);
    const auto limite = Reloj::now() + std::chrono::minutes(2);
    while (Reloj::now() < plazo) {      /* while states keep being requested, the save has not finished */
        if (plazo > limite) return false;
        const auto hasta = plazo;
        cambiado.wait_until(cerrojo, hasta);
    }
    if (ambiguo || !*candidato || strlen(candidato) >= cap) return false;
    /* Saving a large project can take longer than the window: an XPJ the host is still writing
     * is never read. */
    const auto final = Reloj::now() + std::chrono::minutes(2);
    while (mira_escritores()) {
        if (ambiguo || Reloj::now() >= final) return false;
        cambiado.wait_for(cerrojo, std::chrono::milliseconds(100));
    }
    if (ambiguo || !*candidato || strlen(candidato) >= cap) return false;
    strcpy(ruta, candidato);
    return true;
}

unsigned long exporta::tictac()
{
    std::lock_guard<std::mutex> cerrojo(observacion);
    return ++reloj;
}

void exporta::guardado_visto(unsigned long &en_ventana, unsigned long &hasta)
{
    std::lock_guard<std::mutex> cerrojo(observacion);
    en_ventana = visto_en;
    hasta = visto_serie;
}

bool exporta::guardado_sin_esperar(Visto &ultimo)
{
    std::lock_guard<std::mutex> cerrojo(observacion);
    if (Reloj::now() < plazo) return false;
    ultimo.ruta = visto;
    ultimo.cuando = visto_cuando;
    return true;
}

bool exporta::guardado_en_calma(Visto &ultimo, const std::function<bool()> &parar)
{
    std::unique_lock<std::mutex> cerrojo(observacion);
    const auto empieza = Reloj::now();
    const auto limite = empieza + std::chrono::minutes(2), paciencia = empieza + std::chrono::seconds(3);
    while (true) {
        if (parar && parar()) return false;
        const auto ahora = Reloj::now();
        if (ahora >= limite) return false;
        /* An XPJ the host is still writing is never read. This only looks: it is not a save. */
        const bool escribiendo = mira_escritores(false);
        /* While states keep being requested, the save may not have finished. But if nobody is writing and the
         * requests do not stop (the host asks for them on its own), the wait goes no longer than this: whatever is read from
         * disk is checked all the same. */
        if (!escribiendo && (ahora >= plazo || ahora >= paciencia)) break;
        const auto paso = ahora + std::chrono::milliseconds(100);
        cambiado.wait_until(cerrojo, !escribiendo && plazo < paso ? plazo : paso);
    }
    ultimo.ruta = visto;
    ultimo.cuando = visto_cuando;
    return true;
}

namespace {
/* Device, inode, size and timestamps of an open file: that is enough to tell whether it is still the same one. */
bool identidad_de(int fd, uint64_t fichero[EXP_FICHERO])
{
    memset(fichero, 0, EXP_FICHERO * sizeof *fichero);
    struct stat s {};
    if (fstat(fd, &s) || !S_ISREG(s.st_mode)) return false;
    fichero[0] = uint64_t(s.st_dev);
    fichero[1] = uint64_t(s.st_ino);
    fichero[2] = uint64_t(s.st_size);
    fichero[3] = uint64_t(s.st_mtim.tv_sec);
    fichero[4] = uint64_t(s.st_mtim.tv_nsec);
    fichero[5] = uint64_t(s.st_ctim.tv_sec);
    fichero[6] = uint64_t(s.st_ctim.tv_nsec) + 1;     /* never all zeros: that means "unknown" */
    return true;
}
}

extern "C" int exporta_fichero(const char *ruta, uint64_t fichero[EXP_FICHERO])
{
    memset(fichero, 0, EXP_FICHERO * sizeof *fichero);
    int fd = open(ruta, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    bool visto = identidad_de(fd, fichero);
    close(fd);
    return visto;
}

int exporta::abre_origen(const ExportaFoto &foto)
{
    int fd = open(foto.origen, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    uint64_t ahora[EXP_FICHERO];
    if (fd >= 0 && (!identidad_de(fd, ahora) || memcmp(ahora, foto.fichero, sizeof ahora))) {
        close(fd);
        return -1;
    }
    return fd;
}
