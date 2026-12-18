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
#include "msgpack_handler.h"
#include "ops.h"
#include "repo.h"
#include "util.h"

/* Parallel task pattern - each task runs as its own uv_work_t with its
 * own repo handle.  OWNER points back at the enclosing request so the
 * after-work callback (always on the loop thread) can count completions. */
typedef struct {
    const char *repo_path;
    int (*task_fn)(git_repository *, kstring_t *, void *);
    kstring_t *out;
    void *arg;
    const char *name;
    int optional;
    int result;
    uint64_t duration_ms;
    void *owner;
} parallel_task_t;

#define BUNDLE_TASK_COUNT 19

typedef struct {
    uv_work_t req;              /* phase-2 work; after_git_root is its callback */
    uv_work_t works[BUNDLE_TASK_COUNT];
    parallel_task_t tasks[BUNDLE_TASK_COUNT];
    int pending;
    int queue_failed;
    uv_loop_t *loop;
    uint64_t id;
    kstring_t *pwd;
    kstring_t *repo_path;
    kstring_t *dot_git_dir;
    kstring_t *root;
    kstring_t *rev_head;
    kstring_t *list_z;
    kstring_t *branch;
    kstring_t *upstream_branch;
    kstring_t *head_log_line;
    kstring_t *subj;
    kstring_t *upstream_subj;
    kstring_t *tag_desc;
    kstring_t *opt_tag_desc_head;
    kstring_t *version;
    kstring_t *worktree_porcelain;
    kstring_t *config_status_show_untracked_files;
    kstring_t *status;
    kstring_t *diff;
    kstring_t *staged;
    uint64_t is_bare;
    kstring_t *stash;
    kstring_t *branches;
    kstring_t *revision_by_idx;
    kstring_t *logs;
    kstring_t *rev_short_head;
    kstring_t *tag_master;
    kstring_t *tag_origin_master;
    kstring_t *origin_head;
    kstring_t *tag_origin_head;
    kstring_t *upstream_branch_master;
    int result;
} git_root_req_T;
static void bundle_req_cleanup(git_root_req_T **req) {
    if (req && *req) {
        if ((*req)->pwd) {
            free((*req)->pwd->s);
            free((*req)->pwd);
        }
        if ((*req)->repo_path) {
            free((*req)->repo_path->s);
            free((*req)->repo_path);
        }
        if ((*req)->dot_git_dir) {
            free((*req)->dot_git_dir->s);
            free((*req)->dot_git_dir);
        }
        if ((*req)->root) {
            free((*req)->root->s);
            free((*req)->root);
        }
        if ((*req)->rev_head) {
            free((*req)->rev_head->s);
            free((*req)->rev_head);
        }
        if ((*req)->list_z) {
            free((*req)->list_z->s);
            free((*req)->list_z);
        }
        if ((*req)->branch) {
            free((*req)->branch->s);
            free((*req)->branch);
        }
        if ((*req)->upstream_subj) {
            free((*req)->upstream_subj->s);
            free((*req)->upstream_subj);
        }
        if ((*req)->version) {
            free((*req)->version->s);
            free((*req)->version);
        }
        if ((*req)->subj) {
            free((*req)->subj->s);
            free((*req)->subj);
        }
        if ((*req)->opt_tag_desc_head) {
            free((*req)->opt_tag_desc_head->s);
            free((*req)->opt_tag_desc_head);
        }
        if ((*req)->worktree_porcelain) {
            free((*req)->worktree_porcelain->s);
            free((*req)->worktree_porcelain);
        }
        if ((*req)->config_status_show_untracked_files) {
            free((*req)->config_status_show_untracked_files->s);
            free((*req)->config_status_show_untracked_files);
        }
        if ((*req)->status) {
            free((*req)->status->s);
            free((*req)->status);
        }
        if ((*req)->diff) {
            free((*req)->diff->s);
            free((*req)->diff);
        }
        if ((*req)->staged) {
            free((*req)->staged->s);
            free((*req)->staged);
        }
        if ((*req)->stash) {
            free((*req)->stash->s);
            free((*req)->stash);
        }
        if ((*req)->branches) {
            free((*req)->branches->s);
            free((*req)->branches);
        }
        if ((*req)->revision_by_idx) {
            free((*req)->revision_by_idx->s);
            free((*req)->revision_by_idx);
        }
        if ((*req)->upstream_branch) {
            free((*req)->upstream_branch->s);
            free((*req)->upstream_branch);
        }
        if ((*req)->head_log_line) {
            free((*req)->head_log_line->s);
            free((*req)->head_log_line);
        }
        if ((*req)->tag_desc) {
            free((*req)->tag_desc->s);
            free((*req)->tag_desc);
        }
        if ((*req)->logs) {
            free((*req)->logs->s);
            free((*req)->logs);
        }
        free(*req);
    }
};

#define GIT_ROOT_REQUEST_CLEANUP __attribute__((cleanup(bundle_req_cleanup)))

