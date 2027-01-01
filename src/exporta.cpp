/* The export session of one instance and the job that waits for SAVE.
 *
 * Export Program works on the spot, with the snapshot it is given. Export Track and Bounce need the
 * saved project with the grid as it is now, so they leave a pending job and ask
 * the musician to save: in that save each instance leaves its snapshot, and the worker goes on once
 * the XPJ is closed. The job is a single one for all the instances in the library, and Bounce
 * gathers the snapshots of all the instrument's tracks. Ported from RE:CUE 0.5.1: the messages and the
 * order of the checks are its own.
 *
 * Export without SAVE (by design, 2027-01-01, overriding the 0.5.1 behaviour). SAVE is only
 * requested for a project that was never saved or if something in RE:CUE changed since the save:
 *  - Each session remembers the marks its instance handed out with its state, and with which work it gave each one.
 *    The MPC asks for the state on its own, so the last one is not enough: it is the last 64, and the one
 *    from the restored state and those of the last save in which the project was seen being written stay pinned.
 *  - On the press, the last saved project is read from disk. A track belongs to an instance if it carries
 *    one of its marks and no other live instance's.
 *  - Program exports what sounds now as long as it knows its track. Track and Bounce export what was saved,
 *    so in addition the work of every instance involved has to be, byte for byte, that of its track;
 *    unsaved notes cannot be seen, which is why Track asks with the name of the saved sequence and
 *    both say so in the progress text ("Exporting last SAVE"). Bounce needs all of them: every track with its
 *    instance and no instance without a track.
 *  - On any doubt SAVE is requested, as always: the wrong track is never exported.
 */
#include "exporta_interno.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <strings.h>
#include <thread>

namespace {
using namespace exporta;

std::string hoja(const std::string &ruta) { return ruta.substr(ruta.find_last_of('/') + 1); }

const std::string PROCESANDO = "Processing...", DEL_GUARDADO = "Exporting last SAVE";
const char *const PIDE_TRACK = "SAVE to export this grid. OK cancels.";
const char *const PIDE_BOUNCE = "SAVE project to bounce. OK cancels.";

/* --- the path of what was exported, in the dialog ---------------------------
 * By design (2027-01-01), overriding the 0.5.1 behaviour (there, pages of 40 characters): when
 * an export finishes, the message shows the whole path, or as much as fits in the dialog's space.
 * With the skin's font two lines fit, and each text carries at most EXP_LINEA bytes. A path that fits
 * in one text goes alone, in the usual place. One that does not goes in the two lines; and if it does not fit there either, the
 * second ends in " ..." and touching it turns to the next page, which starts where this one ended. */
const size_t LINEA = EXP_LINEA;
const std::string SIGUE = " ...";

/* Where the line that starts at `desde` and holds `tope` bytes ends. All of it, if what is left fits. Otherwise,
 * after its last "/" (with `por_barra`, and if it has one beyond its start) or, failing that,
 * after the last UTF-8 character that fits whole. */
size_t corte(const std::string &r, size_t desde, size_t tope, bool por_barra)
{
    if (r.size() - desde <= tope) return r.size();
    size_t fin = desde + tope;
    while (fin > desde && (static_cast<unsigned char>(r[fin]) & 0xc0) == 0x80) --fin;
    if (fin == desde) fin = desde + tope;       /* that is not UTF-8: there is no character to respect */
    if (por_barra) {
        size_t barra = r.rfind('/', fin - 1);
        if (barra != std::string::npos && barra > desde) return barra + 1;
    }
    return fin;
}

/* The page that starts at `desde`: the first line ends at `medio` and the second at `fin`. If `fin` is not
 * the end of the path, the second line is followed by " ...". */
struct Reparto {
    size_t medio, fin;
};

Reparto reparte(const std::string &r, size_t desde)
{
    size_t medio = corte(r, desde, LINEA, true);
    if (r.size() - medio > LINEA) {
        /* Breaking at the slash it does not fit in the two lines. If it fits by filling the first one, showing it whole wins. */
        size_t apurada = corte(r, desde, LINEA, false);
        if (r.size() - apurada <= LINEA) medio = apurada;
    }
    size_t fin = r.size() - medio <= LINEA ? r.size() : corte(r, medio, LINEA - SIGUE.size(), true);
    return {medio, fin};
}

/* 'Export "Main" from last SAVE?', in one parameter text. A name that does not fit is trimmed without splitting
 * a UTF-8 character and ends in "...". */
std::string pregunta_del_guardado(const std::string &secuencia)
{
    const std::string antes = "Export \"", despues = "\" from last SAVE?", sigue = "...";
    const size_t hueco = LINEA - antes.size() - despues.size();
    if (secuencia.size() <= hueco) return antes + secuencia + despues;
    return antes + secuencia.substr(0, corte(secuencia, 0, hueco - sigue.size(), false)) + sigue + despues;
}

/* A mark the instance handed out with its state. */
enum { MARCAS = 64 };
struct Marca {
    unsigned char marca[EXP_MARCA], trabajo[EXP_HUELLA];    /* and the fingerprint of the work it gave it with */
    unsigned long ventana, orden;                           /* the save in which it gave it and its sequence number; 0 for the restored state's */
};

/* What a session knows about its project: the marks it handed out, the project its state was restored from and
 * the save clock when it was created or restored. */
struct Sabido {
    std::vector<Marca> marcas;
    std::string restaurado;
    unsigned long desde = 0;
};

struct Sesion;
/* The live sessions of the library, with their marks and their project. Taken after cerrojo_encargo,
 * never before. */
std::mutex cerrojo_sesiones;
std::vector<Sesion *> sesiones;

struct Sesion {
    std::mutex cerrojo;
    std::thread trabajador;
    std::atomic<unsigned> dialogo{EXP_REPOSO}, respuesta{0}, revision{0};
    std::atomic<bool> cerrando{false}, interrumpida{false};
    std::atomic<bool> del_guardado{false};      /* exports the last SAVE without having asked for one: the progress text says so */
    std::string estado, destino;
    size_t pagina = 0;      /* where the page of the destination path being shown starts (reparte) */
    void (*llama)(void *) = nullptr;    /* wakes its instance's service */
    void *de = nullptr;
    /* Under cerrojo_sesiones: */
    Sabido sabido;
    std::vector<Marca> &marcas = sabido.marcas;
    std::string &restaurado = sabido.restaurado;    /* the project its state was restored from */
    unsigned long &desde = sabido.desde;            /* the save clock when it was created or restored */

