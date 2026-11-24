#include <git2.h>
#include <git2/sys/errors.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#include "cleanup.h"
#include "common.h"
#include "kstring.h"
#include "log.h"
#include "util.h"

int get_upstream_branch(git_repository *repo, const char *branch_name, kstring_t *out) {
    CLEANUP(cleanup_git_reference) git_reference *branch = NULL;
    CLEANUP(cleanup_git_reference) git_reference *upstream = NULL;
    const char *short_name = NULL;
    int ret;

    ret = git_branch_lookup(&branch, repo, branch_name, GIT_BRANCH_LOCAL);
    GH_CHECK_RET(ret, "git_branch_lookup");            /* ENOTFOUND -> DEBUG */

    ret = git_branch_upstream(&upstream, branch);
    GH_CHECK_RET(ret, "git_branch_upstream");          /* ENOTFOUND -> DEBUG */

    /* Strips "refs/remotes/" or "refs/heads/". The string is owned by
     * `upstream`, so copy it out before the cleanup runs on return. */
    ret = git_branch_name(&short_name, upstream);
    GH_CHECK_RET(ret, "git_branch_name");

    kputs(short_name, out);
    kputc('\n', out);
    return 0;
}
/* git rev-parse --verify --abbrev-ref master@{upstream} */
/* usage: get_upstream_short(repo, "master", out); */


/* git rev-parse --short HEAD
 * Appends "<abbrev-oid>\n" on success. Returns < 0 on unborn HEAD. */
int get_rev_parse_short_head(git_repository *repo, kstring_t *out) {
    CLEANUP(cleanup_git_object) git_object *obj = NULL;
    CLEANUP(cleanup_git_buf)    git_buf sid = GIT_BUF_INIT;
    int ret;

    ret = git_revparse_single(&obj, repo, "HEAD");
    if (ret < 0)
        return ret;

    ret = git_object_short_id(&sid, obj);
    if (ret < 0)
        return ret;

    kputs(sid.ptr, out);
    kputc('\n', out);
    return 0;
}

/* git symbolic-ref <refname>
 * Appends "<target-refname>\n" on success. Returns GIT_ENOTFOUND if the ref
 * doesn't exist or isn't symbolic (git exits 128 in both cases). */
int get_symbolic_ref(git_repository *repo, const char *refname,
                            kstring_t *out) {
    CLEANUP(cleanup_git_reference) git_reference *ref = NULL;
    const char *target;
    int ret;

    ret = git_reference_lookup(&ref, repo, refname);
    GH_CHECK_RET(ret, "git_reference_lookup");   /* ENOTFOUND -> DEBUG */

    if (git_reference_type(ref) != GIT_REFERENCE_SYMBOLIC)
        return GIT_ENOTFOUND;

    /* Owned by ref, so copy it out before ref is freed on return. */
    target = git_reference_symbolic_target(ref);
    if (!target)
        return GIT_ENOTFOUND;

    kputs(target, out);
    kputc('\n', out);
    return 0;
}

/* git symbolic-ref refs/remotes/origin/HEAD */
int get_origin_head(git_repository *repo, kstring_t *out) {
    return get_symbolic_ref(repo, "refs/remotes/origin/HEAD", out);
}
typedef struct {
    uv_loop_t *loop;
    uv_process_t process;
    uv_pipe_t out_pipe;
    uv_pipe_t err_pipe;
    uv_buf_t out_buf;
    uv_buf_t err_buf;
    char out_data[8192];
    char err_data[8192];
    kstring_t *out;
    char err[2048];
    size_t err_len;
    int exit_status;
    int pipes_inited;
    int spawned;
} git_capture_t;

static void git_capture_close_cb(uv_handle_t *handle) {
    (void)handle;
}

static void git_capture_alloc(uv_handle_t *handle, size_t suggested,
                              uv_buf_t *buf) {
    git_capture_t *ctx = handle->data;
    (void)suggested;
    *buf = (handle == (uv_handle_t *)&ctx->out_pipe)
               ? ctx->out_buf
               : ctx->err_buf;
}

static void git_capture_read(uv_stream_t *stream, ssize_t nread,
                             const uv_buf_t *buf) {
    git_capture_t *ctx = stream->data;
    if (nread > 0) {
        if (stream == (uv_stream_t *)&ctx->out_pipe) {
            kputsn(buf->base, (size_t)nread, ctx->out);
        } else {
            size_t copy = sizeof(ctx->err) - 1 - ctx->err_len;
            if (copy > (size_t)nread)
                copy = (size_t)nread;
            memcpy(ctx->err + ctx->err_len, buf->base, copy);
            ctx->err_len += copy;
        }
    } else if (nread == UV_EOF || nread == UV_ECONNRESET) {
        /* Child closed this pipe: all buffered data has been delivered. */
        uv_close((uv_handle_t *)stream, git_capture_close_cb);
    }
}

static void git_capture_exit(uv_process_t *process, int64_t code,
                             int signal) {
    git_capture_t *ctx = process->data;
    ctx->exit_status = signal ? -signal : (int)code;
    /* Only close the process handle here.  The pipes are closed by
     * git_capture_read once their buffered output has been drained,
     * otherwise data written just before exit would be lost. */
    uv_close((uv_handle_t *)&ctx->process, git_capture_close_cb);
}

