#ifndef RECUE_FFT_RADIX2_H
#define RECUE_FFT_RADIX2_H
#include <stddef.h>
/* The Hann window and the radix-2 FFT used by the key detection and the tempo review. They are the two functions
 * of RE:CUE 0.5.1, untouched: the results come out bit for bit. Interleaved complex data (re, im). */
int rcu20_hann(size_t n,float *out);
int rcu20_reference_fft(float* interleaved,size_t n);
#endif