    ~Sesion()
    {
        cerrando = true;
        respuesta = EXP_NO;
        if (trabajador.joinable()) trabajador.join();
    }
    void mensaje(const std::string &texto, unsigned caja = EXP_MENSAJE)
    {
        std::lock_guard<std::mutex> guarda(cerrojo);
        estado = texto;
        dialogo.store(caja);
        destino.clear();
        pagina = 0;
        ++revision;
    }
    void terminado(const std::string &texto, const Ruta &ruta)
    {
        std::lock_guard<std::mutex> guarda(cerrojo);
        destino = ruta.string();
        pagina = 0;
        estado = texto + " 100%";
        dialogo.store(EXP_MENSAJE);
        ++revision;
    }
    void avance(unsigned valor)
    {
        mensaje((del_guardado ? DEL_GUARDADO : PROCESANDO) + " " + std::to_string(valor) + "%", EXP_TRABAJANDO);
    }
    /* A Yes or No question, with the usual dialog. */
    bool pregunta(const std::string &texto)
    {
        respuesta = 0;
        mensaje(texto, EXP_REEMPLAZAR);
        while (!respuesta.load() && !cerrando && !interrumpida) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        return respuesta == EXP_SI && !cerrando && !interrumpida;
    }
    bool confirma()
    {
        if (!pregunta("Replace existing export?")) return false;
        avance(90);
        return true;
    }
    static int parar(void *p)
    {
        auto *s = static_cast<Sesion *>(p);
        return s->interrumpida || s->cerrando.load();
    }
    /* Writes, into the project data, the program of that track: with `de_pista`, that of what it plays in the
     * saved sequence, with its pattern (Export Track); without it, that of the 16 pads (Export Program). */
    Ruta escribe_en(const Proyecto &proyecto, size_t cual, const ExportaFoto &foto, bool de_pista)
    {
        const auto pista = proyecto.pistas.begin() + long(cual);
        auto datos = Ruta(proyecto.ruta).replace_extension("").string() + "_[ProjectData]";
        if (de_pista) {
            exige(hoja(pista->origen) == hoja(foto.origen), "Track sample differs from loaded sample");
            auto seq = std::find_if(proyecto.secuencias.begin(), proyecto.secuencias.end(),
                                    [&](const auto &s) { return s.clave == proyecto.secuencia_actual; });
            exige(seq != proyecto.secuencias.end(), "No grid saved for this sequence");
            auto rejilla = lee_rejilla(proyecto, size_t(seq - proyecto.secuencias.begin()), size_t(pista - proyecto.pistas.begin()));
            exige(!rejilla.tiempos.notas.empty(), "No hits on this track");
            Avisos avisos{[&](unsigned v) { avance(v); }, [&] { return confirma(); }};
            return kit_de_pista(datos, hoja(pista->origen), foto, rejilla, proyecto, true, parar, this, &avisos).destino;
        }
        exige(foto.asignados, "No chops to export");
        Avisos avisos{[&](unsigned v) { avance(v); }, {}};
        return exporta_programa(datos, hoja(pista->origen), foto, proyecto, parar, this, avisos);
    }
    /* Export Track: the track is the one that carries, in that project, the snapshot's identity. */
    Ruta escribe(const ExportaFoto &foto, const std::string &ruta)
    {
        exige(!ruta.empty() && ruta[0] == '/', "Save the project to export");
        struct stat hay {};
        exige(!lstat(ruta.c_str(), &hay) && S_ISREG(hay.st_mode), "Save the project to export");
        auto proyecto = lee_proyecto(ruta);
        std::string identidad(reinterpret_cast<const char *>(foto.identidad), sizeof(foto.identidad));
        auto es_esta = [&](const Pista &t) { return t.identidad == identidad; };
        exige(std::count_if(proyecto.pistas.begin(), proyecto.pistas.end(), es_esta) == 1, "Save the project to confirm this track");
        auto pista = std::find_if(proyecto.pistas.begin(), proyecto.pistas.end(), es_esta);
        return escribe_en(proyecto, size_t(pista - proyecto.pistas.begin()), foto, true);
    }
    Ruta escribe_programa(const ExportaFoto &foto, const Sabido &al_pulsar);
    void empieza(const ExportaFoto &foto)
    {
        if (trabajador.joinable()) trabajador.join();
        avance(0);
        /* Program exports what sounded at the press, into the project the instance knew at the press: if the
         * host restores another state into it while the export is running, the export carries on with its own. */
        Sabido al_pulsar;
        {
            std::lock_guard<std::mutex> l(cerrojo_sesiones);
            al_pulsar = sabido;
        }
        trabajador = std::thread([this, foto, al_pulsar] {
            std::string texto;
            Ruta ruta;
            try {
                ruta = escribe_programa(foto, al_pulsar);
                texto = respuesta == EXP_NO ? "Export cancelled" : "Export complete";
            } catch (const std::exception &e) {
                texto = e.what();
            }
            foto.suelta(foto.dueno);
            if (!ruta.empty()) terminado("Export complete", ruta);
            else mensaje(texto);
        });
    }
};

/* --- the marks and the project of each session ----------------------------- */
/* The session handed out that mark. A blank mark belongs to nobody. Under cerrojo_sesiones. */
bool esta_entre(const std::vector<Marca> &marcas, const std::string &marca)
{
    if (marca.size() != EXP_MARCA || marca == std::string(EXP_MARCA, '\0')) return false;
    return std::any_of(marcas.begin(), marcas.end(), [&](const Marca &m) { return !memcmp(m.marca, marca.data(), EXP_MARCA); });
}
bool es_suya(const Sesion &s, const std::string &marca) { return esta_entre(s.marcas, marca); }

/* The last saved project the session knows: that of the last save seen being written, if it was
 * after the session was created or its state restored; otherwise, the one it was restored from. Empty if it knows
 * none. Under cerrojo_sesiones. */
std::string proyecto_de(const Sabido &s, const Visto &visto) { return visto.cuando > s.desde ? visto.ruta : s.restaurado; }
std::string proyecto_de(const Sesion &s, const Visto &visto) { return proyecto_de(s.sabido, visto); }

/* Export Program: what sounds now, into the data of the last saved project, as long as the
 * instance knows its track in it. It does not use what was saved, so it does not matter if RE:CUE changed afterwards. */
Ruta Sesion::escribe_programa(const ExportaFoto &foto, const Sabido &al_pulsar)
{
    Visto visto;
    exige(guardado_en_calma(visto, [this] { return parar(this) != 0; }), "Save the project to export");
    Sabido suyo = al_pulsar;
    {
        /* If its state has not been restored since the press, the marks it handed out afterwards count too. */
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        if (sabido.desde == al_pulsar.desde) suyo = sabido;
    }
    std::string ruta = proyecto_de(suyo, visto);
    exige(!ruta.empty() && ruta[0] == '/', "Save the project to export");
    struct stat hay {};
    exige(!lstat(ruta.c_str(), &hay) && S_ISREG(hay.st_mode), "Save the project to export");
    auto proyecto = lee_proyecto(ruta);
    const size_t ninguna = proyecto.pistas.size();
    size_t suya = ninguna;
    {
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        for (size_t t = 0; t < ninguna; ++t) {
            const auto &marca = proyecto.pistas[t].marca;
            if (!esta_entre(suyo.marcas, marca)) continue;
            /* Neither two tracks of its own nor one that another instance also claims: when in doubt, SAVE. */
            bool de_otra = std::any_of(sesiones.begin(), sesiones.end(), [&](const Sesion *s) { return s != this && es_suya(*s, marca); });
            exige(suya == ninguna && !de_otra, "Save the project to confirm this track");
            suya = t;
        }
    }
    exige(suya != ninguna, "Save the project to confirm this track");
    return escribe_en(proyecto, suya, foto, false);
}

/* --- the job that waits for SAVE: one for all instances ------------------- */
using Foto = std::shared_ptr<const ExportaFoto>;
struct Encargo {
    Sesion *dueno;
    unsigned boton;
    bool cancelado = false;
    std::map<void *, Foto> fotos;       /* each instance's, at the save */
    /* Export without SAVE: while it is being decided, the snapshot and the work of each instance at the time of the press.
     * With no snapshot, that instance could not provide it. */
    bool ahora = false;
    std::map<void *, std::pair<Foto, std::string>> de_ahora;
    Encargo(Sesion *sesion, unsigned cual) : dueno(sesion), boton(cual) {}
};
std::mutex cerrojo_encargo;
std::condition_variable guardado;
std::shared_ptr<Encargo> encargo;

/* The snapshot arriving from an instance, now owned by the session: it is released once, when nobody holds it. */
Foto fija(const ExportaFoto *foto)
{
    auto suelta = [](const ExportaFoto *f) {
        f->suelta(f->dueno);
        delete f;
    };
    auto *copia = new (std::nothrow) ExportaFoto(*foto);
    if (!copia) {
        foto->suelta(foto->dueno);
        return nullptr;
    }
    return Foto(copia, suelta);
}

Ruta hace_bounce(const std::shared_ptr<Encargo> &e, const Proyecto &proyecto, const std::vector<ExportaFoto> &fotos)
{
    Sesion *dueno = e->dueno;
    auto cancelado = [](void *p) -> int {
        std::lock_guard<std::mutex> l(cerrojo_encargo);
        return static_cast<Encargo *>(p)->cancelado;
    };
    /* A Bounce already cancelled does not report its progress: it would overwrite the message of whoever cancelled it and the
     * dialog would stay on "Processing...", with no button, forever. */
    return bounce(proyecto, fotos, cancelado, e.get(), [&](const char *texto) {
        std::lock_guard<std::mutex> l(cerrojo_encargo);
        std::string avance = texto;
        if (dueno->del_guardado && !avance.compare(0, PROCESANDO.size(), PROCESANDO)) avance.replace(0, PROCESANDO.size(), DEL_GUARDADO);
        if (!e->cancelado) dueno->mensaje(avance, EXP_TRABAJANDO);
    });
}

/* Export without SAVE. Returns true if the job is settled here (exported, declined with No,
 * cancelled, or failed once already committed to exporting), and false if SAVE has to be requested: on any doubt. */
bool sin_save(const std::shared_ptr<Encargo> &e, std::string &resultado, Ruta &destino)
{
    Sesion *dueno = e->dueno;
    struct Parte {
        Sesion *sesion;
        Foto foto;
        std::string trabajo;
    };
    std::vector<Parte> partes;          /* the instances involved: the one pressed or, for Bounce, all of them */
    std::vector<size_t> pista_de;       /* the track of each one in the saved project */
    Proyecto proyecto;
    std::string ruta;
    auto secuencia = proyecto.secuencias.end();
    try {
        {
            std::unique_lock<std::mutex> cerrojo(cerrojo_encargo);
            if (e->boton == EXP_BOUNCE) {
                /* Bounce gathers all of them: the others, which are asleep, are called and given a short deadline. */
                {
                    std::lock_guard<std::mutex> l(cerrojo_sesiones);
                    for (auto *s : sesiones)
                        if (s != dueno && s->llama) s->llama(s->de);
                }
                guardado.wait_for(cerrojo, std::chrono::seconds(2), [&] {
                    std::lock_guard<std::mutex> l(cerrojo_sesiones);
                    return e->cancelado || std::all_of(sesiones.begin(), sesiones.end(), [&](Sesion *s) { return e->de_ahora.count(s) != 0; });
                });
            }
            e->ahora = false;           /* any that has not arrived by now no longer will */
            if (e->cancelado) return true;
            std::lock_guard<std::mutex> l(cerrojo_sesiones);
            for (auto *s : sesiones) {
                if (e->boton != EXP_BOUNCE && s != dueno) continue;
                auto suya = e->de_ahora.find(s);
                if (suya == e->de_ahora.end() || !suya->second.first) return false;
                partes.push_back({s, suya->second.first, suya->second.second});
            }
            if (partes.empty()) return false;
        }
        /* The saved project: the same for all of them, and never while it is being written. */
        Visto visto;
        if (!guardado_en_calma(visto, [&] { return Sesion::parar(dueno) != 0; })) return false;
        {
            std::lock_guard<std::mutex> l(cerrojo_sesiones);
            for (const auto &parte : partes) {
                if (std::find(sesiones.begin(), sesiones.end(), parte.sesion) == sesiones.end()) return false;
                auto suyo = proyecto_de(*parte.sesion, visto);
                if (suyo.empty() || suyo[0] != '/' || (!ruta.empty() && suyo != ruta)) return false;
                ruta = suyo;
            }
        }
        struct stat hay {};
        if (lstat(ruta.c_str(), &hay) || !S_ISREG(hay.st_mode)) return false;
        proyecto = lee_proyecto(ruta);
        /* Each instance with its track: the one carrying one of its marks, and no other's, and the same work.
         * Bounce needs all of them: every track with its instance and no instance without a track. */
        const size_t ninguna = proyecto.pistas.size();
        pista_de.assign(partes.size(), ninguna);
        {
            std::lock_guard<std::mutex> l(cerrojo_sesiones);
            for (size_t t = 0; t < ninguna; ++t) {
                const auto &pista = proyecto.pistas[t];
                size_t duenas = 0, cual = partes.size();
                for (auto *s : sesiones) {
                    if (!es_suya(*s, pista.marca)) continue;
                    ++duenas;
                    for (size_t i = 0; i < partes.size(); ++i)
                        if (partes[i].sesion == s) cual = i;
                }
                if (cual == partes.size() && e->boton != EXP_BOUNCE) continue;      /* another instance's track: Track does not care */
                if (cual == partes.size() || duenas != 1 || pista_de[cual] != ninguna) return false;
                if (pista.trabajo != partes[cual].trabajo) return false;             /* something in RE:CUE changed since the save */
                pista_de[cual] = t;
            }
        }
        if (std::count(pista_de.begin(), pista_de.end(), ninguna)) return false;
        secuencia = std::find_if(proyecto.secuencias.begin(), proyecto.secuencias.end(),
                                 [&](const auto &s) { return s.clave == proyecto.secuencia_actual; });
        if (e->boton != EXP_BOUNCE && secuencia == proyecto.secuencias.end()) return false;
    } catch (const std::exception &) {
        return false;       /* the saved project cannot be read: let the SAVE path report it */
    }
    /* Decided: the last SAVE is exported. Unsaved notes cannot be seen, and the progress text says so. */
    dueno->del_guardado = true;
    if (e->boton == EXP_BOUNCE) {
        std::vector<ExportaFoto> fotos(proyecto.pistas.size());
        for (size_t i = 0; i < partes.size(); ++i) {
            fotos[pista_de[i]] = *partes[i].foto;
            memcpy(fotos[pista_de[i]].identidad, proyecto.pistas[pista_de[i]].identidad.data(), EXP_HUELLA);
        }
        {
            std::lock_guard<std::mutex> l(cerrojo_encargo);
            if (e->cancelado) return true;
            dueno->mensaje(DEL_GUARDADO + " 0%", EXP_TRABAJANDO);
        }
        destino = hace_bounce(e, proyecto, fotos);
        resultado = "Bounce copy ready";
        return true;
    }
    /* Track exports the sequence that was selected at the last SAVE, and the current one cannot be known:
     * it is not exported blindly; the question is asked with its name. */
    if (!dueno->pregunta(pregunta_del_guardado(secuencia->nombre))) {
        resultado = "Export cancelled";
        return true;
    }
    ExportaFoto foto = *partes[0].foto;
    memcpy(foto.identidad, proyecto.pistas[pista_de[0]].identidad.data(), EXP_HUELLA);
    dueno->avance(0);
    destino = dueno->escribe(foto, ruta);
    resultado = "Export complete";
    return true;
}

void tras_el_save(const std::shared_ptr<Encargo> &e)
{
    Sesion *dueno = e->dueno;
    std::string resultado;
    Ruta destino;
    try {
        bool hecho = false;
        if (e->ahora) {
            hecho = sin_save(e, resultado, destino);
            std::lock_guard<std::mutex> l(cerrojo_encargo);
            e->ahora = false;
            e->de_ahora.clear();
            if (!hecho && !e->cancelado) dueno->mensaje(e->boton == EXP_BOUNCE ? PIDE_BOUNCE : PIDE_TRACK);
        }
        std::unique_lock<std::mutex> cerrojo(cerrojo_encargo);
        while (!hecho) {
            guardado.wait(cerrojo, [&] { return e->cancelado || e->fotos.count(dueno); });
            if (e->cancelado) break;
            auto primera = e->fotos.at(dueno);
            cerrojo.unlock();
            char ruta[EXP_PROYECTO_MAX] = {};
            bool visto = ruta_guardada(ruta, sizeof(ruta));
            cerrojo.lock();
            if (e->cancelado) break;
            if (!visto) {
                dueno->mensaje("Waiting for project SAVE. OK cancels.");
                if (e->fotos[dueno] == primera) e->fotos.clear();
                continue;
            }
            cerrojo.unlock();
            auto proyecto = lee_proyecto(ruta);
            cerrojo.lock();
            if (e->cancelado) break;
            auto identidad = [](const Foto &f) { return std::string(reinterpret_cast<const char *>(f->identidad), EXP_HUELLA); };
            auto clave = identidad(primera);
            if (std::count_if(proyecto.pistas.begin(), proyecto.pistas.end(), [&](const auto &t) { return t.identidad == clave; }) != 1) {
                dueno->mensaje("SAVE again to confirm this track. OK cancels.");
                if (e->fotos[dueno] == primera) e->fotos.clear();
                continue;
            }
            std::vector<Foto> fijadas;
            std::vector<ExportaFoto> fotos;
            if (e->boton == EXP_BOUNCE) {
                /* Every track of the instrument in the project, with its instance's snapshot: not one missing. */
                std::set<std::string> vistas;
                for (const auto &pista : proyecto.pistas) {
                    auto suya = std::find_if(e->fotos.begin(), e->fotos.end(),
                                             [&](const auto &par) { return identidad(par.second) == pista.identidad; });
                    exige(suya != e->fotos.end() && vistas.insert(pista.identidad).second, "Cannot match every saved RE:CUE instance");
                    fijadas.push_back(suya->second);
                    fotos.push_back(*suya->second);
                }
            }
            dueno->mensaje("Processing... 0%", EXP_TRABAJANDO);
            cerrojo.unlock();
            if (e->boton == EXP_BOUNCE) {
                destino = hace_bounce(e, proyecto, fotos);
                resultado = "Bounce copy ready";
            } else {
                destino = dueno->escribe(*primera, ruta);
                resultado = "Export complete";
            }
            break;
        }
    } catch (const std::exception &error) {
        resultado = error.what();
    }
    std::lock_guard<std::mutex> cerrojo(cerrojo_encargo);
    e->fotos.clear();
    e->de_ahora.clear();
    if (encargo == e) encargo.reset();
    if (!e->cancelado) {
        if (!destino.empty()) dueno->terminado(resultado, destino);
        else dueno->mensaje(resultado);
    }
    /* Cancelled with the progress on screen (the host decided to restore this instance's state) and with
     * nobody having left a message: the dialog does not stay on "Processing...", with no button, forever. */
    else if (dueno->dialogo.load() == EXP_TRABAJANDO) dueno->mensaje("Export cancelled");
}
}

