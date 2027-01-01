/* What the separator ported from 0.5.1 (src/stems/) calls outside itself.
 *
 * In the 0.5.1 sources these are the timing and memory logs of each separation.
 * Nothing is logged here; the only thing kept is the rule by which the separator
 * decides whether it is short of memory, which chooses how many blocks it holds at once. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void rc2_job_begin(void) {}
void rc2_engine_begin(void) {}
void rc2_engine_end(void) {}
void rc2_block_done(void) {}
void rc5_first_region(void) {}
void rc5_writer_times(unsigned long long io, unsigned long long espera, unsigned long long vaciado)
{
    (void)io; (void)espera; (void)vaciado;
}
void rc7_memory(const char *ruta, const char *suceso, size_t frames, size_t pesos, size_t arena, size_t dsp, size_t cola)
{
    (void)ruta; (void)suceso; (void)frames; (void)pesos; (void)arena; (void)dsp; (void)cola;
}

/* Ported from the 0.5.1 sources, as is: available system memory against what 0.5.1
 * reserves for playing (its two variant budgets, another copy of the recording and the windows
 * of 16 voices and the preview). */
static long proc_kib7(const char *file, const char *field)
{
    FILE *f = fopen(file, "r");
    if (!f) return -1;
    char line[256];
    long value = -1;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(field);
        if (strncmp(line, field, len)) continue;
        const char *p = line + len;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p >= '0' && *p <= '9') {
            value = 0;
            while (*p >= '0' && *p <= '9') value = value * 10 + (*p++ - '0');
        }
        break;
    }
    fclose(f);
    return value;
}

int rc7_pressure(size_t original)
{
    long available = proc_kib7("/proc/meminfo", "MemAvailable:");
    size_t reserve = (104u + 64u) * 1048576u + original + 86u * 131080u;
    return available < 0 || (uint64_t)available * 1024 < reserve;
}
