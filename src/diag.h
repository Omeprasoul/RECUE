/* Crash diagnostics. It only exists in the diagnostic build (RECUE_DIAG), which is a
 * test-bench build: it never goes into the product package. Without
 * RECUE_DIAG all of this is empty macros and diag.c leaves nothing in the binary.
 *
 * What it does: it keeps the last 512 events in memory (gestures, setters, MIDI events, dispatches and
 * our calls to the host, writing nothing to disk) and, if the process crashes, it leaves in a file the
 * signal, the address, the program counter, the glibc message if glibc was the one that aborted, the stack (who
 * each return address belongs to: us, the program or libc) and that ring; then it hands the
 * signal back to whoever had it before.
 *
 * Each recorded dispatch says where it comes from: inside our idle, from the audio thread or inside
 * a call of ours to the host that has not returned (and which one). What the host reads, writes or dispatches
 * inside a call of ours is counted separately. */
#ifndef RECUE_DIAG_H
#define RECUE_DIAG_H

#ifdef RECUE_DIAG
#include <stdint.h>

struct Estado;
enum { DIAG_SETTER = 1, DIAG_MIDI, DIAG_EVENTO, DIAG_DESPACHO, DIAG_HOST, DIAG_REENTRADA };

void diag_instala(const struct Estado *estado);     /* when the instance is created and on every open */
void diag_apunta(unsigned clase, int32_t a, uint32_t b);
void diag_setter(int32_t indice, float valor);
void diag_eventos(const void *eventos);             /* the VstEvents of one block */
void diag_despacho(int32_t op);
void diag_audio(int dentro);                        /* on entering and on leaving process */
void diag_idle(int dentro);
void diag_host(int32_t op, int32_t indice);         /* before calling the host; -1 on return */
void diag_lectura(void);                            /* on every getParameter */

#define DIAG_INSTALA(estado) diag_instala(estado)
#define DIAG_SETTER(indice, valor) diag_setter(indice, valor)
#define DIAG_EVENTOS(eventos) diag_eventos(eventos)
#define DIAG_DESPACHO(op) diag_despacho(op)
#define DIAG_AUDIO(dentro) diag_audio(dentro)
#define DIAG_IDLE(dentro) diag_idle(dentro)
#define DIAG_HOST(op, indice) diag_host(op, indice)
#define DIAG_LECTURA() diag_lectura()
#else
#define DIAG_INSTALA(estado) ((void)0)
#define DIAG_SETTER(indice, valor) ((void)0)
#define DIAG_EVENTOS(eventos) ((void)0)
#define DIAG_DESPACHO(op) ((void)0)
#define DIAG_AUDIO(dentro) ((void)0)
#define DIAG_IDLE(dentro) ((void)0)
#define DIAG_HOST(op, indice) ((void)0)
#define DIAG_LECTURA() ((void)0)
#endif

#endif