extern "C" void *exporta_crea(void (*llama)(void *), void *de)
{
    try {
        std::unique_ptr<Sesion> nueva(new Sesion());
        nueva->llama = llama;
        nueva->de = de;
        nueva->desde = tictac();        /* what was saved before it existed is not its project */
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        sesiones.push_back(nueva.get());
        return nueva.release();
    } catch (...) {
        return nullptr;
    }
}

extern "C" void exporta_marca_dada(void *p, const unsigned char marca[EXP_MARCA], const unsigned char trabajo[EXP_HUELLA],
                                   unsigned long ventana, unsigned long orden)
{
    if (!p) return;
    try {
        auto &s = *static_cast<Sesion *>(p);
        unsigned long vista = 0, hasta = 0;
        guardado_visto(vista, hasta);
        Marca nueva;
        memcpy(nueva.marca, marca, EXP_MARCA);
        memcpy(nueva.trabajo, trabajo, EXP_HUELLA);
        nueva.ventana = ventana;
        nueva.orden = orden;
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        s.marcas.push_back(nueva);
        /* The one from the restored state stays pinned, and so do those that may be in the last project seen being saved
         * (the ones of that save, handed out before writing stopped), so that the state requests
         * that come afterwards (the autosave, the MPC on its own) do not evict them. Of the rest, the
         * last MARCAS. */
        size_t sueltas = 0, fijas = 0;
        for (size_t i = s.marcas.size(); i-- > 0;) {
            const auto &m = s.marcas[i];
            bool fija = m.ventana == vista && m.orden <= hasta;
            bool cabe = !m.ventana || (fija ? fijas++ < MARCAS : sueltas++ < MARCAS);
            if (!cabe) s.marcas.erase(s.marcas.begin() + long(i));
        }
    } catch (...) {
    }
}

