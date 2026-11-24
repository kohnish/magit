#ifndef MAGIT_PLATFORM_H
#define MAGIT_PLATFORM_H

#include <time.h>

/* POSIX localtime_r vs Windows localtime_s (note the swapped arguments). */
static inline struct tm *gh_localtime_r(const time_t *timep,
                                        struct tm *result) {
#ifdef _WIN32
    return localtime_s(result, timep) == 0 ? result : NULL;
#else
    return localtime_r(timep, result);
#endif
}

#endif /* MAGIT_PLATFORM_H */