/* ---- cmd=1 bundle: staged uv_work fan-out (no pthreads) ----
 *
 * Phase 1: BUNDLE_TASK_COUNT independent task_* getters each run as
 *          their own uv_work_t on the libuv threadpool; each opens its
 *          own git_repository (libgit2 objects aren't shareable across
 *          threads).  bundle_task_after always runs on the loop thread
 *          and counts down data->pending; the last completion queues
 *          phase 2.
 * Phase 2: one uv_work runs the dependent lookups sequentially
 *          (rev-head, branch, upstream, upstream-subj, head-log-line,
 *          gating) on a single repo handle; after_git_root then
 *          assembles and sends the magit_res_T response.
 */

static void bundle_task_worker(uv_work_t *req) {
    parallel_task_t *task = req->data;
    uint64_t t0 = gh_now_ms();
    git_repository *repo = NULL;

    int open_ret = git_repository_open_ext(&repo, task->repo_path, 0, NULL);
    if (open_ret < 0) {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, open_ret,
                          "git_repository_open_ext(%s) in bundle task",
                          task->repo_path);
        task->result = open_ret;
        task->duration_ms = gh_now_ms() - t0;
        return;
    }

    git_error_clear();
    task->result = task->task_fn(repo, task->out, task->arg);
    git_repository_free(repo);

    task->duration_ms = gh_now_ms() - t0;
}

static void bundle_phase2_worker(uv_work_t *req);
static void bundle_phase2_queue(git_root_req_T *data);
static void after_git_root(uv_work_t *req, int status);

static void bundle_task_after(uv_work_t *req, int status) {
    parallel_task_t *task = req->data;
    git_root_req_T *data = task->owner;
    if (status != 0) {
        GH_LOG_ERROR("request %" PRIu64 ": bundle task %s did not complete: %s (%d)",
                     data->id, task->name, uv_strerror(status), status);
        task->result = -1;
    }
    gh_log_step(__func__, __LINE__, task->name, task->result,
                task->duration_ms, task->optional);
    if (--data->pending == 0) {
        if (data->queue_failed) {
            msgpack_handler_send_error(data->id, "failed to queue request");
            bundle_req_cleanup(&data);
            return;
        }
        bundle_phase2_queue(data);
    }
}

static void bundle_phase2_queue(git_root_req_T *data) {
    uv_loop_t *loop = data->loop;
    int ret = uv_queue_work(loop, &data->req, bundle_phase2_worker,
                            after_git_root);
    if (ret == 0) {
        xfer(data); /* until after_git_root */
    } else {
        GH_LOG_ERROR("request %" PRIu64 ": phase-2 uv_queue_work failed: %s (%d)",
                     data->id, uv_strerror(ret), ret);
        msgpack_handler_send_error(data->id, "failed to queue request");
        bundle_req_cleanup(&data);
    }
}

/* Sequential dependent lookups on one repo handle. */
static void bundle_phase2_worker(uv_work_t *req) {
    git_root_req_T *data = req->data;
    const uint64_t id = data->id;
    const uint64_t t_start = gh_now_ms();
    git_repository *repo = NULL;

    GH_LOG_DEBUG("request %" PRIu64 ": phase-2 worker started", id);

    int open_ret = git_repository_open_ext(&repo, data->repo_path->s, 0, NULL);
    if (open_ret < 0) {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, open_ret,
                          "git_repository_open_ext(%s)", data->repo_path->s);
        return; /* result stays -1 */
    }

    /* Load commit-graph for fast history queries */
    repo_load_commit_graph(repo);

