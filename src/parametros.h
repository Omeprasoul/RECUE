/* Parameter table: the only place where it is defined.
 *
 * It is read by the plugin shell (indices, names and what each one does), the skin
 * generator and the test bench. The only parameters that exist are those that some
 * page or some Q-Link binds, plus the four the host automates without a page
 * (Pad, PadTap, Seek and File): every rebuild of the page (42) costs about
 * 2N + 2B queries.
 *
 *   X(id, nombre, oraculo, ve, pone)        one parameter
 *   R(id, nombre, n, oraculo, ve, pone)     n consecutive parameters
 *
 * nombre   the name the host sees (7 characters), the same as in RE:CUE 0.5.1: it is what
 *          the Q-Link shows.
 * oraculo  the RE:CUE 0.5.1 parameter it corresponds to (the first one, for a series),
 *          or -1. With it the skin is generated from the 0.5.1 one and the test bench compares screens.
 * ve       1 if what it shows can change: that is what the view publishes to the host.
 * pone     who writes it.
 *            0  display only: the host never writes it (the skin binds it to an image, a
 *               text or a condition). Its changes can be notified one by one.
 *            1  input: the host writes it (a button, a knob, the wheel, a Q-Link, a
 *               waveform strip, the pad grid or automation) and setParameter does something.
 *            2  input too, but setParameter does nothing with it: the STEMS label, the
 *               barrier that covers the screen during a load and the cursor bar, which the skin
 *               binds to components that can be touched.
 *          The view NEVER notifies the host about an input parameter (audioMasterAutomate): the MPC
 *          aborted twice inside a notification about a parameter that it was itself
 *          writing. What one of those shows is published with a 42.
 *          The test bench checks that this column says the same as the skin.
 *
 * Parameter 0 is inert: it neither shows nor does anything.
 */
#ifndef RECUE_PARAMETROS_H
#define RECUE_PARAMETROS_H

