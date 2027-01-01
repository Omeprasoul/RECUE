/* Stretching and transposition (Signalsmith Stretch), in chunks and resumable. */
#ifndef RECUE_WARP_H
#define RECUE_WARP_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef int (*WarpEscribe)(void *destino, size_t primero, size_t cuenta, const float *pcm);

/* Output frames for `frames` source frames at that duration ratio (0.5 to 2). */
int warp_longitud(size_t frames, double relacion, size_t *salida);
/* Advances the stretch until `meta` frames are written. Creates the cursor the first time.
 * 0 on success; −2 out of memory; −6 if the result is not finite or could not be written. */
int warp_paso(void **cursor, const float *pcm, size_t inicio, size_t frames, size_t longitud,
              int semitonos, double relacion, size_t meta, WarpEscribe escribe, void *destino);
void warp_destruye(void *cursor);

#ifdef __cplusplus
}
#endif
#endif
