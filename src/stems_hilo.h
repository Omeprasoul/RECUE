/* Where and at what priority every thread of the stem separation runs.
 * One place and one call: the stems worker's (stems.c), before using the separator.
 * The separator (src/stems/, the copy from 0.5.1) knows nothing about this: the threads it creates inherit
 * from the worker where they run and their priority, and at the lowest priority its code pins none of them
 * (spleeter_workers.hpp only spreads lanes across cores when the thread is in SCHED_OTHER; and if the
 * system did not grant SCHED_IDLE, it would spread them within the inherited cores, which then do not
 * include core 0). */
#ifndef RECUE_STEMS_HILO_H
#define RECUE_STEMS_HILO_H
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

/* With the minimum priority, cores 0 to 3; without it, cores 1 to 3. */
enum { STEMS_NUCLEO_PRIMERO = 0, STEMS_NUCLEO_SIN_MINIMA = 1, STEMS_NUCLEO_ULTIMO = 3 };

/* Moves the calling thread to the lowest priority in the system (SCHED_IDLE: it only runs when nobody
 * else wants the core) and lets it run on cores 0 to 3. Core 0 is the one of the host's interface thread:
 * it is only used with SCHED_IDLE.
 * If the system does not grant SCHED_IDLE, the thread stays at nice 19 and off core 0, on cores 1 to 3.
 * The threads it creates afterwards inherit both.
 * Returns 1 if it ended up at the minimum priority. */
static inline int stems_hilo_aparta(void)
{
    struct sched_param minima;
    minima.sched_priority = 0;
    int cedida = sched_setscheduler(0, SCHED_IDLE, &minima) == 0;
    if (!cedida) setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
    cpu_set_t donde;
    CPU_ZERO(&donde);
    for (int n = cedida ? STEMS_NUCLEO_PRIMERO : STEMS_NUCLEO_SIN_MINIMA; n <= STEMS_NUCLEO_ULTIMO; ++n) CPU_SET(n, &donde);
    sched_setaffinity(0, sizeof donde, &donde);
    return cedida;
}

#endif