#define BUNDLE_STEP(name, task_fn, out, arg, opt) \
    ({ \
        uint64_t t0_ = gh_now_ms(); \
        git_error_clear(); \
        int ret_ = task_fn(repo, out, arg); \
        gh_log_step(__func__, __LINE__, name, ret_, gh_now_ms() - t0_, opt); \
        ret_; \
    })

    const char *root = git_repository_workdir(repo);
    char oid_str[GIT_OID_MAX_HEXSIZE + 1];

    int rev_ret = BUNDLE_STEP("rev_head", task_rev_head, NULL, oid_str, 0);

    data->is_bare = git_repository_is_bare(repo) ? 1 : 0;

    /* Tasks that depend on branch */
    int branch_ret = BUNDLE_STEP("symbolic_ref_short_head",
                                 task_symbolic_ref_short_head,
                                 data->branch, NULL, 1);
    if (branch_ret != 0)
        GH_LOG_DEBUG("request %" PRIu64 ": no current branch (detached HEAD?) rc=%d, "
                     "branch left empty", id, branch_ret);

    /* Tasks that depend on upstream_branch */
    int upstream_branch_ret = -1;
    if (branch_ret == 0) {
        upstream_branch_ret = BUNDLE_STEP("branch_upstream_name",
                                          task_branch_upstream_name,
                                          data->upstream_branch,
                                          data->branch->s, 1);
        if (upstream_branch_ret != 0)
            GH_LOG_DEBUG("request %" PRIu64 ": branch '%s' has no upstream rc=%d",
                         id, data->branch->s, upstream_branch_ret);
    } else {
        GH_LOG_DEBUG("request %" PRIu64 ": skipping upstream lookup, no current branch", id);
    }

    /* Tasks that depend on upstream_subj */
    int upstream_subj_ret = -1;
    if (upstream_branch_ret == 0) {
        char target_str[] = "refs/remotes/";
        STR_CLEANUP kstring_t *target = str_create(target_str, sizeof(target_str) - 1);
        kputs(data->upstream_branch->s, target);
        upstream_subj_ret = BUNDLE_STEP("upstream_subj", task_upstream_subj,
                                        data->upstream_subj, target->s, 1);
    }

    parallel_task_t *t = data->tasks;
    int tag_desc_ret = t[2].result;
    int opt_tag_desc_head_ret = t[3].result;
    int worktree_porcelain_ret = t[4].result;
    int config_status_show_untracked_files_ret = t[5].result;
    int list_z_ret = t[0].result;
    int subj_ret = t[1].result;
    int status_ret = t[6].result;
    int diff_ret = t[7].result;
    int staged_ret = t[8].result;
    int branches_ret = t[10].result;
    int logs_ret = t[12].result;

    if (tag_desc_ret != 0) {
        /* `git describe --tags` fails when no tag is reachable. That is not an
         * error for status; tag_desc just stays empty. */
        GH_LOG_DEBUG("request %" PRIu64 ": no tag description (no tags reachable "
                     "from HEAD?) rc=%d, continuing", id, tag_desc_ret);
    }

    if (root && rev_ret == 0 && list_z_ret == 0 && subj_ret == 0 && opt_tag_desc_head_ret == 0 && worktree_porcelain_ret == 0 && config_status_show_untracked_files_ret == 0 && status_ret == 0) {
        data->root = str_create(root, strlen(root) - 1); // trim last slash
        data->rev_head = str_create(oid_str, strlen(oid_str));
        /* `%h %s' like `git log -1 --format="%h %s" HEAD': abbreviated
         * hash, then the subject. */
        git_object *head_obj = NULL;
        int short_id_ret = git_revparse_single(&head_obj, repo, "HEAD");
        if (short_id_ret == 0) {
            git_buf sid = GIT_BUF_INIT;
            if (git_object_short_id(&sid, head_obj) == 0) {
                kputs(sid.ptr, data->head_log_line);
                kputc(' ', data->head_log_line);
                kputs(data->subj->s, data->head_log_line);
            }
            git_buf_dispose(&sid);
            git_object_free(head_obj);
        } else {
            GH_LOG_GIT_ERR(short_id_ret, "git_revparse_single");
            kputs(data->rev_head->s, data->head_log_line);
            kputs(" ", data->head_log_line);
            kputs(data->subj->s, data->head_log_line);
        }
        data->version = git_version_create();
        data->result = 0;
    } else {
        GH_LOG_ERROR("request %" PRIu64 ": incomplete result, no response will be sent: "
                     "root=%s rev_head=%d config_list=%d head_subject=%d "
                     "tag_desc_head=%d worktrees=%d show_untracked=%d status=%d",
                     id, root ? "ok" : "NULL (bare repo?)", rev_ret, list_z_ret, subj_ret,
                     opt_tag_desc_head_ret, worktree_porcelain_ret,
                     config_status_show_untracked_files_ret, status_ret);
    }

    /* Non-gating steps: report failures that are not the expected ones. */
    if (diff_ret != 0 || staged_ret != 0 || branches_ret != 0 || logs_ret != 0)
        GH_LOG_WARN("request %" PRIu64 ": non-fatal step failures: diff=%d staged=%d "
                    "branches=%d log=%d", id, diff_ret, staged_ret, branches_ret, logs_ret);

    git_repository_free(repo);

    GH_LOG_DEBUG("request %" PRIu64 ": phase-2 worker finished, result=%d, total %" PRIu64 " ms",
                 id, data->result, gh_now_ms() - t_start);
#undef BUNDLE_STEP
}