extern "C" void exporta_marca_restaurada(void *p, const unsigned char marca[EXP_MARCA], const unsigned char trabajo[EXP_HUELLA],
                                         const char *proyecto)
{
    if (!p) return;
    try {
        auto &s = *static_cast<Sesion *>(p);
        /* Only a real project counts: an absolute path to an .xpj that is not the autosave. */
        std::string ruta = proyecto && marca ? std::string(proyecto, strnlen(proyecto, EXP_PROYECTO_MAX)) : std::string();
        if (ruta.size() <= 4 || ruta.size() >= EXP_PROYECTO_MAX || ruta[0] != '/' || strcasecmp(ruta.c_str() + ruta.size() - 4, ".xpj") ||
            de_autoguardado(ruta))
            ruta.clear();
        const unsigned long ahora = tictac();
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        s.marcas.clear();
        s.restaurado = ruta;
        s.desde = ahora;
        if (!marca || !memcmp(marca, std::string(EXP_MARCA, '\0').data(), EXP_MARCA)) return;     /* no mark: it was never saved */
        Marca suya;
        memcpy(suya.marca, marca, EXP_MARCA);
        memcpy(suya.trabajo, trabajo, EXP_HUELLA);
        suya.ventana = suya.orden = 0;
        s.marcas.push_back(suya);
    } catch (...) {
    }
}

