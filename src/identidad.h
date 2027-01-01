/* Identity of the instrument: the only place where it is defined.
 * Used by the VST descriptor, the state, the export and Bounce. */
#ifndef RECUE_IDENTIDAD_H
#define RECUE_IDENTIDAD_H

#define RECUE_UID_TEXTO "RcR1"
#define RECUE_UID 0x52635231            /* 'RcR1' */
/* The name decides the package folder: the MPC looks for the skin in "<vendor> - VST - <name>",
 * without the characters it does not allow in a file name (":" among them). With "RE:CUE" that is
 * "OMEPRASOUL - VST - RECUE", the same folder as RE:CUE 0.5.1: the final package takes its place
 * (by design). The UID and the working folder are still its own. */
#define RECUE_NOMBRE "RE:CUE"
#define RECUE_FABRICANTE "OMEPRASOUL"
#define RECUE_VERSION 110               /* 1.1.0 */
#define RECUE_VERSION_ESTADO 3          /* format of the saved state: version 3 adds the stamp of each save */
/* Its own folder on the MPC's internal storage, for the working files. */
#define RECUE_CARPETA "RECUE R"

#ifdef RECUE_DIAG
/* The diagnostic build (diag.h) is a different instrument: it lives alongside the product one without
 * sharing projects or folders with it. It is a test-bench build and is never the product.
 * Each test package that is delivered carries its number (r1, r2, r3…) in the name, in the package
 * folder and in the working folder: the MPC finds a project's plugin by the path of its
 * library, so with different folders several can be installed side by side, and with a working folder
 * of its own none of them sweeps or deletes another one's files. The UID does not change. */
#undef RECUE_UID_TEXTO
#undef RECUE_UID
#undef RECUE_NOMBRE
#undef RECUE_CARPETA
#define RECUE_UID_TEXTO "RcRd"
#define RECUE_UID 0x52635264            /* 'RcRd' */
#define RECUE_NOMBRE "RE:CUE r8"
#define RECUE_CARPETA "RECUE r8"
#endif

#endif