static void after_git_root(uv_work_t *req, int status) {
    GIT_ROOT_REQUEST_CLEANUP git_root_req_T *data = req->data;
    if (status != 0) {
        GH_LOG_ERROR("request %" PRIu64 ": work did not complete: %s (%d)",
                     data->id, uv_strerror(status), status);
        msgpack_handler_send_error(data->id, "worker aborted");
        return;
    }
    GH_LOG_DEBUG("request %" PRIu64 ": after_git_root called, result=%d", data->id, data->result);
    if (data->result < 0) {
        GH_LOG_WARN("request %" PRIu64 ": worker reported failure", data->id);
        msgpack_handler_send_error(data->id, "worker failed");
        return;
    }
    magit_res_T res = {
        .id = data->id,
        .git_root = data->root,
        .rev_head = data->rev_head,
        .list_z = data->list_z,
        .branch = data->branch,
        .upstream_branch = data->upstream_branch,
        .head_log_line = data->head_log_line,
        .upstream_subj = data->upstream_subj,
        .tag_desc = data->tag_desc,
        .opt_tag_desc_head = data->opt_tag_desc_head,
        .version = data->version,
        .worktree_porcelain = data->worktree_porcelain,
        .dot_git_dir = data->dot_git_dir,
        .config_status_show_untracked_files = data->config_status_show_untracked_files,
        .status = data->status,
        .diff = data->diff,
        .staged = data->staged,
        .is_bare = data->is_bare,
        .stash = data->stash,
        .branches = data->branches,
        .revision_by_idx = data->revision_by_idx,
        .logs = data->logs,
        .rev_short_head = data->rev_short_head,
        .tag_master = data->tag_master,
        .tag_origin_master = data->tag_origin_master,
        .origin_head = data->origin_head,
        .tag_origin_head = data->tag_origin_head,
        .upstream_branch_master = data->upstream_branch_master,
    };
    GH_LOG_DEBUG("request %" PRIu64 ": sending response", data->id);
    msgpack_handler_send(&res);
}

int dispatch_queue_status(uv_loop_t *loop, uint64_t id, kstring_t *pwd) {
    /* calloc: the workers may return early, and cleanup must only ever see
     * NULL or valid pointers in the fields it did not get to. */
    GIT_ROOT_REQUEST_CLEANUP git_root_req_T *data = calloc(1, sizeof(*data));
    if (!data) {
        GH_LOG_ERROR("request %" PRIu64 ": calloc(%zu) failed", (uint64_t)id, sizeof(*data));
        msgpack_handler_send_error(id, "out of memory");
        return -1;
    }
    data->pwd = pwd;
    data->id = id;
    data->result = -1;
    data->loop = loop;
    data->req.data = data;
    if (!g_repo) {
        GH_LOG_ERROR("request %" PRIu64 ": no repository is open "
                     "(repo_init not called or failed)", (uint64_t)id);
        msgpack_handler_send_error(id, "no repository open");
        return -1;
    }
    const char *repo_path = git_repository_workdir(g_repo);
    if (!repo_path)
        repo_path = git_repository_path(g_repo);
    if (!repo_path) {
        GH_LOG_ERROR("request %" PRIu64 ": repository has no usable path", (uint64_t)id);
        msgpack_handler_send_error(id, "repository has no usable path");
        return -1;
    }
    data->repo_path = str_create(repo_path, strlen(repo_path));
    if (g_dot_git_dir)
        data->dot_git_dir = str_create(g_dot_git_dir->s, g_dot_git_dir->l);

    /* All output kstrings are created up front; phase-1 tasks fill
     * theirs, phase 2 fills root/rev_head/head_log_line/version and
     * the dependent branch/upstream fields. */
    data->list_z = str_create(NULL, 0);
    data->head_log_line = str_create(NULL, 0);
    data->subj = str_create(NULL, 0);
    data->tag_desc = str_create(NULL, 0);
    data->opt_tag_desc_head = str_create(NULL, 0);
    data->worktree_porcelain = str_create(NULL, 0);
    data->config_status_show_untracked_files = str_create(NULL, 0);
    data->status = str_create(NULL, 0);
    data->diff = str_create(NULL, 0);
    data->staged = str_create(NULL, 0);
    data->stash = str_create(NULL, 0);
    data->branches = str_create(NULL, 0);
    data->revision_by_idx = str_create(NULL, 0);
    data->logs = str_create(NULL, 0);
    data->rev_short_head = str_create(NULL, 0);
    data->tag_master = str_create(NULL, 0);
    data->tag_origin_master = str_create(NULL, 0);
    data->tag_origin_head = str_create(NULL, 0);
    data->origin_head = str_create(NULL, 0);
    data->upstream_branch_master = str_create(NULL, 0);
    data->branch = str_create(NULL, 0);
    data->upstream_branch = str_create(NULL, 0);
    data->upstream_subj = str_create(NULL, 0);

    const char *rp = data->repo_path->s;
    parallel_task_t *tk = data->tasks;
    tk[0]  = (parallel_task_t){rp, task_config_list_z, data->list_z, NULL, "config_list_z", 0, 0, 0, data};
    tk[1]  = (parallel_task_t){rp, task_head_subject, data->subj, NULL, "head_subject", 0, 0, 0, data};
    tk[2]  = (parallel_task_t){rp, task_tag_desc, data->tag_desc, NULL, "tag_desc", 1, 0, 0, data};
    tk[3]  = (parallel_task_t){rp, task_tag_desc_if_match, data->opt_tag_desc_head, NULL, "tag_desc_if_match", 0, 0, 0, data};
    tk[4]  = (parallel_task_t){rp, task_worktrees_porcelain, data->worktree_porcelain, NULL, "worktrees_porcelain", 0, 0, 0, data};
    tk[5]  = (parallel_task_t){rp, task_config_show_untracked, data->config_status_show_untracked_files, NULL, "config_show_untracked_files", 0, 0, 0, data};
    tk[6]  = (parallel_task_t){rp, task_status_porcelain_z, data->status, NULL, "status_porcelain_z", 0, 0, 0, data};
    tk[7]  = (parallel_task_t){rp, task_diff_patch, data->diff, NULL, "diff_patch", 0, 0, 0, data};
    tk[8]  = (parallel_task_t){rp, task_staged, data->staged, NULL, "staged", 0, 0, 0, data};
    tk[9]  = (parallel_task_t){rp, task_stash_oid, data->stash, NULL, "stash_oid", 1, 0, 0, data};
    tk[10] = (parallel_task_t){rp, task_branch_list, data->branches, NULL, "branch_list", 0, 0, 0, data};
    tk[11] = (parallel_task_t){rp, task_rev_parse_verify, data->revision_by_idx, NULL, "rev_parse_verify", 1, 0, 0, data};
    tk[12] = (parallel_task_t){rp, task_log, data->logs, NULL, "log", 0, 0, 0, data};
    tk[13] = (parallel_task_t){rp, task_rev_parse_short_head, data->rev_short_head, NULL, "rev_parse_short_head", 0, 0, 0, data};
    tk[14] = (parallel_task_t){rp, task_tag_master, data->tag_master, NULL, "tag_master", 1, 0, 0, data};
    tk[15] = (parallel_task_t){rp, task_tag_origin_master, data->tag_origin_master, NULL, "tag_origin_master", 1, 0, 0, data};
    tk[16] = (parallel_task_t){rp, task_tag_origin_head, data->tag_origin_head, NULL, "tag_origin_head", 1, 0, 0, data};
    tk[17] = (parallel_task_t){rp, task_origin_head, data->origin_head, NULL, "origin_head", 1, 0, 0, data};
    tk[18] = (parallel_task_t){rp, task_upstream_branch_master, data->upstream_branch_master, NULL, "upstream_branch_master", 1, 0, 0, data};

    GH_LOG_DEBUG("request %" PRIu64 ": queueing git status for pwd=%s", (uint64_t)id,
                 (pwd && pwd->s) ? pwd->s : "(null)");

    /* Fan out phase 1.  pending counts only works that actually
     * queued; a failure marks queue_failed and the last completion
     * reports the error instead of running phase 2. */
    for (int i = 0; i < BUNDLE_TASK_COUNT; i++) {
        data->works[i].data = &data->tasks[i];
        int ret = uv_queue_work(loop, &data->works[i],
                                bundle_task_worker, bundle_task_after);
        if (ret == 0) {
            data->pending++;
        } else {
            GH_LOG_ERROR("request %" PRIu64 ": uv_queue_work(task %d) failed: %s (%d)",
                         (uint64_t)id, i, uv_strerror(ret), ret);
            data->queue_failed = 1;
            data->tasks[i].result = -1;
        }
    }
    if (data->pending == 0) {
        /* Nothing queued at all: fail immediately. */
        msgpack_handler_send_error(id, "failed to queue request");
        return -1;
    }
    xfer(data); /* owned by the works until after_git_root */
    return 0;
}