extern "C" void exporta_olvida(void *p)
{
    if (!p) return;
    std::lock_guard<std::mutex> l(cerrojo_encargo);
    if (encargo && (encargo->dueno == p || encargo->fotos.count(p) || encargo->de_ahora.count(p))) {
        if (encargo->dueno != p) encargo->dueno->mensaje("Bounce cancelled by project change");
        encargo->dueno->interrumpida = true;
        encargo->dueno->respuesta = EXP_NO;
        encargo->cancelado = true;
        encargo->fotos.clear();
        encargo->de_ahora.clear();
        encargo.reset();
        guardado.notify_all();
    }
}

extern "C" void exporta_destruye(void *p)
{
    exporta_olvida(p);
    {
        std::lock_guard<std::mutex> l(cerrojo_sesiones);
        sesiones.erase(std::remove(sesiones.begin(), sesiones.end(), static_cast<Sesion *>(p)), sesiones.end());
    }
    delete static_cast<Sesion *>(p);
}

extern "C" unsigned exporta_dialogo(void *p) { return p ? static_cast<Sesion *>(p)->dialogo.load() : unsigned(EXP_REPOSO); }

extern "C" unsigned exporta_revision(void *p) { return p ? static_cast<Sesion *>(p)->revision.load() : 0; }

extern "C" void exporta_responde(void *p, unsigned boton)
{
    if (!p) return;
    auto &s = *static_cast<Sesion *>(p);
    if (s.dialogo == EXP_REEMPLAZAR && (boton == EXP_SI || boton == EXP_NO)) {
        unsigned pendiente = 0;
        s.respuesta.compare_exchange_strong(pendiente, boton);
    }
    if (s.dialogo == EXP_MENSAJE && boton == EXP_OK) {
        exporta_olvida(p);
        s.respuesta = 0;
        s.dialogo = EXP_REPOSO;
    }
}

