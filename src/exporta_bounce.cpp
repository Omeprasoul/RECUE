/* Bounce: a copy of the project, next to the original, in which each track of this instrument is
 * an MPC drum track with its sounds already played.
 *
 * The project is copied whole ("<project> - Bounce.xpj" and its [ProjectData]) and only the
 * instrument's tracks are touched: their program becomes a Drum with one sound per pad and their notes go from
 * those of the pad bank to those of the program (36 + pad). If a track needs different sounds in
 * two sequences (another tempo with SYNC, other endings), it is split off into another track. Everything else in the
 * project comes out as it went in. Ported from RE:CUE 0.5.1.
 */
#include "exporta_json.h"
#include "zlib.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <strings.h>
#include <sys/file.h>
#include <unistd.h>
extern "C" {
#include "identidad.h"
}

namespace exporta {
namespace {
namespace fs = std::filesystem;
/* The MPC reads the XPJ's value0, value1... collections by position: the order of the keys is preserved. */
using J = nlohmann::ordered_json;
#include "exporta_bateria.inc"

/* A track mute recorded in the clip as automation: it is what the MPC leaves, step by step, when it
 * converts a song into a sequence. Read from a project saved by MPC OS 3.11 (2027-01-01): a type 2
 * event with `automation` {parameter 256, note 257} and value 1 with the track muted, 0 unmuted; the
 * values match, step by step, the per-sequence mute of each source clip. Its type 1 companion
 * {parameter 256, note 256}, always 0 in that project, is not identified and is not copied. */
bool mute_de_pista(const J &evento)
{
    if (!evento.contains("automation") || evento.value("type", 0) != 2) return false;
    const auto &a = evento.at("automation");
    return a.is_object() && a.value("parameter", -1) == 256 && a.value("note", -1) == 257;
}

J bateria_de_partida()
{
    std::string texto(bateria_bytes, '\0');
    z_stream z {};
    z.next_in = const_cast<Bytef *>(bateria_comprimida);
    z.avail_in = sizeof(bateria_comprimida);
    z.next_out = reinterpret_cast<Bytef *>(&texto[0]);
    z.avail_out = texto.size();
    exige(inflateInit(&z) == Z_OK, "Cannot open Drum defaults");
    int r = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    exige(r == Z_STREAM_END && z.total_out == texto.size(), "Invalid Drum defaults");
    return J::parse(texto);
}

struct Documento {
    J doc;
    std::string cabecera;
    explicit Documento(const std::string &ruta)
    {
        gzFile entrada = gzopen(ruta.c_str(), "rb");
        exige(entrada, "Cannot read source XPJ");
        struct Entrada {
            gzFile f;
            ~Entrada()
            {
                if (f) gzclose(f);
            }
        } lector{entrada};
        std::string bytes;
        std::array<char, 32768> buf;
        int n;
        while ((n = gzread(entrada, buf.data(), buf.size())) > 0) {
            exige(bytes.size() + size_t(n) <= 64 * 1024 * 1024, "Project exceeds Bounce memory budget");
            bytes.append(buf.data(), n);
        }
        exige(n == 0 && gzeof(entrada), "Incomplete saved XPJ");
        lector.f = nullptr;
        exige(gzclose(entrada) == Z_OK, "Incomplete saved XPJ");
        size_t pos = 0;
        for (int i = 0; i < 5; ++i) {
            auto nl = bytes.find('\n', pos);
            exige(nl != bytes.npos && nl - pos < 160, "Invalid XPJ header");
            pos = nl + 1;
        }
        cabecera = bytes.substr(0, pos);
        doc = J::parse(bytes.begin() + pos, bytes.end());
    }
};

/* The new XPJ is written as a gzip of stored blocks (RFC 1951), uncompressed: there is no need to
 * carry a compressor in the instrument, and the MPC reads it just the same. */
class SalidaGzip : public std::streambuf {
    std::ofstream salida;
    std::array<char, 32768> buf;
    uint32_t crc = 0, total = 0;
    void poco(unsigned n, unsigned bytes)
    {
        for (unsigned i = 0; i < bytes; ++i) salida.put(char(n >> (8 * i)));
    }
    void bloque(bool ultimo)
    {
        unsigned n = unsigned(pptr() - pbase());
        salida.put(ultimo ? 1 : 0);
        poco(n, 2);
        poco(n ^ 65535u, 2);
        salida.write(buf.data(), n);
        crc = crc32(crc, reinterpret_cast<Bytef *>(buf.data()), n);
        total += n;
        setp(buf.data(), buf.data() + buf.size());
    }
    int_type overflow(int_type c) override
    {
        bloque(false);
        if (c != traits_type::eof()) sputc(char(c));
        return traits_type::not_eof(c);
    }

public:
    explicit SalidaGzip(const fs::path &p) : salida(p, std::ios::binary)
    {
        salida.exceptions(std::ios::failbit | std::ios::badbit);
        const unsigned char cabecera[] = {31, 139, 8, 0, 0, 0, 0, 0, 0, 3};
        salida.write(reinterpret_cast<const char *>(cabecera), sizeof(cabecera));
        setp(buf.data(), buf.data() + buf.size());
    }
    void termina()
    {
        bloque(true);
        poco(crc, 4);
        poco(total, 4);
        salida.close();
    }
};

void copia_datos(const fs::path &de, const fs::path &a, Parar parar, void *estado)
{
    if (!fs::exists(de)) return;
    int padre = open(de.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    exige(padre >= 0, "Invalid ProjectData");
    struct Cerrojo {
        int fd;
        ~Cerrojo() { close(fd); }
    } cerrojo{padre};
    exige(!flock(padre, LOCK_SH | LOCK_NB), "Another export is changing ProjectData");
    for (const auto &entrada : fs::recursive_directory_iterator(de)) {
        exige(!parar(estado), "Bounce cancelled");
        auto destino = a / entrada.path().lexically_relative(de);
        auto tipo = entrada.symlink_status();
        if (fs::is_directory(tipo)) fs::create_directory(destino);
        else {
            exige(fs::is_regular_file(tipo), "Unsupported file in ProjectData");
            auto fecha = entrada.last_write_time();
            auto bytes = entrada.file_size();
            fs::copy_file(entrada.path(), destino);
            exige(fecha == entrada.last_write_time() && bytes == entrada.file_size(), "ProjectData changed during Bounce");
        }
    }
}

/* The track's program becomes an MPC Drum: the default cells and, in those of the pads
 * that have a chop, their sound. Each sound also goes into the project's sample list. */
void kit_nativo(J &pg, const J &partida, const Kit &kit, const ExportaFoto &foto, J &muestras, const fs::path &datos)
{
    pg.erase("plugin");
    pg["type"] = 0;
    pg["name"] = kit.nombre;
    pg["transpose"] = 0;
    for (const auto *k : {"programPads", "padNoteMap", "drum"}) pg[k] = partida.at(k);
    pg["samples"] = J::array();
    auto &dr = pg["drum"];
    dr["monophonic"] = bool(foto.mono);
    dr["poliphony"] = foto.mono ? 1 : 16;
    auto &lista = dr["instruments"] = J::array();
    for (unsigned i = 0; i < 128; ++i) {
        bool asignado = i < 16 && kit.frames[i] > 0;
        unsigned celda = i < 16 && !asignado ? 16 : i;
        lista.push_back(partida.at("instruments").at(partida.at("indices").at(celda).get<unsigned>()));
        auto &inst = lista.back();
        const auto &semillas = partida.at("seeds").at(i);
        inst["randomPlaySeed"] = semillas.at(0);
        for (size_t capa = 0; capa < inst.at("layersv").size(); ++capa)
            inst["layersv"][capa]["sliceIncrementRngSeed"] = semillas.at(capa + 1);
        if (!asignado) continue;
        auto nombre = kit.nombre + " - A" + std::to_string(i + 1), fichero = nombre + ".wav";
        inst["triggerMode"] = (foto.trigger & (1u << i)) ? 0 : 2;
        auto &capa = inst["layersv"][0];
        capa["sampleFile"] = fichero;
        capa["sampleName"] = nombre;
        capa["sampleEnd"] = kit.frames[i];
        capa["sliceInfo"]["End"] = kit.frames[i] - 1;
        J muestra = {{"version", 1}, {"name", nombre}, {"path", fichero}, {"loadImpl", 0},
                     {"metadata", {{"tempo", 0.0}, {"rootNote", 60}, {"tune", 0.0}, {"key", ""}}}};
        auto misma = std::find_if(muestras.begin(), muestras.end(), [&](const J &s) {
            return !strcasecmp(s.at("name").get_ref<const std::string &>().c_str(), nombre.c_str());
        });
        if (misma == muestras.end()) {
            if (fs::exists(fs::symlink_status(datos / fichero)))
                exige(ficheros_iguales(datos / kit.nombre / fichero, datos / fichero), "Sample pool file already used");
            else fs::copy_file(datos / kit.nombre / fichero, datos / fichero);
            muestras.push_back(muestra);
        } else {
            exige(misma->at("path") == fichero && misma->at("name") == nombre && ficheros_iguales(datos / kit.nombre / fichero, datos / fichero),
                  "Sample pool name already used");
            muestra = *misma;
        }
        pg["samples"].push_back(std::move(muestra));
    }
}

void al_disco(const fs::path &p)
{
    int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    exige(fd >= 0, "Cannot open bounced file");
    int r = fsync(fd);
    close(fd);
    exige(!r, "Cannot sync bounced file");
}
}

fs::path bounce(const Proyecto &proyecto, const std::vector<ExportaFoto> &fotos, Parar parar, void *estado,
                const std::function<void(const char *)> &avance)
{
    exige(!proyecto.secuencias.empty(), "No materialised sequences");
    fs::path origen = proyecto.ruta, padre = origen.parent_path();
    fs::path datos_origen = padre / (origen.stem().string() + "_[ProjectData]");
    auto temporal = (padre / ".recue-bounce-XXXXXX").string();
    exige(mkdtemp(&temporal[0]), "Cannot stage Bounce");
    struct Limpieza {
        fs::path p;
        ~Limpieza()
        {
            std::error_code e;
            fs::remove_all(p, e);
        }
    } preparacion{temporal};
    auto datos = preparacion.p / "data";
    fs::create_directory(datos);
    avance("Processing... 0%");
    copia_datos(datos_origen, datos, parar, estado);
    avance("Processing... 10%");
    Documento documento(proyecto.ruta);
    auto &d = documento.doc.at("data");
    /* Every project sample with a relative path has to be in the copied [ProjectData]. */
    for (const auto &s : d.at("samples")) {
        fs::path recurso = s.at("path").get<std::string>();
        exige(!recurso.empty() && fs::is_regular_file(recurso.is_absolute() ? recurso : datos / recurso), "Missing project sample");
    }
    auto partida = bateria_de_partida();
    auto &pistas = d.at("tracks");
    for (size_t t = 0; t < proyecto.pistas.size(); ++t) {
        const auto &titulo = proyecto.pistas[t];
        const auto &foto = fotos.at(t);
        const auto original = std::find_if(pistas.begin(), pistas.end(), [&](const J &v) { return v.at("name") == titulo.nombre; });
        exige(original != pistas.end(), "Missing RE:CUE track");
        auto indice = original - pistas.begin();
        J fuente = *original;
        exige(fuente.at("arrangementClipMap").empty() && fuente.at("sharedClipMap").empty(), "Arrangement or shared clips need review");
        std::map<std::string, std::string> rutas;      /* for each kit, the track that plays it */
        for (size_t seq = 0; seq < proyecto.secuencias.size(); ++seq) {
            exige(!parar(estado), "Bounce cancelled");
            auto &secuencia = d.at("sequences").at(seq).at("value");
            double bpm = d.value("masterTempoEnabled", false) ? d.at("masterTempo") : secuencia.at("bpm");
            auto rejilla = rejilla_de_secuencia(secuencia, bpm, titulo);
            auto texto = "Processing... " +
                         std::to_string(10 + 80 * (t * proyecto.secuencias.size() + seq) / (fotos.size() * proyecto.secuencias.size())) + "%";
            avance(texto.c_str());
            auto kit = kit_de_pista(datos, fs::path(titulo.origen).filename().string(), foto, rejilla, proyecto, false, parar, estado);
            auto &ruta = rutas[kit.nombre];
            if (ruta.empty()) {
                bool primera = rutas.size() == 1;
                ruta = titulo.nombre;
                if (!primera) {
                    for (unsigned sufijo = 2;; ++sufijo) {
                        ruta = titulo.nombre + " - " + std::to_string(sufijo);
                        if (std::none_of(pistas.begin(), pistas.end(), [&](const J &v) { return v.at("name") == ruta; })) break;
                    }
                }
                auto bateria = fuente;
                bateria["name"] = ruta;
                bateria["transposition"] = 0;
                if (!primera) bateria["recordArm"] = false;
                kit_nativo(bateria["program"], partida, kit, foto, d.at("samples"), datos);
                if (primera) pistas[indice] = std::move(bateria);
                else pistas.push_back(std::move(bateria));
            }
            auto patron = J::parse(rejilla.patron).at("pattern").at("events");
            for (auto &grupo : secuencia.at("trackClipMaps"))
                for (auto &entrada : grupo) {
                    if (entrada.at("key") != titulo.nombre) continue;
                    entrada["key"] = ruta;
                    auto &clip = entrada["value"];
                    if (clip.value("name", "") == titulo.nombre) clip["name"] = ruta;
                    /* By design (2027-01-01), overriding the RE:CUE 0.5.1 behaviour: recording pads into the
                     * sequence and running Bounce always works. The converted track keeps the clip's notes
                     * and the recorded track mutes (mute_de_pista); any other event (pad
                     * pressure, which the MPC records as automation, that of a plugin knob, or whatever there is) is ignored
                     * and does not reach the drum track. 0.5.1 aborts here with "Plugin automation needs review".
                     * The clip of each sequence goes whole to the part of the track that plays it, with its mutes. */
                    auto &eventos = clip.at("eventList").at("events");
                    J notas = J::array();
                    size_t n = 0;
                    for (auto &evento : eventos) {
                        if (mute_de_pista(evento)) {
                            notas.push_back(std::move(evento));
                            continue;
                        }
                        if (evento.at("type") != 3) continue;       /* of the rest, only the notes */
                        int tono = patron.at(n++).at("note").at("note").get<int>() - secuencia.value("transposition", 0);
                        exige(tono >= 0 && tono <= 127, "Native note outside MIDI range");
                        evento["note"]["note"] = tono;
                        notas.push_back(std::move(evento));
                    }
                    eventos = std::move(notas);
                }
        }
    }
    avance("Processing... 90%");
    for (const auto &pista : pistas) {
        const auto &pg = pista.at("program");
        if (pg.contains("plugin") && pg.at("plugin").contains("plugin")) {
            const auto &instancia = pg.at("plugin").at("plugin");
            exige(!instancia.contains("description") || instancia.at("description").value("uid", 0u) != unsigned(RECUE_UID),
                  "Bounced project still contains RE:CUE");
        }
    }
    partida = J();
    auto xpj = preparacion.p / "project.xpj";
    SalidaGzip gzip(xpj);
    std::ostream salida(&gzip);
    salida.exceptions(std::ios::badbit | std::ios::failbit);
    salida << documento.cabecera << documento.doc;
    gzip.termina();
    documento.doc = J();
    avance("Processing... 95%");
    gzFile repaso = gzopen(xpj.c_str(), "rb");
    exige(repaso, "Cannot verify bounced XPJ");
    std::array<char, 32768> buf;
    int bytes;
    do {
        bytes = gzread(repaso, buf.data(), buf.size());
    } while (bytes > 0 && !parar(estado));
    bool completo = bytes == 0 && gzeof(repaso);
    exige(gzclose(repaso) == Z_OK && completo, "Incomplete bounced XPJ");
    for (const auto &entrada : fs::recursive_directory_iterator(datos)) al_disco(entrada.path());
    al_disco(datos);
    al_disco(xpj);
    exige(!parar(estado) && proyecto_sin_cambios(proyecto), "Source project changed");
    for (unsigned i = 1; i < 10000; ++i) {
        auto nombre = origen.stem().string() + " - Bounce" + (i == 1 ? "" : " " + std::to_string(i));
        auto destino = padre / (nombre + ".xpj"), recursos = padre / (nombre + "_[ProjectData]");
        if (fs::exists(fs::symlink_status(destino)) || fs::exists(fs::symlink_status(recursos))) continue;
        mueve_nuevo(datos, recursos);
        try {
            al_disco(padre);
            mueve_nuevo(xpj, destino);
        } catch (...) {
            mueve_nuevo(recursos, datos);
            throw;
        }
        al_disco(padre);
        return destino;
    }
    throw std::runtime_error("Bounce name limit reached");
}
}
