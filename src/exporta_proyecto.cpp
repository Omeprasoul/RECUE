/* The MPC's saved project (XPJ): which tracks belong to this instrument, which sequences there are and what
 * each track plays. Ported from RE:CUE 0.5.1; the only part specific to this version is how the instrument's
 * saved state is recognised (identidad.h and the format in guardado.c).
 *
 * An XPJ is a gzip with five header lines and a JSON that can weigh tens of megabytes. It is not
 * loaded whole: a filter keeps the identity of each track and the titles of the sequences or,
 * when exporting, the events of the chosen track.
 */
#include "exporta_json.h"
#include "zlib.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <unistd.h>
extern "C" {
#include "identidad.h"
int estado_valida(const void *trozo, size_t bytes);
const char *estado_ruta_de(const void *trozo);
const unsigned char *estado_marca_de(const void *trozo);
void estado_trabajo(const void *trozo, void *destino);
}

namespace exporta {
namespace {
using Json = nlohmann::json;
/* The 16 MIDI notes of the pad bank, from A01 to A16. */
const std::array<int, 16> banco = {24, 26, 28, 29, 31, 33, 35, 36, 38, 40, 41, 43, 45, 47, 48, 50};

bool misma_revision(const struct stat &a, const struct stat &b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
           a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

class Lectura {
    std::array<char, 32768> entrada;
    std::string buf, literal;
    bool entre_comillas = false, escapado = false;
    unsigned lineas_de_cabecera = 0;
    gzFile gzip = nullptr;
    int fd = -1;
    uint64_t expandido = 0;
    size_t cursor = 0;

public:
    struct stat revision {};
    explicit Lectura(const std::string &ruta)
    {
        fd = open(ruta.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd >= 0 && !fstat(fd, &revision) && S_ISREG(revision.st_mode)) gzip = gzdopen(fd, "rb");
        if (!gzip) {
            if (fd >= 0) close(fd);
            throw std::runtime_error("Cannot open saved XPJ");
        }
    }
    ~Lectura()
    {
        if (gzip) gzclose(gzip);
    }
    bool rellena()
    {
        int n = gzread(gzip, entrada.data(), entrada.size());
        int error = Z_OK;
        gzerror(gzip, &error);
        exige(n >= 0 && (error == Z_OK || error == Z_STREAM_END), "Damaged XPJ compression");
        expandido += unsigned(n);
        exige(expandido <= UINT64_C(1024) * 1024 * 1024, "XPJ is too large");
        /* Some projects carry a NaN, which is not JSON, in mixer fields that do not matter
         * here. Strings pass through as they are, even when straddling two gzip blocks. A non-finite
         * numeric field that is actually used is rejected further down. */
        auto vuelca_literal = [&] {
            if (literal == "NaN" || literal == "Infinity" || literal == "-Infinity") buf += "null";
            else buf += literal;
            literal.clear();
        };
        buf.clear();
        for (int i = 0; i < n; ++i) {
            char c = entrada[i];
            if (lineas_de_cabecera < 5) {
                buf.push_back(c);
                lineas_de_cabecera += (c == '\n');
                continue;
            }
            if (!entre_comillas && (c == '-' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
                literal.push_back(c);
                exige(literal.size() <= 16, "Invalid project literal");
                continue;
            }
            if (!literal.empty()) vuelca_literal();
            buf.push_back(c);
            if (entre_comillas && escapado) escapado = false;
            else if (entre_comillas && c == '\\') escapado = true;
            else if (c == '"') entre_comillas = !entre_comillas;
        }
        if (!n && !literal.empty()) vuelca_literal();
        cursor = 0;
        return !buf.empty() || (n && rellena());
    }
    int lee() { return cursor < buf.size() || rellena() ? static_cast<unsigned char>(buf[cursor++]) : EOF; }
    void termina()
    {
        struct stat despues {};
        exige(!fstat(fd, &despues) && misma_revision(revision, despues), "Project changed while reading");
        int resultado = gzclose(gzip);
        gzip = nullptr;
        exige(resultado == Z_OK, "Incomplete XPJ");
    }
};

struct Iterador {
    using iterator_category = std::input_iterator_tag;
    using value_type = char;
    using difference_type = std::ptrdiff_t;
    using pointer = const char *;
    using reference = char;
    Lectura *lectura;
    int actual;
    char operator*() const { return static_cast<char>(actual); }
    Iterador &operator++()
    {
        actual = lectura->lee();
        return *this;
    }
    bool operator!=(const Iterador &otro) const { return actual != otro.actual || (actual != EOF && lectura != otro.lectura); }
    bool operator==(const Iterador &otro) const { return !(*this != otro); }
};

/* When looking at the project, only the identity of each instrument and the titles of the sequences; when
 * exporting, the events of the chosen track. The resources of the other programs never make it
 * into memory. */
enum class Parte { nada, raiz, datos, pistas, pista, programa, plugin, instancia, descripcion,
                   secuencias, par, secuencia, mapas, grupo, entrada, clip, todo };
struct Nodo {
    Parte parte;
    Json valor;
    std::string clave;
    bool lista;
};
struct Filtro : nlohmann::json_sax<Json> {
    std::vector<Nodo> pila;
    Json resultado;
    const std::string *pista;
    int secuencia;
    Filtro(const std::string *nombre, int clave) : pista(nombre), secuencia(clave) {}
    Parte hijo() const
    {
        if (pila.empty()) return Parte::raiz;
        const auto &n = pila.back();
        const auto &k = n.clave;
        switch (n.parte) {
        case Parte::raiz:
            if (k == "data") return Parte::datos;
            break;
        case Parte::datos:
            if (k == "currentSequence" && !pista) return Parte::todo;
            if (k == "tracks" && !pista) return Parte::pistas;
            if (k == "sequences") return Parte::secuencias;
            if (k == "masterTempo" || k == "masterTempoEnabled") return Parte::todo;
            break;
        case Parte::pistas: return Parte::pista;
        case Parte::pista:
            if (k == "name" || k == "transposition") return Parte::todo;
            if (k == "program") return Parte::programa;
            break;
        case Parte::programa:
            if (k == "plugin") return Parte::plugin;
            if (k == "transpose") return Parte::todo;
            break;
        case Parte::plugin:
            if (k == "plugin") return Parte::instancia;
            break;
        case Parte::instancia:
            if (k == "description") return Parte::descripcion;
            if (k == "state") return Parte::todo;
            break;
        case Parte::descripcion:
            if (k == "uid") return Parte::todo;
            break;
        case Parte::secuencias: return Parte::par;
        case Parte::par:
            if (k == "key") return Parte::todo;
            if (k == "value" && (!pista || !n.valor.contains("key") || n.valor["key"] == secuencia)) return Parte::secuencia;
            break;
        case Parte::secuencia:
            if (k == "name") return Parte::todo;
            if (pista) {
                if (k == "trackClipMaps") return Parte::mapas;
                if (k == "bpm" || k == "lengthPulses" || k == "loop" || k == "loopStartPulses" || k == "loopEndPulses" ||
                    k == "transposition" || k == "timeSignatureTrack" || k == "seqEventList")
                    return Parte::todo;
            }
            break;
        case Parte::mapas: return Parte::grupo;
        case Parte::grupo: return Parte::entrada;
        case Parte::entrada:
            if (k == "key") return Parte::todo;
            if (k == "value" && (!n.valor.contains("key") || n.valor["key"] == *pista)) return Parte::clip;
            break;
        case Parte::clip:
            if (k == "eventList" || k == "startPulses" || k == "endPulses" || k == "loop" || k == "loopStartPulses" ||
                k == "loopEndPulses")
                return Parte::todo;
            break;
        case Parte::todo: return Parte::todo;
        case Parte::nada: break;
        }
        return Parte::nada;
    }
    void pon(Json valor)
    {
        if (pila.empty()) resultado = std::move(valor);
        else if (pila.back().lista) pila.back().valor.push_back(std::move(valor));
        else pila.back().valor[pila.back().clave] = std::move(valor);
    }
    template <class T> bool escalar(const T &v)
    {
        if (hijo() != Parte::nada) pon(v);
        return true;
    }
    bool null() override { return escalar(nullptr); }
    bool boolean(bool v) override { return escalar(v); }
    bool number_integer(number_integer_t v) override { return escalar(v); }
    bool number_unsigned(number_unsigned_t v) override { return escalar(v); }
    bool number_float(number_float_t v, const string_t &) override { return escalar(v); }
    bool string(string_t &v) override { return escalar(v); }
    bool binary(binary_t &) override { return false; }
    bool key(string_t &k) override
    {
        if (pila.back().parte != Parte::nada) pila.back().clave = k;
        return true;
    }
    bool abre(bool lista)
    {
        exige(pila.size() < 128, "Unsupported XPJ nesting");
        Parte parte = hijo();
        Json v;
        if (parte != Parte::nada) v = lista ? Json::array() : Json::object();
        pila.push_back({parte, std::move(v), {}, lista});
        return true;
    }
    bool cierra()
    {
        auto n = std::move(pila.back());
        pila.pop_back();
        if (n.parte == Parte::nada) return true;
        if (n.parte == Parte::entrada && n.valor.at("key") != *pista) return true;
        if (n.parte == Parte::par && pista && n.valor.at("key") != secuencia) return true;
        if (n.parte == Parte::pista && !n.valor.contains("program")) return true;
        pon(std::move(n.valor));
        return true;
    }
    bool start_object(size_t) override { return abre(false); }
    bool end_object() override { return cierra(); }
    bool start_array(size_t) override { return abre(true); }
    bool end_array() override { return cierra(); }
    bool parse_error(size_t en, const std::string &, const Json::exception &error) override
    {
        throw std::runtime_error("XPJ JSON at byte " + std::to_string(en) + ": " + error.what());
    }
};

Json datos_del_proyecto(Lectura &origen, const std::string *pista = nullptr, int secuencia = -1)
{
    std::array<std::string, 5> cabecera;
    for (auto &linea : cabecera) {
        int c;
        while ((c = origen.lee()) != '\n') {
            exige(c != EOF && linea.size() < 159, "Invalid XPJ header");
            linea.push_back(static_cast<char>(c));
        }
        if (!linea.empty() && linea.back() == '\r') linea.pop_back();
    }
    exige(cabecera[0] == "ACVS" && cabecera[2] == "SerialisableProjectData" && cabecera[3] == "json", "Unsupported XPJ");
    Filtro f(pista, secuencia);
    exige(Json::sax_parse(Iterador{&origen, origen.lee()}, Iterador{nullptr, EOF}, &f), "Invalid project JSON");
    origen.termina();
    return std::move(f.resultado.at("data"));
}

/* The state of an instance as the MPC saves it: the VST "CcnK"/"FBCh" bank with the plugin's own
 * state inside, written as text (length, a dot and the bytes six bits at a time). Returns the
 * path of its recording and leaves in `identidad` the fingerprint of the state, in `marca` the mark of its save and in
 * `trabajo` its work (estado_trabajo). */
std::string grabacion_de(const std::string &codificado, std::string &identidad, std::string &marca, std::string &trabajo)
{
    const std::string alfabeto = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+";
    size_t punto = codificado.find('.');
    exige(punto != codificado.npos && punto > 0 && punto < 6, "Invalid saved instrument state");
    for (size_t i = 0; i < punto; ++i) exige(codificado[i] >= '0' && codificado[i] <= '9', "Invalid state length");
    size_t bytes = std::stoul(codificado.substr(0, punto));
    exige(bytes > 160 && bytes <= 8192 && codificado.size() - punto - 1 == (bytes * 8 + 5) / 6, "Incomplete instrument state");
    std::vector<unsigned char> datos;
    unsigned bits = 0, hay = 0;
    for (size_t i = punto + 1; i < codificado.size(); ++i) {
        size_t cifra = alfabeto.find(codificado[i]);
        exige(cifra < 64, "Invalid instrument state");
        bits |= unsigned(cifra) << hay;
        hay += 6;
        if (hay >= 8) {
            datos.push_back(bits & 255);
            bits >>= 8;
            hay -= 8;
        }
    }
    exige(datos.size() == bytes && !memcmp(datos.data(), "CcnK", 4) && !memcmp(datos.data() + 8, "FBCh", 4) &&
              !memcmp(datos.data() + 16, RECUE_UID_TEXTO, 4),
          "Unrecognised instrument state");
    unsigned trozo = 0;
    for (int i = 156; i < 160; ++i) trozo = (trozo << 8) | datos[i];
    exige(trozo == bytes - 160, "Wrong instrument chunk size");
    exige(estado_valida(datos.data() + 160, trozo), "Unrecognised instrument state");
    unsigned char huella[EXP_HUELLA];
    exporta_huella(datos.data() + 160, trozo, huella);
    identidad.assign(reinterpret_cast<const char *>(huella), sizeof(huella));
    marca.assign(reinterpret_cast<const char *>(estado_marca_de(datos.data() + 160)), EXP_MARCA);
    trabajo.resize(trozo);
    estado_trabajo(datos.data() + 160, &trabajo[0]);
    return std::string(estado_ruta_de(datos.data() + 160));
}
}

Proyecto lee_proyecto(const std::string &ruta)
{
    Lectura origen(ruta);
    auto datos = datos_del_proyecto(origen);
    Proyecto salida{ruta, origen.revision, {}, {}};
    salida.secuencia_actual = datos.value("currentSequence", -1);
    for (auto &t : datos.at("tracks")) {
        const auto &p = t.at("program");
        if (!p.contains("plugin") || !p["plugin"].contains("plugin")) continue;
        const auto &inst = p["plugin"]["plugin"];
        if (!inst.contains("description") || inst["description"].value("uid", 0u) != unsigned(RECUE_UID)) continue;
        auto nombre = t.at("name").get<std::string>();
        auto cuenta = std::count_if(datos["tracks"].begin(), datos["tracks"].end(),
                                    [&](const auto &v) { return v.at("name") == nombre; });
        exige(cuenta == 1, "Duplicate RE:CUE track name");
        std::string identidad, marca, trabajo;
        auto grabacion = grabacion_de(inst.at("state"), identidad, marca, trabajo);
        salida.pistas.push_back({nombre, std::move(grabacion), t.value("transposition", 0) + p.value("transpose", 0), std::move(identidad),
                                 std::move(marca), std::move(trabajo)});
    }
    for (auto &s : datos.at("sequences")) salida.secuencias.push_back({s.at("key"), s.at("value").at("name")});
    return salida;
}

bool proyecto_sin_cambios(const Proyecto &proyecto)
{
    struct stat ahora {};
    return !lstat(proyecto.ruta.c_str(), &ahora) && S_ISREG(ahora.st_mode) && misma_revision(ahora, proyecto.revision);
}

Rejilla rejilla_de_secuencia(const Json &seq, double bpm, const Pista &t)
{
    const auto largo = seq.at("lengthPulses").get<int64_t>();
    Rejilla resultado{{largo, seq.at("loopStartPulses"), seq.at("loopEndPulses"), seq.at("loop"), bpm, {}}, {}};
    int transposicion = seq.value("transposition", 0) + t.transposicion;
    exige(seq.at("seqEventList").at("events").empty(), "Sequence tempo or control events need review");
    Json patron = {{"version", 2}, {"length", largo}, {"events", Json::array()}};
    bool hallado = false;
    for (const auto &grupo : seq.at("trackClipMaps"))
        for (const auto &entrada : grupo) {
            if (entrada.at("key") != t.nombre) continue;
            const auto &clip = entrada.at("value");
            const auto &eventos = clip.at("eventList");
            if (eventos.at("events").empty()) continue;
            exige(!hallado, "Multiple clips on this track");
            hallado = true;
            exige(clip.at("startPulses") == 0 && clip.at("endPulses") == largo &&
                      (!clip.value("loop", false) || (clip.at("loopStartPulses") == 0 && clip.at("loopEndPulses") == largo)),
                  "Independent clip loop needs review");
            patron = eventos;
            patron["length"] = largo;
            patron["events"] = Json::array();
            for (auto evento : eventos.at("events")) {
                /* By design (2027-01-01), overriding the RE:CUE 0.5.1 behaviour: the pattern takes the
                 * clip's notes and ignores any other event. 0.5.1 only skips automation (type 1) and
                 * on anything else aborts with "Unsupported event on selected track". */
                if (evento.at("type") != 3) continue;       /* only notes go into the pattern */
                auto &nota = evento.at("note");
                for (const auto &campo : nota) exige(!campo.is_null(), "Invalid numeric note field");
                int tono = nota.at("note").get<int>() + transposicion;
                auto it = std::find(banco.begin(), banco.end(), tono);
                exige(it != banco.end(), "Track uses an unmapped RE:CUE note");
                unsigned pad = unsigned(it - banco.begin());
                const auto probabilidad = nota.value("probability", 100);
                resultado.tiempos.notas.push_back({evento.at("time"), nota.at("length"), pad,
                                                   !evento.value("muted", false) && probabilidad == 100,
                                                   !evento.value("muted", false) && probabilidad > 0});
                nota["note"] = 36 + pad;
                patron["events"].push_back(std::move(evento));
            }
            std::stable_sort(resultado.tiempos.notas.begin(), resultado.tiempos.notas.end(),
                             [](const auto &a, const auto &b) { return a.pulso < b.pulso; });
        }
    resultado.patron = Json{{"pattern", std::move(patron)}}.dump();
    return resultado;
}

Rejilla lee_rejilla(const Proyecto &proyecto, size_t secuencia, size_t pista)
{
    const auto &t = proyecto.pistas.at(pista);
    const auto &s = proyecto.secuencias.at(secuencia);
    Lectura origen(proyecto.ruta);
    exige(misma_revision(origen.revision, proyecto.revision), "XPJ changed. Open it again.");
    auto datos = datos_del_proyecto(origen, &t.nombre, s.clave);
    exige(datos.at("sequences").size() == 1, "Ambiguous sequence in XPJ");
    const auto &seq = datos["sequences"][0].at("value");
    double bpm = datos.value("masterTempoEnabled", false) ? datos.at("masterTempo") : seq.at("bpm");
    return rejilla_de_secuencia(seq, bpm, t);
}
}
