/* The drum program of an export: one XPM and one WAV per pad that has a chop.
 *
 * Export Program leaves it in "<song> - Cues N" with the recording copied alongside. Export Track, in
 * "<song> - Track N - <tempo> BPM", with the track's pattern; Bounce uses that same kit without a
 * pattern. Everything is prepared in a hidden folder inside [ProjectData] and published by renaming,
 * never overwriting a file that was already there. Ported from RE:CUE 0.5.1: names, content and
 * messages are its own.
 */
#include "exporta_interno.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <sys/file.h>
#include <sys/syscall.h>
#include <unistd.h>
extern "C" {
#include "analisis/chop_end080.h"
}

namespace exporta {
namespace fs = std::filesystem;

/* --- how long each pad sounds in the grid -------------------------------- */
std::array<Alcance, EXP_PADS> alcances(const Secuencia &seq, uint16_t asignados, uint16_t trigger, bool mono, unsigned frecuencia)
{
    if (seq.largo <= 0 || seq.largo > INT32_MAX || !(seq.bpm > 0 && std::isfinite(seq.bpm)) || frecuencia < 8000 ||
        frecuencia > 192000 ||
        (seq.en_bucle && (seq.bucle_inicio < 0 || seq.bucle_fin > seq.largo || seq.bucle_fin <= seq.bucle_inicio)))
        throw std::invalid_argument("Invalid sequence timing");
    std::array<Alcance, EXP_PADS> resultado {};
    std::array<int64_t, EXP_PADS> siguiente;
    siguiente.fill(-1);
    auto frames = [&](int64_t pulsos) -> uint64_t {
        double valor = std::ceil(double(pulsos) * frecuencia * 60. / (seq.bpm * 960.));
        if (!(valor >= 0 && valor < static_cast<double>(INT64_MAX))) throw std::invalid_argument("Invalid event duration");
        return static_cast<uint64_t>(valor);
    };
    auto apunta_golpe = [&](const Nota &n, int64_t pulso) {
        if (n.audible && n.segura) {
            if (mono) siguiente.fill(pulso);
            else siguiente[n.pad] = pulso;
        }
    };
    int64_t anterior = -1;
    for (const auto &n : seq.notas) {
        if (n.pad >= EXP_PADS || (n.audible && !(asignados & (1u << n.pad))))
            throw std::invalid_argument("Track uses an unassigned pad");
        if (n.pulso < 0 || n.pulso < anterior || n.pulso >= seq.largo || n.largo < 0)
            throw std::invalid_argument("Invalid saved note");
        anterior = n.pulso;
    }
    auto limite = [&](int64_t pulso) {
        return std::lower_bound(seq.notas.begin(), seq.notas.end(), pulso, [](const Nota &n, int64_t t) { return n.pulso < t; });
    };
    /* From back to front: each hit sounds until the next one that cuts it off. */
    auto mide = [&](auto primero, auto ultimo) {
        while (ultimo != primero) {
            const auto &n = *--ultimo;
            if (!n.audible) continue;
            auto &salida = resultado[n.pad];
            salida.usado = true;
            uint64_t tramo = UINT64_MAX;
            if (siguiente[n.pad] >= 0) tramo = frames(siguiente[n.pad] - n.pulso);
            if (!(trigger & (1u << n.pad))) tramo = std::min(tramo, frames(n.largo) + 64);
            if (tramo == UINT64_MAX) salida.abierto = true;
            else salida.frames = std::max(salida.frames, std::max(uint64_t(1), tramo));
            apunta_golpe(n, n.pulso);
        }
    };
    if (!seq.en_bucle) mide(seq.notas.begin(), seq.notas.end());
    else {
        auto inicio = limite(seq.bucle_inicio), fin = limite(seq.bucle_fin);
        mide(fin, seq.notas.end());
        siguiente.fill(-1);
        for (auto it = fin; it != inicio;) {
            const auto &n = *--it;
            apunta_golpe(n, n.pulso + (seq.bucle_fin - seq.bucle_inicio));
        }
        mide(seq.notas.begin(), fin);
    }
    return resultado;
}

/* --- the XPM -------------------------------------------------------------- */
static std::string texto_xml(const std::string &texto)
{
    std::string salida;
    for (unsigned char c : texto) {
        switch (c) {
        case '&': salida += "&amp;"; break;
        case '<': salida += "&lt;"; break;
        case '>': salida += "&gt;"; break;
        default:
            if (c < 32) throw std::invalid_argument("Invalid program name");
            salida.push_back(char(c));
        }
    }
    return salida;
}

std::string programa_xml(const std::string &nombre, uint16_t trigger, bool mono, const Frames &frames, const std::string &prefijo)
{
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MPCVObject>\n"
                      "<Version><File_Version>2.1</File_Version></Version>\n"
                      "<Program type=\"Drum\"><ProgramName>" + texto_xml(nombre) + "</ProgramName>\n";
    xml += std::string("<Mono>") + (mono ? "True" : "False") + "</Mono><Instruments>\n";
    bool alguno = false;
    for (unsigned i = 0; i < frames.size(); ++i) {
        if (!frames[i]) continue;
        alguno = true;
        const auto pad = std::to_string(i + 1);
        xml += "<Instrument number=\"" + pad + "\"><Mono>True</Mono><Polyphony>1</Polyphony>"
               "<TriggerMode>" + ((trigger & (1u << i)) ? "0" : "2") + "</TriggerMode>"
               "<WarpEnable>False</WarpEnable><Layers><Layer number=\"1\">"
               "<Active>True</Active><Volume>1.0</Volume><Pan>0.5</Pan>"
               "<VelStart>0</VelStart><VelEnd>127</VelEnd><KeyTrack>False</KeyTrack>"
               "<SampleName>" + texto_xml(prefijo) + "A" + pad + "</SampleName><SampleFile>" + texto_xml(prefijo) + "A" + pad + ".wav</SampleFile>"
               "<SampleStart>0</SampleStart><SampleEnd>" + std::to_string(frames[i]) + "</SampleEnd>"
               "</Layer></Layers></Instrument>\n";
    }
    if (!alguno) throw std::invalid_argument("No chops to export");
    xml += "</Instruments><PadNoteMap>\n";
    for (unsigned i = 0; i < 128; ++i)
        xml += "<PadNote number=\"" + std::to_string(i + 1) + "\"><Note>" + std::to_string((i + 36) % 128) + "</Note></PadNote>\n";
    return xml + "</PadNoteMap></Program></MPCVObject>\n";
}

/* --- the sounds ----------------------------------------------------------- */
/* One WAV per pad that has a chop. Without a grid (Program), each pad sounds its chop and an open end reaches
 * as far as the next chop. With a grid (Track and Bounce), SYNC takes the sequence's tempo and an
 * open end lasts as long as the grid lets it sound. */
static Frames toca_pads(const ExportaFoto &foto, const Rejilla &rejilla, const std::function<FILE *(const std::string &)> &abre,
                        Parar parar, void *de)
{
    exige(foto.asignados, "No chops to export");
    std::array<Alcance, EXP_PADS> alcance {};
    if (rejilla.tiempos.largo)
        alcance = alcances(rejilla.tiempos, foto.asignados, foto.trigger, foto.mono, foto.voz[0].frecuencia_salida);
    std::array<float, EXP_PADS> starts {};
    for (unsigned i = 0; i < EXP_PADS; ++i) starts[i] = foto.voz[i].start;
    Frames frames {};
    for (unsigned i = 0; i < EXP_PADS; ++i) {
        if (!(foto.asignados & (1u << i))) continue;
        ExportaVoz v = foto.voz[i];
        if (foto.bpm_sync > 0 && rejilla.tiempos.bpm > 0) v.relacion = foto.bpm_sync / rejilla.tiempos.bpm;
        uint64_t limite = UINT64_MAX;
        bool abierto = foto.fin[i] == RCU_END_EOF || (foto.fin[i] == RCU_END_MANUAL && v.end == 1.f);
        if (rejilla.tiempos.notas.empty() || (abierto && (!alcance[i].usado || alcance[i].abierto))) {
            float siguiente = rcu_chop_end080(i, RCU_END_NEXT, starts.data(), 1.f, foto.asignados);
            /* Trimming this way cannot shift the position of the original envelope's release. */
            double tope = (double(siguiente) - v.start) * (v.frames - 1) * v.relacion * v.frecuencia_salida / v.frecuencia_origen;
            limite = std::max(alcance[i].frames, uint64_t(std::max(1., std::ceil(tope))));
            if (alcance[i].usado && alcance[i].abierto) {
                const double segundos = double(rejilla.tiempos.largo) * 60. / (rejilla.tiempos.bpm * 960.);
                if (segundos * v.frecuencia_salida < limite)
                    limite = std::max<uint64_t>(1, uint64_t(std::ceil(segundos * v.frecuencia_salida)));
            }
        } else if (abierto) limite = alcance[i].frames;
        auto wav = "A" + std::to_string(i + 1) + ".wav";
        std::unique_ptr<FILE, int (*)(FILE *)> f(abre(wav), fclose);
        exige(bool(f), "Cannot create pad WAV");
        exige(toca_voz(f.get(), &v, foto.pcm, limite, parar, de), "Pad audio export failed");
        struct stat st {};
        exige(!fstat(fileno(f.get()), &st) && st.st_size > 44, "Empty pad render");
        frames[i] = uint32_t((st.st_size - 44) / 8);
        exige(fclose(f.release()) == 0, "Could not finish pad WAV");
    }
    return frames;
}

/* --- files ---------------------------------------------------------------- */
void mueve_nuevo(const fs::path &de, const fs::path &a)
{
    /* renameat2 with RENAME_NOREPLACE: if the destination exists, it fails instead of overwriting it. */
    exige(syscall(SYS_renameat2, AT_FDCWD, de.c_str(), AT_FDCWD, a.c_str(), 1) == 0, "Cannot publish without replacing a file");
}

bool ficheros_iguales(const fs::path &a, const fs::path &b)
{
    if (!fs::is_regular_file(fs::symlink_status(b)) || fs::file_size(a) != fs::file_size(b)) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    std::array<char, 32768> ax, ay;
    while (x && y) {
        x.read(ax.data(), ax.size());
        y.read(ay.data(), ay.size());
        if (x.gcount() != y.gcount() || memcmp(ax.data(), ay.data(), x.gcount())) return false;
    }
    return x.eof() && y.eof() && !x.bad() && !y.bad();
}

static void escribe_texto(const fs::path &p, const std::string &texto)
{
    std::ofstream salida(p, std::ios::binary);
    salida.exceptions(std::ios::badbit | std::ios::failbit);
    salida.write(texto.data(), texto.size());
    salida.close();
}

static void al_disco(const fs::path &p)
{
    int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    exige(fd >= 0, "Cannot open export for sync");
    int r = fsync(fd);
    close(fd);
    exige(!r, "Cannot sync export");
}

namespace {
struct Descriptor {
    int fd;
    explicit Descriptor(int n) : fd(n) {}
    ~Descriptor()
    {
        if (fd >= 0) close(fd);
    }
    Descriptor(const Descriptor &) = delete;
};

bool es_fichero(int carpeta, const std::string &nombre)
{
    struct stat s {};
    if (!fstatat(carpeta, nombre.c_str(), &s, AT_SYMLINK_NOFOLLOW)) {
        exige(S_ISREG(s.st_mode), "Export target is not a file");
        return true;
    }
    exige(errno == ENOENT, "Cannot inspect export target");
    return false;
}

void escribe_todo(int fd, const void *buf, size_t n)
{
    auto p = static_cast<const char *>(buf);
    while (n) {
        ssize_t hecho = write(fd, p, n);
        if (hecho < 0 && errno == EINTR) continue;
        exige(hecho > 0, "Could not write export");
        n -= size_t(hecho);
        p += hecho;
    }
}

ssize_t lee_bloque(int fd, void *buf, size_t n)
{
    ssize_t hecho;
    do {
        hecho = read(fd, buf, n);
    } while (hecho < 0 && errno == EINTR);
    exige(hecho >= 0, "Could not read sample");
    return hecho;
}

/* The recording travels with the project: if [ProjectData] has no file with its name, a copy is
 * prepared (`.source`, in the staging folder); if it has one, it must be the same, byte for byte. */
void prepara_origen(int fd_origen, int datos, int preparacion, const std::string &nombre)
{
    Descriptor entrada(fd_origen);
    struct stat antes {}, despues {};
    exige(entrada.fd >= 0 && !fstat(entrada.fd, &antes) && S_ISREG(antes.st_mode), "Source sample unavailable");
    bool existe = es_fichero(datos, nombre);
    Descriptor destino(existe ? openat(datos, nombre.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)
                              : openat(preparacion, ".source", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    exige(destino.fd >= 0, "Cannot access source in ProjectData");
    struct stat otro {};
    exige(!fstat(destino.fd, &otro), "Cannot inspect source");
    if (existe && antes.st_dev == otro.st_dev && antes.st_ino == otro.st_ino) return;
    exige(!existe || antes.st_size == otro.st_size, "Different source with same name in ProjectData");
    std::array<char, 32768> a, b;
    for (;;) {
        ssize_t n = lee_bloque(entrada.fd, a.data(), a.size());
        if (!n) break;
        if (existe) {
            size_t cuenta = 0;
            while (cuenta < size_t(n)) {
                ssize_t k = lee_bloque(destino.fd, b.data() + cuenta, size_t(n) - cuenta);
                exige(k > 0, "ProjectData source changed");
                cuenta += size_t(k);
            }
            exige(!memcmp(a.data(), b.data(), size_t(n)), "Different source with same name in ProjectData");
        } else escribe_todo(destino.fd, a.data(), size_t(n));
    }
    exige(!fstat(entrada.fd, &despues) && antes.st_size == despues.st_size && antes.st_mtim.tv_sec == despues.st_mtim.tv_sec &&
              antes.st_mtim.tv_nsec == despues.st_mtim.tv_nsec,
          "Source changed during export");
    if (!existe) exige(!fsync(destino.fd), "Could not sync source sample");
}

/* " - 87.5 BPM": the tempo with up to three decimals and no superfluous zeros. */
std::string sufijo_tempo(double bpm)
{
    exige(std::isfinite(bpm) && bpm > 0 && bpm < 10000, "Invalid project tempo");
    const long milesimas = std::lround(bpm * 1000);
    auto texto = std::to_string(milesimas / 1000);
    if (milesimas % 1000) {
        auto fraccion = std::to_string(1000 + milesimas % 1000).substr(1);
        while (fraccion.back() == '0') fraccion.pop_back();
        texto += "." + fraccion;
    }
    return " - " + texto + " BPM";
}

/* The number of the project's next pattern: one more than the highest found in any folder. */
unsigned numero_siguiente(const fs::path &datos, const std::string &prefijo)
{
    unsigned mayor = 0;
    for (const auto &carpeta : fs::directory_iterator(datos)) {
        if (!fs::is_directory(carpeta.symlink_status()) || carpeta.path().filename().string().front() == '.') continue;
        for (const auto &f : fs::directory_iterator(carpeta)) {
            const auto hoja = f.path().filename().string();
            if (f.path().extension() != ".mpcpattern" || hoja.compare(0, prefijo.size(), prefijo)) continue;
            auto cifras = f.path().stem().string().substr(prefijo.size());
            auto corte = cifras.find(" - ");
            if (corte != cifras.npos && cifras.size() >= 4 && cifras.compare(cifras.size() - 4, 4, " BPM") == 0) cifras.resize(corte);
            if (cifras.empty() || cifras.find_first_not_of("0123456789") != cifras.npos) continue;
            exige(cifras.size() < 9, "Pattern number limit reached");
            unsigned valor = 0;
            for (char c : cifras) valor = valor * 10 + unsigned(c - '0');
            mayor = std::max(mayor, valor);
        }
    }
    return mayor + 1;
}
}

/* --- Export Program ------------------------------------------------------- */
fs::path exporta_programa(const fs::path &datos, const std::string &muestra, const ExportaFoto &foto, const Proyecto &proyecto,
                          Parar parar, void *de, const Avisos &avisos)
{
    const std::string base = fs::path(muestra).stem().string() + " - Cues";
    exige(!muestra.empty() && muestra.front() != '.' && fs::path(muestra).filename() == muestra &&
              muestra.find_first_of("\\:*?\"<>|") == muestra.npos,
          "Invalid sample name");
    fs::create_directory(datos);
    Descriptor padre(open(datos.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    exige(padre.fd >= 0 && !flock(padre.fd, LOCK_EX | LOCK_NB), "Another export is in progress");
    auto tmp = (datos / ".recue-program-XXXXXX").string();
    exige(mkdtemp(&tmp[0]), "Cannot stage program");
    struct Preparacion {
        fs::path p;
        ~Preparacion()
        {
            std::error_code e;
            if (!p.empty()) fs::remove_all(p, e);
        }
    } preparacion{tmp};
    unsigned empezados = 0, total = __builtin_popcount(foto.asignados & 65535u);
    auto frames = toca_pads(foto, {}, [&](const std::string &wav) {
        avisos.avance(90 * empezados++ / total);
        return fopen((preparacion.p / wav).c_str(), "w+bx");
    }, parar, de);
    avisos.avance(90);
    unsigned mayor = 0;
    for (const auto &entrada : fs::directory_iterator(datos)) {
        std::string nombre = entrada.path().filename().string();
        if (nombre != base) {
            if (nombre.compare(0, base.size() + 1, base + " ")) continue;
            std::string cifras = nombre.substr(base.size() + 1);
            if (cifras.empty() || cifras.find_first_not_of("0123456789") != cifras.npos) continue;
            exige(cifras.size() <= 6, "Program number limit reached");
            unsigned valor = 0;
            for (char cifra : cifras) valor = 10 * valor + unsigned(cifra - '0');
            mayor = std::max(mayor, valor);
        }
        if (!fs::is_directory(entrada.symlink_status())) continue;
        /* The same program with the same sounds is already exported: another one is not made. */
        escribe_texto(preparacion.p / "kit.tmp", programa_xml(nombre, foto.trigger, foto.mono, frames, nombre + " - "));
        if (!ficheros_iguales(preparacion.p / "kit.tmp", entrada.path() / (nombre + ".xpm"))) continue;
        bool igual = true;
        for (unsigned p = 0; p < EXP_PADS && igual; ++p) {
            if (!frames[p]) continue;
            auto wav = "A" + std::to_string(p + 1) + ".wav";
            igual = ficheros_iguales(preparacion.p / wav, entrada.path() / (nombre + " - " + wav));
        }
        if (igual) throw std::runtime_error("Identical program already exists");
    }
    exige(mayor < 999999, "Program number limit reached");
    std::string nombre = base + " " + std::to_string(mayor + 1);
    fs::remove(preparacion.p / "kit.tmp");
    escribe_texto(preparacion.p / (nombre + ".xpm"), programa_xml(nombre, foto.trigger, foto.mono, frames, nombre + " - "));
    for (unsigned p = 0; p < EXP_PADS; ++p)
        if (frames[p]) {
            auto wav = "A" + std::to_string(p + 1) + ".wav";
            fs::rename(preparacion.p / wav, preparacion.p / (nombre + " - " + wav));
        }
    Descriptor en_preparacion(open(preparacion.p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    exige(en_preparacion.fd >= 0, "Cannot open program staging");
    prepara_origen(abre_origen(foto), padre.fd, en_preparacion.fd, muestra);
    for (const auto &f : fs::directory_iterator(preparacion.p)) al_disco(f.path());
    al_disco(preparacion.p);
    exige(!parar(de) && proyecto_sin_cambios(proyecto), "Project changed. Retry export.");
    bool con_origen = fs::exists(preparacion.p / ".source");
    if (con_origen) mueve_nuevo(preparacion.p / ".source", datos / muestra);
    try {
        mueve_nuevo(preparacion.p, datos / nombre);
    } catch (...) {
        if (con_origen) mueve_nuevo(datos / muestra, preparacion.p / ".source");
        throw;
    }
    preparacion.p.clear();
    al_disco(datos);
    return datos / nombre / (nombre + ".xpm");
}

/* --- the kit of a track (Export Track and Bounce) ------------------------- */
Kit kit_de_pista(const fs::path &datos, const std::string &muestra, const ExportaFoto &foto, const Rejilla &rejilla,
                 const Proyecto &proyecto, bool con_patron, Parar parar, void *de, const Avisos *avisos)
{
    exige(!muestra.empty() && muestra.find_first_of("/\\:*?\"<>|") == muestra.npos && muestra[0] != '.', "Invalid sample name");
    if (!fs::exists(datos)) fs::create_directory(datos);
    int fd = open(datos.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    exige(fd >= 0, "Cannot open ProjectData");
    struct Cerrojo {
        int fd;
        ~Cerrojo() { close(fd); }
    } cerrojo{fd};
    exige(!flock(fd, LOCK_EX | LOCK_NB), "Another export is in progress");
    auto tmp = (datos / ".recue-render-XXXXXX").string();
    exige(mkdtemp(&tmp[0]), "Cannot stage kit");
    struct Preparacion {
        fs::path p;
        ~Preparacion()
        {
            if (!p.empty()) {
                std::error_code e;
                fs::remove_all(p, e);
            }
        }
    } preparacion{tmp};
    if (con_patron) {
        Cerrojo en_preparacion{open(preparacion.p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
        exige(en_preparacion.fd >= 0, "Cannot open export staging");
        prepara_origen(abre_origen(foto), fd, en_preparacion.fd, muestra);
    }
    unsigned empezados = 0;
    auto frames = toca_pads(foto, rejilla, [&](const std::string &wav) {
        if (avisos) avisos->avance(90 * empezados++ / __builtin_popcount(foto.asignados & 65535u));
        return fopen((preparacion.p / wav).c_str(), "w+bx");
    }, parar, de);
    std::string nombre;
    const std::string sufijo = con_patron ? sufijo_tempo(rejilla.tiempos.bpm) : "";
    fs::path carpeta;
    bool existe = false;
    /* The first free number, or that of an identical kit already there: that one is reused. */
    for (unsigned i = 1; i <= 99999; ++i) {
        nombre = fs::path(muestra).stem().string() + " - Track " + std::to_string(i);
        nombre += sufijo;
        carpeta = datos / nombre;
        const auto xpm = nombre + ".xpm";
        if (!con_patron) {
            /* Bounce also leaves the sounds loose in [ProjectData]: there can be no others with that name. */
            bool choca = false;
            for (unsigned pad = 0; pad < EXP_PADS && !choca; ++pad)
                if (frames[pad]) {
                    auto wav = "A" + std::to_string(pad + 1) + ".wav";
                    auto suelto = datos / (nombre + " - " + wav);
                    choca = fs::exists(fs::symlink_status(suelto)) && !ficheros_iguales(preparacion.p / wav, suelto);
                }
            if (choca) {
                exige(i < 99999, "Program variant limit reached");
                continue;
            }
        }
        escribe_texto(preparacion.p / "kit.tmp", programa_xml(nombre, foto.trigger, foto.mono, frames, nombre + " - "));
        existe = fs::exists(fs::symlink_status(carpeta));
        if (!existe) break;
        bool igual = fs::is_directory(fs::symlink_status(carpeta)) && ficheros_iguales(preparacion.p / "kit.tmp", carpeta / xpm);
        for (unsigned pad = 0; igual && pad < EXP_PADS; ++pad)
            if (frames[pad]) {
                auto wav = "A" + std::to_string(pad + 1) + ".wav";
                igual = ficheros_iguales(preparacion.p / wav, carpeta / (nombre + " - " + wav));
            }
        if (igual) break;
        exige(i < 99999, "Program variant limit reached");
    }
    fs::rename(preparacion.p / "kit.tmp", preparacion.p / (nombre + ".xpm"));
    std::string fichero;
    bool reemplaza = false;
    struct stat confirmado {};
    if (con_patron) {
        auto prefijo = fs::path(proyecto.ruta).stem().string() + " - ";
        fichero = prefijo + std::to_string(numero_siguiente(datos, prefijo)) + sufijo + ".mpcpattern";
        /* Saving the same sequence and the same track again targets the same numbered pattern: its marker
         * (a hidden file next to the pattern) says which sequence and which track it belongs to. A pattern with no marker
         * is recognised by its bytes. */
        std::string identidad(reinterpret_cast<const char *>(foto.identidad), sizeof(foto.identidad));
        auto pista = std::find_if(proyecto.pistas.begin(), proyecto.pistas.end(), [&](const auto &t) { return t.identidad == identidad; });
        exige(pista != proyecto.pistas.end(), "Saved track not found");
        std::string clave = std::to_string(proyecto.secuencia_actual) + "\n" + pista->nombre;
        escribe_texto(preparacion.p / "pattern-key.tmp", clave);
        escribe_texto(preparacion.p / fichero, rejilla.patron);
        if (existe && avisos) {
            for (const auto &entrada : fs::directory_iterator(carpeta)) {
                if (entrada.path().extension() != ".mpcpattern" || !fs::is_regular_file(entrada.symlink_status())) continue;
                auto marca = carpeta / ("." + entrada.path().filename().string() + ".recue");
                if (!ficheros_iguales(preparacion.p / "pattern-key.tmp", marca) &&
                    (fs::exists(fs::symlink_status(marca)) || !ficheros_iguales(preparacion.p / fichero, entrada.path())))
                    continue;
                auto viejo = fichero;
                fichero = entrada.path().filename().string();
                if (viejo != fichero) fs::rename(preparacion.p / viejo, preparacion.p / fichero);
                exige(!lstat(entrada.path().c_str(), &confirmado) && S_ISREG(confirmado.st_mode), "Pattern changed");
                reemplaza = true;
                exige(avisos->confirma(), "Export cancelled");
                break;
            }
        }
        fs::rename(preparacion.p / "pattern-key.tmp", preparacion.p / ("." + fichero + ".recue"));
    }
    exige(!parar(de) && proyecto_sin_cambios(proyecto), "Project changed. Retry export.");
    if (con_patron && fs::exists(preparacion.p / ".source")) {
        mueve_nuevo(preparacion.p / ".source", datos / muestra);
        al_disco(datos);
    }
    if (!existe) {
        for (unsigned pad = 0; pad < EXP_PADS; ++pad)
            if (frames[pad]) {
                auto wav = "A" + std::to_string(pad + 1) + ".wav";
                fs::rename(preparacion.p / wav, preparacion.p / (nombre + " - " + wav));
            }
        for (const auto &f : fs::directory_iterator(preparacion.p)) al_disco(f.path());
        al_disco(preparacion.p);
        mueve_nuevo(preparacion.p, carpeta);
        preparacion.p.clear();
        al_disco(datos);
    } else if (con_patron) {
        al_disco(preparacion.p / fichero);
        auto marca = "." + fichero + ".recue";
        al_disco(preparacion.p / marca);
        if (reemplaza) {
            struct stat ahora {};
            exige(!lstat((carpeta / fichero).c_str(), &ahora) && ahora.st_dev == confirmado.st_dev && ahora.st_ino == confirmado.st_ino &&
                      ahora.st_size == confirmado.st_size && ahora.st_ctim.tv_sec == confirmado.st_ctim.tv_sec &&
                      ahora.st_ctim.tv_nsec == confirmado.st_ctim.tv_nsec,
                  "Pattern changed. Retry export.");
        }
        /* A pattern that had no marker gets one only if the publication succeeds. */
        bool pon_marca = !ficheros_iguales(preparacion.p / marca, carpeta / marca);
        if (pon_marca) mueve_nuevo(preparacion.p / marca, carpeta / marca);
        try {
            if (reemplaza) fs::rename(preparacion.p / fichero, carpeta / fichero);
            else mueve_nuevo(preparacion.p / fichero, carpeta / fichero);
        } catch (...) {
            if (pon_marca) mueve_nuevo(carpeta / marca, preparacion.p / marca);
            throw;
        }
        al_disco(carpeta);
    }
    return {nombre, frames, con_patron ? carpeta / fichero : carpeta / (nombre + ".xpm")};
}
}
