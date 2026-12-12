#ifndef MAGIT_PLATFORM_H
#define MAGIT_PLATFORM_H

#include <stdlib.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h> /* ntohl */
#else
#include <arpa/inet.h>
#include <unistd.h>
#endif

/* setenv(3) vs _putenv_s; callers must check getenv() themselves when
 * they need "only if unset" semantics. */
static inline int gh_setenv(const char *name, const char *value) {
#ifdef _WIN32
    return _putenv_s(name, value);
#else
    return setenv(name, value, 1);
#endif
}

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