/* ========================================================================
 * Op-based requests: {id, op, args?} -> {id, ok, data}
 *
 * Each op packs exactly one msgpack value into its private sbuffer on the
 * worker thread; after_op wraps it in the {id, ok, data} envelope on the
 * loop thread. Ops wrap the same task_* getters as the legacy bundle, so
 * every status field is individually fetchable.
 * ======================================================================== */

typedef int (*magit_op_fn)(git_repository *repo, msgpack_object *args,
                           msgpack_sbuffer *data);

typedef struct {
    const char *name;
    magit_op_fn fn;
} magit_op_t;

typedef struct {
    uv_work_t req;
    uint64_t id;
    char *op;
    unsigned char *args;
    size_t args_len;
    kstring_t *pwd;
    kstring_t *repo_path;
    msgpack_sbuffer data;
    int result;
    char err[160];
} op_req_T;

static void op_req_cleanup(op_req_T **req) {
    if (req && *req) {
        op_req_T *d = *req;
        free(d->op);
        free(d->args);
        if (d->pwd) {
            free(d->pwd->s);
            free(d->pwd);
        }
        if (d->repo_path) {
            free(d->repo_path->s);
            free(d->repo_path);
        }
        msgpack_sbuffer_destroy(&d->data);
        free(d);
    }
}
#define OP_REQ_CLEANUP __attribute__((cleanup(op_req_cleanup)))

/* ---- args helpers ---- */