extern "C" void exporta_mensaje(void *p, const char *texto)
{
    if (p) static_cast<Sesion *>(p)->mensaje(texto);
}

extern "C" void exporta_pasa_ruta(void *p)
{
    if (!p) return;
    auto &s = *static_cast<Sesion *>(p);
    std::lock_guard<std::mutex> guarda(s.cerrojo);
    if (s.dialogo != EXP_MENSAJE || s.destino.size() <= LINEA) return;
    size_t fin = reparte(s.destino, s.pagina).fin;
    if (fin == s.destino.size() && !s.pagina) return;       /* it is shown whole: there is no page to turn */
    s.pagina = fin == s.destino.size() ? 0 : fin;
    ++s.revision;
}

extern "C" void exporta_texto(void *p, int cual, char *destino, size_t cap)
{
    if (!cap) return;
    destino[0] = 0;
    if (!p) return;
    try {
        auto &s = *static_cast<Sesion *>(p);
        std::string texto;
        {
            std::lock_guard<std::mutex> guarda(s.cerrojo);
            if (cual == EXP_TEXTO_ESTADO) {
                if (s.dialogo != EXP_REPOSO) texto = s.estado;
            } else if (s.dialogo == EXP_MENSAJE && !s.destino.empty()) {
                const std::string &r = s.destino;
                if (r.size() <= LINEA) {
                    if (cual == EXP_TEXTO_RUTA) texto = r;
                } else if (cual == EXP_TEXTO_RUTA_1 || cual == EXP_TEXTO_RUTA_2) {
                    Reparto p = reparte(r, s.pagina);
                    texto = cual == EXP_TEXTO_RUTA_1 ? r.substr(s.pagina, p.medio - s.pagina)
                                                     : r.substr(p.medio, p.fin - p.medio) + (p.fin < r.size() ? SIGUE : "");
                }
            }
        }
        snprintf(destino, cap, "%s", texto.c_str());
    } catch (...) {
        destino[0] = 0;
    }
}

