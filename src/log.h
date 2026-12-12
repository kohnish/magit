#ifndef MAGIT_LOG_H
#define MAGIT_LOG_H

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

/* ========================================================================
 * Logging
 *
 * Configuration (environment variables, read once on first log call):
 *   GIT_HANDLER_LOG_LEVEL  debug | info | warn | error | off   (default: info)
 *   GIT_HANDLER_LOG_FILE   path to append to                    (default: stderr)
 *
 * Every message is formatted into a local buffer and written with a single
 * fwrite(), so lines from the libuv worker threads and the main thread do not
 * interleave. Never log to stdout: it may carry the msgpack stream.
 * ======================================================================== */

typedef enum {
    GH_LOG_LEVEL_DEBUG = 0,
    GH_LOG_LEVEL_INFO,
    GH_LOG_LEVEL_WARN,
    GH_LOG_LEVEL_ERROR,
    GH_LOG_LEVEL_OFF,
} gh_log_level_t;

/* A worker step slower than this is reported at WARN instead of DEBUG. */
#define GH_SLOW_STEP_MS 500

void gh_log(gh_log_level_t level, const char *func, int line,
            const char *fmt, ...);
gh_log_level_t gh_git_err_level(int code);
void gh_log_git_error(gh_log_level_t level, const char *func, int line,
                      int code, const char *fmt, ...);
void gh_log_step(const char *func, int line, const char *name, int rc,
                 uint64_t ms, int optional);
uint64_t gh_now_ms(void);

#define GH_LOG(level, ...) gh_log((level), __func__, __LINE__, __VA_ARGS__)
#define GH_LOG_DEBUG(...)  GH_LOG(GH_LOG_LEVEL_DEBUG, __VA_ARGS__)
#define GH_LOG_INFO(...)   GH_LOG(GH_LOG_LEVEL_INFO,  __VA_ARGS__)
#define GH_LOG_WARN(...)   GH_LOG(GH_LOG_LEVEL_WARN,  __VA_ARGS__)
#define GH_LOG_ERROR(...)  GH_LOG(GH_LOG_LEVEL_ERROR, __VA_ARGS__)

#define GH_LOG_GIT_ERR(code, ...) \
    gh_log_git_error(gh_git_err_level(code), __func__, __LINE__, (code), __VA_ARGS__)
#define GH_LOG_GIT_ERR_AT(level, code, ...) \
    gh_log_git_error((level), __func__, __LINE__, (code), __VA_ARGS__)

/* Log and return when a libgit2 call returned < 0. */
#define GH_CHECK_RET(ret, ...)                     \
    do {                                           \
        if ((ret) < 0) {                           \
            GH_LOG_GIT_ERR((ret), __VA_ARGS__);    \
            return (ret);                          \
        }                                          \
    } while (0)

/* Runs `call`, stores its return value in rc_var, and logs rc + duration.
 * GH_STEP_OPT is for steps whose failure is expected (no stash, short history). */
#define GH_STEP_IMPL(rc_var, name, optional, call)                          \
    do {                                                                    \
        uint64_t t0_ = gh_now_ms();                                         \
        git_error_clear();                                                  \
        (rc_var) = (call);                                                  \
        gh_log_step(__func__, __LINE__, (name), (rc_var), gh_now_ms() - t0_, \
                    (optional));                                            \
    } while (0)
#define GH_STEP(rc_var, name, call)     GH_STEP_IMPL(rc_var, name, 0, call)
#define GH_STEP_OPT(rc_var, name, call) GH_STEP_IMPL(rc_var, name, 1, call)

#endif /* MAGIT_LOG_H */