static const msgpack_object *op_arg_find(const msgpack_object *args,
                                         const char *key) {
    size_t klen = strlen(key);
    if (!args || args->type != MSGPACK_OBJECT_MAP)
        return NULL;
    for (uint32_t i = 0; i < args->via.map.size; i++) {
        msgpack_object k = args->via.map.ptr[i].key;
        if (k.type == MSGPACK_OBJECT_STR && k.via.str.size == klen &&
            memcmp(k.via.str.ptr, key, klen) == 0)
            return &args->via.map.ptr[i].val;
    }
    return NULL;
}

/* Returns a NUL-terminated copy of a string arg, or NULL. */
static char *op_arg_str(const msgpack_object *args, const char *key) {
    const msgpack_object *v = op_arg_find(args, key);
    if (!v || v->type != MSGPACK_OBJECT_STR)
        return NULL;
    char *s = malloc(v->via.str.size + 1);
    if (!s)
        return NULL;
    memcpy(s, v->via.str.ptr, v->via.str.size);
    s[v->via.str.size] = '\0';
    return s;
}

static void op_pack_str(msgpack_sbuffer *data, const char *s, size_t len) {
    msgpack_packer pk;
    msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
    msgpack_pack_str(&pk, len);
    msgpack_pack_str_body(&pk, s, len);
}

/* ---- op implementations ---- */

/* Wrap a task_* getter whose output is text: pack it as a msgpack str.
 * GIT_ENOTFOUND packs "" — matching the legacy bundle, which sent empty
 * strings for absent refs/tags/stash rather than failing the request. */
#define OP_STR_TASK(op_name, task_sym)                                    \
    static int op_##op_name(git_repository *repo, msgpack_object *args,   \
                            msgpack_sbuffer *data) {                      \
        (void)args;                                                      \
        STR_CLEANUP kstring_t *out = str_create(NULL, 0);                 \
        int rc = task_sym(repo, out, NULL);                               \
        if (rc == GIT_ENOTFOUND) {                                        \
            git_error_clear();                                            \
            op_pack_str(data, "", 0);                                     \
            return 0;                                                     \
        }                                                                 \
        if (rc < 0)                                                       \
            return rc;                                                    \
        op_pack_str(data, out->s ? out->s : "", out->l);                  \
        return 0;                                                         \
    }

OP_STR_TASK(status,              task_status_porcelain_z)
OP_STR_TASK(diff_worktree,       task_diff_patch)
OP_STR_TASK(diff_staged,         task_staged)
OP_STR_TASK(branches,            task_branch_list)
OP_STR_TASK(logs,                task_log)
OP_STR_TASK(stash,               task_stash_oid)
OP_STR_TASK(worktrees,           task_worktrees_porcelain)
OP_STR_TASK(untracked_config,    task_config_show_untracked)
OP_STR_TASK(config_list,         task_config_list_z)
OP_STR_TASK(head_subject,        task_head_subject)
OP_STR_TASK(symbolic_head,       task_symbolic_ref_short_head)
OP_STR_TASK(rev_short_head,      task_rev_parse_short_head)
OP_STR_TASK(rev_by_idx,          task_rev_parse_verify)
OP_STR_TASK(origin_head,         task_origin_head)
OP_STR_TASK(tag_master,          task_tag_master)
OP_STR_TASK(tag_origin_master,   task_tag_origin_master)
OP_STR_TASK(tag_origin_head,     task_tag_origin_head)
OP_STR_TASK(upstream_branch_master, task_upstream_branch_master)
OP_STR_TASK(describe,            task_tag_desc)
OP_STR_TASK(describe_head,       task_tag_desc_if_match)
OP_STR_TASK(head_log_line,       task_head_log_line)

static int op_is_bare(git_repository *repo, msgpack_object *args,
                      msgpack_sbuffer *data) {
    (void)args;
    msgpack_packer pk;
    msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
    msgpack_pack_uint64(&pk, git_repository_is_bare(repo) ? 1 : 0);
    return 0;
}

static int op_dot_git_dir(git_repository *repo, msgpack_object *args,
                          msgpack_sbuffer *data) {
    (void)repo; (void)args;
    if (!g_dot_git_dir) {
        msgpack_packer pk;
        msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
        msgpack_pack_nil(&pk);
        return 0;
    }
    op_pack_str(data, g_dot_git_dir->s, g_dot_git_dir->l);
    return 0;
}

static int op_rev_head(git_repository *repo, msgpack_object *args,
                       msgpack_sbuffer *data) {
    (void)args;
    char oid_str[GIT_OID_MAX_HEXSIZE + 1];
    int rc = git_rev_head(repo, oid_str);
    if (rc < 0)
        return rc;
    op_pack_str(data, oid_str, strlen(oid_str));
    return 0;
}