#define PARAMETROS(X, R) \
    X(NADA, "-", -1, 0, 0) \
    /* What the host automates without a page, and the four knobs of program mode. */ \
    X(PAD, "Pad", 0, 0, 1) X(TOQUE, "PadTap", 1, 0, 1) X(SEEK, "Seek", 7, 0, 1) X(FILA, "File", 8, 0, 1) \
    X(START, "Start", 2, 1, 1) X(END, "End", 3, 1, 1) X(LEVEL, "Level", 4, 1, 1) X(TUNE, "Tune", 5, 1, 1) \
    /* Transport and pad settings. HIGH to RELEASE are consecutive, in the order of fx[]. */ \
    X(PLAY, "Play", 6, 1, 1) X(REWIND, "ToStart", 14, 1, 1) X(MONO, "Voices", 70, 1, 1) X(BORRA, "Clear", 71, 1, 1) \
    X(SYNC, "UI only", 92, 1, 1) X(TONO, "UI only", 93, 1, 1) X(GATE, "PadMode", 2344, 1, 1) X(FAVORITO, "Favorit", 1463, 1, 1) \
    X(HIGH, "High", 1457, 1, 1) X(MID, "Mid", 1458, 1, 1) X(LOW, "Low", 1459, 1, 1) X(FILTER, "Filter", 1460, 1, 1) \
    X(ENVELOPE, "Envelop", 94, 1, 1) X(ATTACK, "Attack", 95, 1, 1) X(RELEASE, "Release", 96, 1, 1) \
    X(AUTODETECT, "Autodet", 1408, 1, 1) X(BORRA_TODO, "ClearAl", 1413, 1, 1) \
    X(KEY_MENOS, "Key ste", 1445, 1, 1) X(KEY_MAS, "Key ste", 1446, 1, 1) \
    X(TUNE_MAS, "Tune +", 1449, 1, 1) X(TUNE_MENOS, "Tune -", 1450, 1, 1) \
    R(EMPUJE, "Cue ste", 4, 1418, 1, 1) R(EMPUJE_1S, "Cue 1s", 4, 1439, 1, 1) \
    X(Q_START, "Start", 2371, 1, 1) X(Q_END, "End", 2372, 1, 1) X(Q_TUNE, "Tune", 2373, 1, 1) X(Q_KEY, "Key", 2374, 1, 1) \
    /* The waveform: gestures and readouts. */ \
    X(ZOOM_MENOS, "UI only", 110, 1, 1) X(ZOOM_MAS, "UI only", 111, 1, 1) X(TRACK, "Track", 2328, 1, 1) \
    X(ONDA_CUERPO, "Wave X", 1436, 0, 1) X(ONDA_START, "Wave X", 1437, 0, 1) X(ONDA_END, "Wave X", 1438, 0, 1) \
    X(RUEDA, "Cursor", 1453, 0, 1) X(FOCO, "Cue", 1454, 0, 1) \
    X(EDICION, "WaveVie", 123, 1, 2) X(VISTA, "WaveVie", 126, 1, 0) X(ONDA_LISTA, "WaveRdy", 1456, 1, 0) \
    /* Texts and states that are only read. */ \
    X(MUESTRA, "Info", 25, 1, 0) X(TONALIDAD, "Key", 73, 1, 0) X(BPM, "BPM", 77, 1, 0) \
    X(T_START, "StartTs", 1422, 1, 0) X(T_END, "EndTs", 1423, 1, 0) \
    X(T_KEY, "Key", 1448, 1, 0) X(T_TUNE, "Tune", 1451, 1, 0) X(T_PAD, "Pad", 1452, 1, 0) \
    X(CARGANDO, "Loading", 1375, 1, 2) X(PROGRESO, "Progres", 1400, 1, 0) \
    /* Tempo menu (LIVE). */ \
    X(MENU, "Tempo", 2376, 1, 1) X(MENU_BPM, "BPM", 2377, 1, 0) X(MENU_DETECTA, "Detect", 2378, 0, 1) \
    X(MENU_CIERRA, "Close", 2379, 0, 1) X(MENU_BAJA, "BPM -", 2380, 0, 1) X(MENU_SUBE, "BPM +", 2381, 0, 1) \
    /* Browser. */ \
    X(ABRIR, "Open", 9, 1, 1) X(SUBIR, "Up", 10, 1, 1) X(LISTA_Q, "FileNav", 13, 1, 1) \
    X(ANTERIOR, "Prev", 75, 1, 1) X(SIGUIENTE, "Next", 76, 1, 1) X(PREESCUCHA, "Preview", 1455, 1, 1) \
    X(LISTA, "FileLst", 2329, 0, 1) R(LUGAR, "Locatio", 4, 87, 1, 1) \
    X(RUTA, "Info", 18, 1, 0) X(ESTADO, "Info", 24, 1, 0) X(SELECCION, "Selecte", 78, 1, 0) \
    R(FILA_VISTA, "FileRow", 8, 79, 1, 0) R(FILA_TEXTO, "FileTex", 8, 2330, 1, 0) \
    /* The stems question and notices (Yes also answers the notice and "Stems loaded", as in the 0.5.1 \
     * skin, which does not bind its OK), and the STEMS page: ON, SOLO and LEVEL of each part, consecutive and in that order. */ \
    X(ELECCION, "Choice", 2338, 1, 0) X(SI, "Yes", 2339, 0, 1) X(NO, "No", 2340, 0, 1) \
    X(ARCHIVO_STEM, "FileSte", 2342, 1, 0) X(STEM_PCT, "StemPct", 2343, 1, 0) \
    X(STEM_ON0, "Vocals", 98, 1, 1) X(STEM_ON1, "Melody", 99, 1, 1) X(STEM_ON2, "Bass", 100, 1, 1) X(STEM_ON3, "Drums", 101, 1, 1) \
    X(STEM_SOLO0, "Vocals", 102, 1, 1) X(STEM_SOLO1, "Melody", 103, 1, 1) X(STEM_SOLO2, "Bass", 104, 1, 1) X(STEM_SOLO3, "Drums", 105, 1, 1) \
    X(STEM_NIVEL0, "Vocals", 106, 1, 1) X(STEM_NIVEL1, "Melody", 107, 1, 1) X(STEM_NIVEL2, "Bass", 108, 1, 1) X(STEM_NIVEL3, "Drums", 109, 1, 1) \
    X(STEMS_ESTADO, "GlobalS", 1395, 1, 0) X(STEMS_CARGA, "Reserve", 1398, 1, 2) \
    /* Extras: the five search criteria and the export. The buttons show nothing of their own; the text of
     * the destination path changes and is an input (it is touched to turn the page): it goes in a 42. Its two lines, for
     * a path that does not fit in one text, are at the end of the table. */ \
    X(DET_MIX, "Mix", 2366, 1, 1) X(DET_ATTACKS, "Attacks", 2367, 1, 1) X(DET_LOWS, "Lows", 2368, 1, 1) \
    X(DET_HIGHS, "Highs", 2369, 1, 1) X(DET_TEXTURE, "Texture", 2370, 1, 1) \
    X(X_PROGRAM, "Program", 2354, 0, 1) X(X_TRACK, "Track", 2355, 0, 1) X(X_SI, "Yes", 2356, 0, 1) X(X_NO, "No", 2357, 0, 1) \
    X(X_ESTADO, "Status", 2363, 1, 0) X(X_DIALOGO, "Dialog", 2364, 1, 0) X(X_BOUNCE, "Bounce", 2365, 0, 1) X(X_RUTA, "Path", 2375, 1, 1) \
    /* The pad grid: hit, look and star. */ \
    R(REJILLA, "GridPad", 16, 2312, 0, 1) R(PAD_VISTO, "CueColo", 16, 1379, 1, 0) R(ESTRELLA, "Pad sta", 16, 1464, 1, 0) \
    /* The waveform (replaceable piece, src/onda.h): glyphs, cue backgrounds in pairs, markers and, behind the \
     * glyphs, the gray waveform of the loaded audio. Its four series are consecutive. */ \
    R(GLIFO, "Wave", 416, -1, 1, 0) R(FONDO, "CueBack", 104, -1, 1, 0) R(MARCA, "Marker", 208, -1, 1, 0) \
    R(GRIS, "GrayWav", 208, -1, 1, 0) \
    /* Anything added goes here, at the end, so that no index moves. The two lines of the path of what was \
     * exported (by design): display only. The one that fits in one text stays in X_RUTA. */ \
    X(X_RUTA_1, "Path", -1, 1, 0) X(X_RUTA_2, "Path", -1, 1, 0)

enum {
#define X(id, nombre, oraculo, ve, pone) P_##id,
#define R(id, nombre, n, oraculo, ve, pone) P_##id, P_##id##_FIN = P_##id + (n) - 1,
    PARAMETROS(X, R)
#undef X
#undef R
    P_TOTAL
};

/* Name the host sees. `destino` has room for 8 characters. */
void parametro_nombre(int indice, char *destino);
/* 1 if what it shows can change. */
int parametro_visible(int indice);
/* 1 if setParameter does something with it. */
int parametro_pone(int indice);
/* 1 if it is an input: the host writes it, whether setParameter does anything or not. Those are never notified. */
int parametro_de_entrada(int indice);

#endif
