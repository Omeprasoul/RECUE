/* The pieces of the export, shared among its C++ units. Nothing here leaves them. */
#ifndef RECUE_EXPORTA_INTERNO_H
#define RECUE_EXPORTA_INTERNO_H
#include "exporta.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace exporta {

using Parar = int (*)(void *);
using Ruta = std::filesystem::path;

inline void exige(bool bien, const char *motivo)
{
    if (!bien) throw std::runtime_error(motivo);
}

/* --- the grid of a track: which pad sounds on each pulse (960 per quarter note) --- */
struct Nota {
    int64_t pulso, largo;
    unsigned pad;           /* A1 is 0 */
    bool segura;            /* always sounds: not muted and with probability 100 */
    bool audible = true;    /* may sound */
};
struct Secuencia {
    int64_t largo, bucle_inicio, bucle_fin;
    bool en_bucle;
    double bpm;
    std::vector<Nota> notas;    /* in time order; stable among simultaneous hits */
};
/* How long a pad gets to sound in the grid: up to the hit that cuts it off or for as long as the note lasts. */
struct Alcance {
    bool usado = false;
    bool abierto = false;       /* some hit sounds with nothing cutting it off */
    uint64_t frames = 0;
};
std::array<Alcance, EXP_PADS> alcances(const Secuencia &, uint16_t asignados, uint16_t trigger, bool mono, unsigned frecuencia);

/* --- the saved project (XPJ) --- */
struct Pista {
    std::string nombre, origen;     /* the track and the recording file of its instance */
    int transposicion;
    std::string identidad;          /* fingerprint of the saved state of its instance */
    std::string marca, trabajo;     /* from that state: its mark and its work (estado_trabajo) */
};
struct TituloSecuencia {
    int clave;
    std::string nombre;
};
struct Proyecto {
    std::string ruta;
    struct stat revision {};
    std::vector<Pista> pistas;      /* only those of this instrument */
    std::vector<TituloSecuencia> secuencias;
    int secuencia_actual = -1;
};
struct Rejilla {
    Secuencia tiempos;
    std::string patron;             /* the .mpcpattern, already written */
};
Proyecto lee_proyecto(const std::string &ruta);
Rejilla lee_rejilla(const Proyecto &, size_t secuencia, size_t pista);
/* The XPJ is still the one that was read. */
bool proyecto_sin_cambios(const Proyecto &);

/* --- the audio of a pad --- */
/* Plays the whole voice into a freshly created WAV (32-bit float, stereo). `max_frames`, UINT64_MAX
 * for the natural duration of the chop. Only in the export worker. 0 if it failed. */
int toca_voz(FILE *fichero, const ExportaVoz *voz, const float *pcm, uint64_t max_frames, Parar parar, void *de);

/* --- the drum program and its sounds --- */
using Frames = std::array<uint32_t, EXP_PADS>;
struct Kit {
    std::string nombre;
    Frames frames;
    Ruta destino;                   /* what the musician is shown: the pattern or the program */
};
struct Avisos {
    std::function<void(unsigned)> avance;   /* percentage */
    std::function<bool()> confirma;         /* should the pattern already there be replaced? */
};
std::string programa_xml(const std::string &nombre, uint16_t trigger, bool mono, const Frames &frames, const std::string &prefijo);
Ruta exporta_programa(const Ruta &datos, const std::string &muestra, const ExportaFoto &, const Proyecto &, Parar, void *,
                      const Avisos &);
Kit kit_de_pista(const Ruta &datos, const std::string &muestra, const ExportaFoto &, const Rejilla &, const Proyecto &,
                 bool con_patron, Parar, void *, const Avisos *avisos = nullptr);
/* Renames without overwriting anything: fails if the destination exists. */
void mueve_nuevo(const Ruta &, const Ruta &);
bool ficheros_iguales(const Ruta &, const Ruta &);

/* --- Bounce --- */
Ruta bounce(const Proyecto &, const std::vector<ExportaFoto> &fotos, Parar, void *,
            const std::function<void(const char *)> &avance);

/* --- the save --- */
/* Waits for the save in progress to finish and gives the path of the XPJ that was seen being written. */
bool ruta_guardada(char *ruta, size_t cap);
/* The MPC's autosave is not the project: nothing is ever exported next to it. */
inline bool de_autoguardado(const std::string &ruta) { return ruta.find("_[AutoSave]") != std::string::npos; }
/* The save clock: it counts, in order, the save windows and the restored states. */
unsigned long tictac();
/* The last save in which a project was seen being written: its path (empty if it was not clear which) and the
 * save clock when it was seen. With none, 0. */
struct Visto {
    std::string ruta;
    unsigned long cuando = 0;
};
/* Its window, and the last mark that had been handed out (exporta_guardando) when writing was last seen. */
void guardado_visto(unsigned long &ventana, unsigned long &hasta);
/* Waits until no save is in progress (neither the window open nor a project half written) and gives the
 * last one seen. If nobody is writing and the window does not close (the host keeps asking for the state), it waits
 * three seconds and goes on. false if a project is still being written after two minutes, or if `parar` asks. */
bool guardado_en_calma(Visto &, const std::function<bool()> &parar);
/* The same without waiting: false if the state is being requested right now (a save may be under way). */
bool guardado_sin_esperar(Visto &);
/* Opens the recording's file for reading, if it is still the one that was loaded. −1 otherwise. */
int abre_origen(const ExportaFoto &);

}
#endif