static int op_rev_parse(git_repository *repo, msgpack_object *args,
                        msgpack_sbuffer *data) {
    char *spec = op_arg_str(args, "spec");
    if (!spec)
        return -1;
    GIT_OBJECT_CLEANUP git_object *obj = NULL;
    int rc = git_revparse_single(&obj, repo, spec);
    free(spec);
    GH_CHECK_RET(rc, "git_revparse_single");
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    git_oid_tostr(hex, sizeof(hex), git_object_id(obj));
    op_pack_str(data, hex, strlen(hex));
    return 0;
}

static int op_config_get(git_repository *repo, msgpack_object *args,
                         msgpack_sbuffer *data) {
    char *key = op_arg_str(args, "key");
    if (!key)
        return -1;
    GIT_CONFIG_CLEANUP git_config *config = NULL;
    int rc = git_repository_config(&config, repo);
    GH_CHECK_RET(rc, "git_repository_config");
    git_buf value = GIT_BUF_INIT;
    rc = git_config_get_string_buf(&value, config, key);
    free(key);
    if (rc == GIT_ENOTFOUND) {
        git_buf_dispose(&value);
        git_error_clear();
        msgpack_packer pk;
        msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
        msgpack_pack_nil(&pk);
        return 0;
    }
    GH_CHECK_RET(rc, "git_config_get_string_buf");
    op_pack_str(data, value.ptr, value.size);
    git_buf_dispose(&value);
    return 0;
}

static int op_branch_upstream(git_repository *repo, msgpack_object *args,
                              msgpack_sbuffer *data) {
    char *branch = op_arg_str(args, "branch");
    if (!branch)
        return -1;
    STR_CLEANUP kstring_t *out = str_create(NULL, 0);
    int rc = git_upstream_branch(repo, branch, out);
    free(branch);
    if (rc == GIT_ENOTFOUND) {
        git_error_clear();
        msgpack_packer pk;
        msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
        msgpack_pack_nil(&pk);
        return 0;
    }
    if (rc < 0)
        return rc;
    op_pack_str(data, out->s ? out->s : "", out->l);
    return 0;
}

/* args.upstream is the short upstream name (e.g. "origin/master");
 * the full ref "refs/remotes/<upstream>" is resolved like the legacy
 * bundle did. */
static int op_upstream_subj(git_repository *repo, msgpack_object *args,
                            msgpack_sbuffer *data) {
    char *upstream = op_arg_str(args, "upstream");
    if (!upstream)
        return -1;
    STR_CLEANUP kstring_t *target = str_create("refs/remotes/", 13);
    kputs(upstream, target);
    free(upstream);
    STR_CLEANUP kstring_t *out = str_create(NULL, 0);
    int rc = task_upstream_subj(repo, out, target->s);
    if (rc == GIT_ENOTFOUND) {
        git_error_clear();
        msgpack_packer pk;
        msgpack_packer_init(&pk, data, msgpack_sbuffer_write);
        msgpack_pack_nil(&pk);
        return 0;
    }
    if (rc < 0)
        return rc;
    op_pack_str(data, out->s ? out->s : "", out->l);
    return 0;
}

static const magit_op_t g_ops[] = {
    {"status",                op_status},
    {"diff-worktree",         op_diff_worktree},
    {"diff-staged",           op_diff_staged},
    {"branches",              op_branches},
    {"logs",                  op_logs},
    {"stash",                 op_stash},
    {"worktrees",             op_worktrees},
    {"untracked-config",      op_untracked_config},
    {"config-list",           op_config_list},
    {"head-subject",          op_head_subject},
    {"symbolic-head",         op_symbolic_head},
    {"rev-short-head",        op_rev_short_head},
    {"rev-by-idx",            op_rev_by_idx},
    {"origin-head",           op_origin_head},
    {"tag-master",            op_tag_master},
    {"tag-origin-master",     op_tag_origin_master},
    {"tag-origin-head",       op_tag_origin_head},
    {"upstream-branch-master", op_upstream_branch_master},
    {"describe",              op_describe},
    {"describe-head",         op_describe_head},
    {"rev-head",              op_rev_head},
    {"rev-parse",             op_rev_parse},
    {"config-get",            op_config_get},
    {"branch-upstream",       op_branch_upstream},
    {"upstream-subj",         op_upstream_subj},
    {"head-log-line",         op_head_log_line},
    {"is-bare",               op_is_bare},
    {"dot-git-dir",           op_dot_git_dir},
};

static const magit_op_t *op_find(const char *name) {
    for (size_t i = 0; i < sizeof(g_ops) / sizeof(g_ops[0]); i++)
        if (strcmp(g_ops[i].name, name) == 0)
            return &g_ops[i];
    return NULL;
}

/* libgit2 repository objects can't be shared across threads, but a
 * libuv worker thread can safely reuse one handle across its
 * sequential ops.  A server process serves a single repository, so
 * one cached handle per thread suffices; this avoids paying
 * git_repository_open_ext for every one of the ~20 ops a status
 * refresh fans out, which is costly on slow filesystems (network
 * mounts, case-insensitive volumes, antivirus-scanned trees). */
