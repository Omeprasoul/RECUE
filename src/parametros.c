/* Name and class of each parameter, taken from the single table (parametros.h). */
#include "parametros.h"
#include <stdio.h>

void parametro_nombre(int indice, char *destino)
{
#define X(id, nombre, oraculo, ve, pone) if (indice == P_##id) { snprintf(destino, 8, "%s", nombre); return; }
#define R(id, nombre, n, oraculo, ve, pone) if (indice >= P_##id && indice <= P_##id##_FIN) { snprintf(destino, 8, "%s", nombre); return; }
    PARAMETROS(X, R)
#undef X
#undef R
    destino[0] = 0;
}

int parametro_visible(int indice)
{
#define X(id, nombre, oraculo, ve, pone) if (indice == P_##id) return ve;
#define R(id, nombre, n, oraculo, ve, pone) if (indice >= P_##id && indice <= P_##id##_FIN) return ve;
    PARAMETROS(X, R)
#undef X
#undef R
    return 0;
}

int parametro_pone(int indice)
{
#define X(id, nombre, oraculo, ve, pone) if (indice == P_##id) return (pone) == 1;
#define R(id, nombre, n, oraculo, ve, pone) if (indice >= P_##id && indice <= P_##id##_FIN) return (pone) == 1;
    PARAMETROS(X, R)
#undef X
#undef R
    return 0;
}

int parametro_de_entrada(int indice)
{
#define X(id, nombre, oraculo, ve, pone) if (indice == P_##id) return (pone) != 0;
#define R(id, nombre, n, oraculo, ve, pone) if (indice >= P_##id && indice <= P_##id##_FIN) return (pone) != 0;
    PARAMETROS(X, R)
#undef X
#undef R
    return 0;
}
