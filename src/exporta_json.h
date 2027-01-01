/* JSON for the export: the library RE:CUE 0.5.1 uses to read the project and write the pattern
 * and the Bounce XPJ (third_party/nlohmann). Only the units that read or write JSON include it. */
#ifndef RECUE_EXPORTA_JSON_H
#define RECUE_EXPORTA_JSON_H
/* The parser calls these two functions in base 10 only. They are linked against the long-standing decimal
 * conversion of each MPC's glibc, not the C23 one, which does not exist there. As in RE:CUE 0.5.1. */
#if defined(__arm__)
__asm__(".symver __isoc23_strtoll,strtoll@GLIBC_2.4\n.symver __isoc23_strtoull,strtoull@GLIBC_2.4");
#elif defined(__aarch64__)
__asm__(".symver __isoc23_strtoll,strtoll@GLIBC_2.17\n.symver __isoc23_strtoull,strtoull@GLIBC_2.17");
#endif
#include "exporta_interno.h"
#include "nlohmann/json.hpp"

namespace exporta {
/* The grid of a track in an already-read sequence, and its written pattern. */
Rejilla rejilla_de_secuencia(const nlohmann::json &secuencia, double bpm, const Pista &pista);
}
#endif