extern "C" void exporta_program(void *p, const ExportaFoto *foto)
{
    if (!p) {
        foto->suelta(foto->dueno);
        return;
    }
    auto &s = *static_cast<Sesion *>(p);
    try {
        s.interrumpida = false;
        s.respuesta = 0;
        s.del_guardado = false;
        s.empieza(*foto);
    } catch (const std::exception &e) {
        foto->suelta(foto->dueno);
        s.mensaje(e.what());
    }
}

extern "C" void exporta_arma(void *p, unsigned boton, const ExportaFoto *foto, const void *trabajo, size_t bytes)
{
    if (!p) {
        if (foto) foto->suelta(foto->dueno);
        return;
    }
    auto *s = static_cast<Sesion *>(p);
    Foto de_ahora;
    try {
        if (foto) de_ahora = fija(foto);
        if (s->trabajador.joinable()) s->trabajador.join();
        std::lock_guard<std::mutex> l(cerrojo_encargo);
        if (encargo) {
            s->mensaje("Another export is waiting for SAVE");
            return;
        }
        s->interrumpida = false;
        s->del_guardado = false;
        auto nuevo = std::make_shared<Encargo>(s, boton);
        /* Could the saved project hold what there is now? Only if the instance knows a saved
         * project and handed out some mark with this same work. If not, it was never saved or something changed, and
         * SAVE is requested on the spot, without reading anything from disk. */
        if (de_ahora) {
            std::string suyo(static_cast<const char *>(trabajo), bytes);
            unsigned char huella[EXP_HUELLA];
            exporta_huella(suyo.data(), suyo.size(), huella);
            Visto visto;
            bool en_calma = guardado_sin_esperar(visto);
            std::lock_guard<std::mutex> m(cerrojo_sesiones);
            bool sin_proyecto = en_calma && proyecto_de(*s, visto).empty();
            nuevo->ahora = !sin_proyecto &&
                           std::any_of(s->marcas.begin(), s->marcas.end(), [&](const Marca &m) { return !memcmp(m.trabajo, huella, EXP_HUELLA); });
            if (nuevo->ahora) nuevo->de_ahora[p] = {de_ahora, std::move(suyo)};
        }
        if (nuevo->ahora) s->mensaje(PROCESANDO + " 0%", EXP_TRABAJANDO);
        else s->mensaje(boton == EXP_BOUNCE ? PIDE_BOUNCE : PIDE_TRACK);
        s->trabajador = std::thread(tras_el_save, nuevo);
        encargo = nuevo;
    } catch (...) {
        s->mensaje("Cannot prepare export");
    }
}