int run_git_capture(git_repository *repo, kstring_t *out,
                           char **argv) {
    const char *path = git_repository_workdir(repo);
    size_t output_start = out->l;
    git_capture_t *ctx;
    uv_loop_t loop;
    uv_process_options_t options;
    uv_stdio_container_t stdio[3];
    int ret;

    if (!path)
        path = git_repository_path(repo);
    if (!path) {
        GH_LOG_ERROR("repository has no path for Git subprocess");
        return -1;
    }

    ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        GH_LOG_ERROR("calloc failed for git subprocess context");
        return -1;
    }
    ctx->out = out;

    if (uv_loop_init(&loop) < 0) {
        GH_LOG_ERROR("uv_loop_init failed");
        free(ctx);
        return -1;
    }
    ctx->loop = &loop;

    if (uv_pipe_init(&loop, &ctx->out_pipe, 0) < 0 ||
        uv_pipe_init(&loop, &ctx->err_pipe, 0) < 0) {
        GH_LOG_ERROR("uv_pipe_init failed");
        goto fail;
    }
    ctx->pipes_inited = 1;
    ctx->out_pipe.data = ctx;
    ctx->err_pipe.data = ctx;
    ctx->out_buf = uv_buf_init(ctx->out_data, sizeof(ctx->out_data));
    ctx->err_buf = uv_buf_init(ctx->err_data, sizeof(ctx->err_data));

    memset(&options, 0, sizeof(options));
    options.file = argv[0];
    options.args = argv;
    options.cwd = (char *)path;
    options.exit_cb = git_capture_exit;
    options.stdio_count = 3;
    stdio[0].flags = UV_IGNORE;
    stdio[1].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[1].data.stream = (uv_stream_t *)&ctx->out_pipe;
    stdio[2].flags = UV_CREATE_PIPE | UV_WRITABLE_PIPE;
    stdio[2].data.stream = (uv_stream_t *)&ctx->err_pipe;
    options.stdio = stdio;

    if (uv_spawn(&loop, &ctx->process, &options) < 0) {
        GH_LOG_ERROR("uv_spawn(%s) failed", argv[0]);
        goto fail;
    }
    ctx->spawned = 1;
    ctx->process.data = ctx;

    if (uv_read_start((uv_stream_t *)&ctx->out_pipe, git_capture_alloc,
                      git_capture_read) < 0 ||
        uv_read_start((uv_stream_t *)&ctx->err_pipe, git_capture_alloc,
                      git_capture_read) < 0) {
        GH_LOG_ERROR("uv_read_start failed for git subprocess");
        uv_process_kill(&ctx->process, SIGTERM);
        goto fail;
    }

    uv_run(&loop, UV_RUN_DEFAULT);

    ctx->err[ctx->err_len] = '\0';
    if (ctx->exit_status != 0) {
        if (out->s) {
            out->l = output_start;
            out->s[output_start] = '\0';
        }
        GH_LOG_DEBUG("Git subprocess failed (status=%d): %s",
                     ctx->exit_status, ctx->err);
        ret = -1;
    } else {
        ret = 0;
    }

    free(ctx);
    uv_loop_close(&loop);
    return ret;

fail:
    /* Close only handles that were actually initialized. */
    if (ctx->spawned)
        uv_close((uv_handle_t *)&ctx->process, git_capture_close_cb);
    if (ctx->pipes_inited) {
        uv_close((uv_handle_t *)&ctx->out_pipe, git_capture_close_cb);
        uv_close((uv_handle_t *)&ctx->err_pipe, git_capture_close_cb);
    }
    uv_run(&loop, UV_RUN_DEFAULT);
    free(ctx);
    uv_loop_close(&loop);
    return -1;
}
kstring_t *git_version_create(void) {
    int major, minor, rev;
    kstring_t *out = str_create(NULL, 0);
    char version[64];
    git_libgit2_version(&major, &minor, &rev);
    snprintf(version, sizeof(version), "git version %d.%d.%d", major, minor, rev);
    kputs(version, out);
    return out;
}
int git_rev_head(git_repository *repo, char result_buf[GIT_OID_MAX_HEXSIZE + 1]) {
    git_reference *head = NULL;
    int error = git_repository_head(&head, repo);
    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_repository_head");
        return error;
    }
    const git_oid *oid = git_reference_target(head);
    if (oid == NULL) {
        GH_LOG_ERROR("HEAD reference %s has no direct target", git_reference_name(head));
        git_reference_free(head);
        return -1;
    }
    git_oid_tostr(result_buf, GIT_OID_MAX_HEXSIZE + 1, oid);
    git_reference_free(head);
    return 0;
}

/* git rev-parse --verify <full-refname>
 * Appends "<oid>\n" on success; returns GIT_ENOTFOUND if the ref doesn't exist. */
int get_ref_oid(git_repository *repo, const char *refname, kstring_t *out) {
    git_oid oid;
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    int ret;

    ret = git_reference_name_to_id(&oid, repo, refname);
    GH_CHECK_RET(ret, "git_reference_name_to_id");   /* ENOTFOUND -> DEBUG */

    git_oid_tostr(hex, sizeof(hex), &oid);
    kputs(hex, out);
    kputc('\n', out);
    return 0;
}

