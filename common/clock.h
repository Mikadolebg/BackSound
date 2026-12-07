#ifndef BACKSOUND_CLOCK_H
#define BACKSOUND_CLOCK_H

#include <time.h>

/* A clock that only goes forward, for delays and timeouts. The console's
   clock_gettime is libkernel's, which takes FreeBSD's clock numbers, while
   the OpenOrbis headers give CLOCK_MONOTONIC Linux's number, 1: FreeBSD's
   CLOCK_VIRTUAL, the process's own CPU time, which hardly moves while it
   waits (a held key never repeated, a timeout never came). FreeBSD's
   CLOCK_MONOTONIC is 4. */
#ifdef BS_PS4
#define BS_CLOCK_MONOTONIC 4
#else
#define BS_CLOCK_MONOTONIC CLOCK_MONOTONIC
#endif

/* Milliseconds since some fixed point. */
static inline long long clock_now_ms(void)
{
    struct timespec ts;
    if(clock_gettime(BS_CLOCK_MONOTONIC, &ts) != 0)
        clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#endif