extern "C" unsigned exporta_pide_ahora(void *p)
{
    std::lock_guard<std::mutex> l(cerrojo_encargo);
    return encargo && !encargo->cancelado && encargo->ahora && encargo->boton == EXP_BOUNCE && encargo->dueno != p &&
           !encargo->de_ahora.count(p);
}

extern "C" void exporta_foto_ahora(void *p, const ExportaFoto *foto, const void *trabajo, size_t bytes)
{
    try {
        Foto fijada = foto ? fija(foto) : nullptr;
        std::string suyo(static_cast<const char *>(trabajo), fijada ? bytes : 0);
        std::lock_guard<std::mutex> l(cerrojo_encargo);
        if (p && encargo && !encargo->cancelado && encargo->ahora && encargo->boton == EXP_BOUNCE && !encargo->de_ahora.count(p)) {
            encargo->de_ahora[p] = {std::move(fijada), std::move(suyo)};
            guardado.notify_all();
        }
    } catch (...) {
    }
}

extern "C" unsigned exporta_pide_foto(void *p)
{
    std::lock_guard<std::mutex> l(cerrojo_encargo);
    return encargo && !encargo->cancelado && (encargo->dueno == p || encargo->boton == EXP_BOUNCE);
}

extern "C" void exporta_foto(void *p, const ExportaFoto *foto)
{
    try {
        Foto fijada = fija(foto);
        if (!fijada) return;
        std::lock_guard<std::mutex> l(cerrojo_encargo);
        if (p && encargo && !encargo->cancelado && (encargo->dueno == p || encargo->boton == EXP_BOUNCE)) {
            encargo->fotos[p] = std::move(fijada);
            guardado.notify_all();
        }
    } catch (...) {
    }
}

extern "C" void exporta_foto_fallida(void *p, const char *motivo)
{
    std::lock_guard<std::mutex> l(cerrojo_encargo);
    if (encargo && (encargo->dueno == p || encargo->boton == EXP_BOUNCE)) {
        encargo->dueno->mensaje(motivo);
        encargo->cancelado = true;
        encargo->fotos.clear();
        encargo.reset();
        guardado.notify_all();
    }
}
