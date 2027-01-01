/* Export: Program, Track and Bounce.
 *
 * What comes out is what you hear: each pad is played again in full, off the audio thread, from
 * a snapshot of the instrument (each pad's span, level, KEY, TUNE or SYNC and FX) and from the
 * final PCM of the recording (muestra_pcm), the same point the engine reads from.
 *
 * This is the export session of one instance: its dialog, its text and the worker that
 * writes. The job waiting for the project SAVE is a single one for all the instances in the
 * library, and Bounce gathers the snapshots of all of them. None of this calls the host or runs in the audio thread.
 *
 * Export without SAVE (by design, 2027-01-01, overriding the 0.5.1 behaviour): SAVE is only requested
 * for a project that was never saved or if something in RE:CUE changed since the save. Each instance
 * remembers the marks it handed out with its state; on the press the saved project is read from disk, and a track
 * belongs to an instance if it carries one of its marks (and no other instance's) and the same work. When in doubt, SAVE.
 *
 * Where it writes: only in the [ProjectData] folder of the saved project and, for Bounce, in the
 * sibling project with its own. Whatever is prepared is prepared right there, in a hidden folder that is
 * either published whole or deleted.
 */
#ifndef RECUE_EXPORTA_H
#define RECUE_EXPORTA_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* What the Extras dialog shows. */
enum { EXP_REPOSO, EXP_TRABAJANDO, EXP_REEMPLAZAR, EXP_MENSAJE };
/* The buttons. */
enum { EXP_NADA, EXP_PROGRAM, EXP_TRACK, EXP_BOUNCE, EXP_SI, EXP_NO, EXP_OK, EXP_RUTA };
/* The dialog texts. The path of what was exported, if it fits in one text, goes alone in EXP_TEXTO_RUTA; otherwise
 * it is split across the two lines, and EXP_TEXTO_RUTA is then left empty. */
enum { EXP_TEXTO_ESTADO, EXP_TEXTO_RUTA, EXP_TEXTO_RUTA_1, EXP_TEXTO_RUTA_2 };
/* The most bytes each path text carries: the limit of a parameter text, without its terminating zero. */
enum { EXP_LINEA = 47 };
enum { EXP_PADS = 16, EXP_FX = 7, EXP_RUTA_MAX = 1024, EXP_PROYECTO_MAX = 4096, EXP_HUELLA = 32, EXP_MARCA = 16,
       EXP_FICHERO = 7 };

/* A pad as it sounds. Positions are fractions of the recording. */
typedef struct {
    size_t frames;
    unsigned frecuencia_origen, frecuencia_salida;
    float start, end, level, fx[EXP_FX];
    int semitonos;
    double relacion;            /* output duration / source duration */
} ExportaVoz;

/* The snapshot of the instrument. Whoever receives it releases it once, no matter what. */
typedef struct {
    ExportaVoz voz[EXP_PADS];
    unsigned asignados, trigger, mono, fin[EXP_PADS];
    char origen[EXP_RUTA_MAX];              /* the recording's file */
    uint64_t fichero[EXP_FICHERO];          /* as it was when loaded (exporta_fichero) */
    double bpm_sync;                        /* source tempo if SYNC is on; 0 otherwise */
    unsigned char identidad[EXP_HUELLA];    /* fingerprint of the saved state of its track in the project */
    const float *pcm;                       /* the final PCM at the time of the snapshot, pinned until it is released */
    void *dueno;
    void (*suelta)(void *dueno);
} ExportaFoto;

/* `llama` wakes the instance's service without blocking: another instance's Bounce may ask it for its snapshot. */
void *exporta_crea(void (*llama)(void *), void *de);
/* Cancels whatever was pending, waits for the worker and releases the snapshots. */
void exporta_destruye(void *sesion);
unsigned exporta_dialogo(void *sesion);
/* Goes up with every change of the text or of the path page. */
unsigned exporta_revision(void *sesion);
/* One text of the dialog (EXP_TEXTO_*). The path texts never exceed EXP_LINEA bytes or split a UTF-8 character. */
void exporta_texto(void *sesion, int cual, char *destino, size_t cap);
/* Yes or No to a question (replace, or export the last SAVE); OK to a message (which also withdraws the
 * pending job). */
void exporta_responde(void *sesion, unsigned boton);
void exporta_pasa_ruta(void *sesion);
void exporta_mensaje(void *sesion, const char *texto);
/* Export Program, now, with that snapshot: what sounds, into the data of the last saved project, provided
 * the instance knows its track in it. */
void exporta_program(void *sesion, const ExportaFoto *foto);
/* Export Track or Bounce. With the current snapshot and work (estado_trabajo), it exports the last saved
 * project if it holds the same; otherwise (or with no snapshot) it waits for SAVE. The snapshot is always released. */
void exporta_arma(void *sesion, unsigned boton, const ExportaFoto *foto, const void *trabajo, size_t bytes);
/* 1 if another instance's Bounce wants, right now, this one's snapshot and work to export without SAVE. */
unsigned exporta_pide_ahora(void *sesion);
/* That snapshot and that work. With no snapshot (NULL), the instance cannot provide it and that Bounce asks for SAVE. */
void exporta_foto_ahora(void *sesion, const ExportaFoto *foto, const void *trabajo, size_t bytes);
/* 1 if the pending job wants this instance's snapshot at its next save. */
unsigned exporta_pide_foto(void *sesion);
void exporta_foto(void *sesion, const ExportaFoto *foto);
void exporta_foto_fallida(void *sesion, const char *motivo);
/* The project changes (a state is restored or the instance is closed): the pending job is withdrawn. */
void exporta_olvida(void *sesion);

/* --- the marks of an instance --- */
/* The instance handed out its state with that mark, in that save window and with that sequence number
 * (exporta_guardando). `trabajo` is the fingerprint of its work at that moment. It remembers the last 64; those
 * of the last save in which the project was seen being written stay pinned, outside that limit. */
void exporta_marca_dada(void *sesion, const unsigned char marca[EXP_MARCA], const unsigned char trabajo[EXP_HUELLA],
                        unsigned long ventana, unsigned long orden);
/* The instance restored a state with that mark, which came from that project (or from none): the marks it
 * handed out before are forgotten and that one stays pinned. With `marca` NULL they are only forgotten. */
void exporta_marca_restaurada(void *sesion, const unsigned char marca[EXP_MARCA], const unsigned char trabajo[EXP_HUELLA],
                              const char *proyecto);

/* --- the project save, seen from the inside --- */
/* On handing the state to the host: a new mark and, for one second, a watch on which XPJ the process has
 * open for writing. Leaves in `ventana` the number of that save window and in `orden` the mark's number
 * among all those handed out. 0 if there was no mark (nowhere to get random bytes from). */
int exporta_guardando(unsigned char marca[EXP_MARCA], unsigned long *ventana, unsigned long *orden);
/* Keeps watching (every 20 ms for as long as a save window lasts). */
void exporta_observa(void);
void exporta_huella(const void *datos, size_t bytes, unsigned char huella[EXP_HUELLA]);
/* Identity of a file right now. 0 if it could not be examined (and leaves zeros). */
int exporta_fichero(const char *ruta, uint64_t fichero[EXP_FICHERO]);

#ifdef __cplusplus
}
#endif
#endif
