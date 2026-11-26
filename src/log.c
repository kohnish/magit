#include <git2.h>
#include <git2/sys/errors.h>
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <uv.h>
#include "platform.h"
#include "log.h"

static gh_log_level_t g_log_level = GH_LOG_LEVEL_INFO;
static FILE *g_log_fp = NULL; /* NULL means stderr */
static atomic_int g_log_state = 0; /* 0=uninit, 1=initializing, 2=done */

static const char *gh_log_level_name(gh_log_level_t level) {
    switch (level) {
    case GH_LOG_LEVEL_DEBUG: return "DEBUG";
    case GH_LOG_LEVEL_INFO:  return "INFO";
    case GH_LOG_LEVEL_WARN:  return "WARN";
    case GH_LOG_LEVEL_ERROR: return "ERROR";
    default:                 return "?";
    }
}

static gh_log_level_t gh_log_parse_level(const char *s, gh_log_level_t fallback) {
    if (!s)
        return fallback;
    if (strcasecmp(s, "debug") == 0)
        return GH_LOG_LEVEL_DEBUG;
    if (strcasecmp(s, "info") == 0)
        return GH_LOG_LEVEL_INFO;
    if (strcasecmp(s, "warn") == 0 || strcasecmp(s, "warning") == 0)
        return GH_LOG_LEVEL_WARN;
    if (strcasecmp(s, "error") == 0)
        return GH_LOG_LEVEL_ERROR;
    if (strcasecmp(s, "off") == 0 || strcasecmp(s, "none") == 0)
        return GH_LOG_LEVEL_OFF;
    return fallback;
}

static void gh_log_init_once(void) {
    const char *path = getenv("GIT_HANDLER_LOG_FILE");

    g_log_level = gh_log_parse_level(getenv("GIT_HANDLER_LOG_LEVEL"), g_log_level);

    if (path && *path) {
        FILE *fp = fopen(path, "a");
        if (fp) {
            setvbuf(fp, NULL, _IOLBF, 0);
            g_log_fp = fp;
        } else {
            fprintf(stderr, "git_handler: cannot open log file '%s': %s\n",
                    path, strerror(errno));
        }
    }
}

/* One-shot init without pthreads: first caller initializes, others
 * spin until done.  The critical section is a getenv/fopen — tiny. */
static void gh_log_ensure_init(void) {
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit(&g_log_state, &expected, 1,
                                                memory_order_acq_rel,
                                                memory_order_relaxed)) {
        gh_log_init_once();
        atomic_store_explicit(&g_log_state, 2, memory_order_release);
    } else {
        while (atomic_load_explicit(&g_log_state, memory_order_acquire) != 2)
            ;
    }
}

void gh_log(gh_log_level_t level, const char *func, int line,
                   const char *fmt, ...) __attribute__((format(printf, 4, 5)));

void gh_log(gh_log_level_t level, const char *func, int line,
                   const char *fmt, ...) {
    char msg[1024];
    char buf[1280];
    char ts[16];
    struct timespec now;
    struct tm tm;
    va_list ap;
    int n;

    gh_log_ensure_init();
    if (level < g_log_level)
        return;

    clock_gettime(CLOCK_REALTIME, &now);
    gh_localtime_r(&now.tv_sec, &tm);
    strftime(ts, sizeof(ts), "%H:%M:%S", &tm);

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    n = snprintf(buf, sizeof(buf), "%s.%03ld [%-5s] [%lu] %s:%d: %s\n",
                 ts, now.tv_nsec / 1000000L, gh_log_level_name(level),
                 (unsigned long)uv_thread_self(), func, line, msg);
    if (n < 0)
        return;
    if ((size_t)n >= sizeof(buf)) {   /* truncated: keep the trailing newline */
        n = (int)sizeof(buf) - 1;
        buf[n - 1] = '\n';
    }
    fwrite(buf, 1, (size_t)n, g_log_fp ? g_log_fp : stderr);
}

/* "Not found" and "unborn branch" are normal outcomes for many lookups
 * (no stash, no upstream, fresh repo), so they log at DEBUG, not ERROR. */
gh_log_level_t gh_git_err_level(int code) {
    return (code == GIT_ENOTFOUND || code == GIT_EUNBORNBRANCH)
               ? GH_LOG_LEVEL_DEBUG
               : GH_LOG_LEVEL_ERROR;
}

void gh_log_git_error(gh_log_level_t level, const char *func, int line,
                             int code, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

/* Logs "<what> failed: code=N: <libgit2 message>". Call it BEFORE
 * git_error_clear(), otherwise the message is gone. */
void gh_log_git_error(gh_log_level_t level, const char *func, int line,
                             int code, const char *fmt, ...) {
    const git_error *err = git_error_last();
    char what[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(what, sizeof(what), fmt, ap);
    va_end(ap);

    gh_log(level, func, line, "%s failed: code=%d: %s", what, code,
           (err && err->message) ? err->message : "no libgit2 error message");
}


/* ---- per-step timing for the worker ---- */

uint64_t gh_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void gh_log_step(const char *func, int line, const char *name, int rc,
                        uint64_t ms, int optional) {
    int slow = ms >= GH_SLOW_STEP_MS;
    gh_log_level_t level = GH_LOG_LEVEL_DEBUG;

    if ((rc != 0 && !optional) || slow)
        level = GH_LOG_LEVEL_WARN;
    gh_log(level, func, line, "step %s: rc=%d in %" PRIu64 " ms%s", name, rc, ms,
           slow ? " (slow)" : "");
}