static _Thread_local git_repository *t_op_repo = NULL;
static _Thread_local char *t_op_repo_path = NULL;

static void op_worker(uv_work_t *req) {
    op_req_T *d = req->data;
    git_repository *repo = NULL;
    uint64_t t0 = gh_now_ms();
    int open_ms = -1;

    if (t_op_repo && t_op_repo_path &&
        strcmp(t_op_repo_path, d->repo_path->s) == 0) {
        repo = t_op_repo;
    } else {
        uint64_t ot0 = gh_now_ms();
        int open_ret = git_repository_open_ext(&repo, d->repo_path->s, 0, NULL);
        open_ms = (int)(gh_now_ms() - ot0);
        if (open_ret < 0) {
            GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, open_ret,
                              "git_repository_open_ext(%s) for op %s",
                              d->repo_path->s, d->op);
            d->result = open_ret;
            return;
        }
        if (t_op_repo)
            git_repository_free(t_op_repo);
        free(t_op_repo_path);
        t_op_repo = repo;
        t_op_repo_path = strdup(d->repo_path->s);
        if (!t_op_repo_path) {
            git_repository_free(repo);
            t_op_repo = NULL;
            d->result = -1;
            snprintf(d->err, sizeof(d->err), "out of memory");
            return;
        }
    }

    msgpack_unpacked args;
    msgpack_unpacked_init(&args);
    msgpack_object *argobj = NULL;
    if (d->args_len > 0 &&
        msgpack_unpack_next(&args, (const char *)d->args, d->args_len,
                            NULL) == MSGPACK_UNPACK_SUCCESS)
        argobj = &args.data;

    const magit_op_t *op = op_find(d->op);
    if (!op) {
        snprintf(d->err, sizeof(d->err), "unknown op '%s'", d->op);
        d->result = -1;
    } else {
        msgpack_sbuffer_init(&d->data);
        d->result = op->fn(repo, argobj, &d->data);
        if (d->result < 0)
            snprintf(d->err, sizeof(d->err), "op '%s' failed rc=%d",
                     d->op, d->result);
    }

    msgpack_unpacked_destroy(&args);
    /* repo stays open: it's the thread-local cache entry. */
    if (open_ms >= 0)
        GH_LOG_DEBUG("op %s: repo open took %d ms, op total %" PRIu64 " ms",
                     d->op, open_ms, gh_now_ms() - t0);
    else
        GH_LOG_DEBUG("op %s: rc=%d in %" PRIu64 " ms (repo cached)",
                     d->op, d->result, gh_now_ms() - t0);
}

static void after_op(uv_work_t *req, int status) {
    OP_REQ_CLEANUP op_req_T *d = req->data;
    if (status != 0) {
        GH_LOG_ERROR("request %" PRIu64 ": op work did not complete: %s (%d)",
                     d->id, uv_strerror(status), status);
        msgpack_handler_send_error(d->id, "worker aborted");
        return;
    }
    if (d->result < 0) {
        msgpack_handler_send_error(d->id,
                                   d->err[0] ? d->err : "op failed");
        return;
    }
    msgpack_handler_send_op_result(d->id, 1,
                                   (const unsigned char *)d->data.data,
                                   d->data.size);
}

int dispatch_queue_op(uv_loop_t *loop, uint64_t id, const char *op,
                         unsigned char *args, size_t args_len,
                         kstring_t *pwd) {
    OP_REQ_CLEANUP op_req_T *d = calloc(1, sizeof(*d));
    if (!d) {
        GH_LOG_ERROR("request %" PRIu64 ": op calloc failed", (uint64_t)id);
        msgpack_handler_send_error(id, "out of memory");
        return -1;
    }
    d->id = id;
    d->op = strdup(op);
    d->args = args;
    d->args_len = args_len;
    d->pwd = pwd;
    d->result = -1;

    if (!g_repo) {
        GH_LOG_ERROR("request %" PRIu64 ": no repository is open", (uint64_t)id);
        msgpack_handler_send_error(id, "no repository open");
        return -1;
    }
    const char *repo_path = git_repository_workdir(g_repo);
    if (!repo_path)
        repo_path = git_repository_path(g_repo);
    if (!repo_path) {
        GH_LOG_ERROR("request %" PRIu64 ": repository has no usable path",
                     (uint64_t)id);
        msgpack_handler_send_error(id, "repository has no usable path");
        return -1;
    }
    d->repo_path = str_create(repo_path, strlen(repo_path));
    d->req.data = d;
    int ret = uv_queue_work(loop, &d->req, op_worker, after_op);
    if (ret == 0) {
        xfer(d); /* until after_op */
    } else {
        GH_LOG_ERROR("request %" PRIu64 ": uv_queue_work failed: %s (%d)",
                     (uint64_t)id, uv_strerror(ret), ret);
        msgpack_handler_send_error(id, "failed to queue request");
    }
    return ret;
}
