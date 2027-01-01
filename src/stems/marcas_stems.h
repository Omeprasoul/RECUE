/* Flags with which RE:CUE 0.5.1 compiles its separator (per the 0.5.1 sources, unit
 * final_onnx), in addition to the common ones in analisis/marcas.h. They are included ahead of the unit.
 * A single difference from RE:CUE 0.5.1: it does not carry BLOCKS_METER, because the meter reading (Beat This)
 * is already ported in src/metro.cpp; without that flag the separator loads ONNX Runtime with its own
 * loader, which is the same code. No arithmetic changes. */
#ifndef RECUE_STEMS_MARCAS_H
#define RECUE_STEMS_MARCAS_H
#include "marcas.h"
#define FINAL_SPLEETER 1
#define FINAL_SPLEETER2 1
#define FINAL_SPLEETER4 1
#define SPLEETER_PARALLEL_LOAD 1
#if defined(__arm__)
#define FINAL_ARCH "arm32"
#elif defined(__aarch64__)
#define FINAL_ARCH "arm64"
#else
#define FINAL_ARCH "nativo"
#endif
#endif
