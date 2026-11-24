#include <git2.h>
#include <git2/sys/errors.h>
#include <inttypes.h>
#include <pthread.h>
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

typedef struct {
    uv_work_t req;
    uint64_t id;
    kstring_t *pwd;
    kstring_t *repo_path;
    kstring_t *dot_git_dir;
    git_repository *repo;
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
static void git_root_request_cleanup(git_root_req_T **req) {
    if (req && *req) {
        if ((*req)->repo) {
            git_repository_free((*req)->repo);
        }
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

#define GIT_ROOT_REQUEST_CLEANUP __attribute__((cleanup(git_root_request_cleanup)))

/* Parallel task pattern - each task runs in its own thread with its own repo handle */
typedef struct {
    const char *repo_path;
    int (*task_fn)(git_repository *, kstring_t *, void *);
    kstring_t *out;
    void *arg;
    const char *name;
    int optional;
    int result;
    uint64_t duration_ms;
} parallel_task_t;

static void *parallel_task_runner(void *arg) {
    parallel_task_t *task = (parallel_task_t *)arg;
    uint64_t t0 = gh_now_ms();
    git_repository *repo = NULL;

    int open_ret = git_repository_open_ext(&repo, task->repo_path, 0, NULL);
    if (open_ret < 0) {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, open_ret,
                          "git_repository_open_ext(%s) in parallel task", task->repo_path);
        task->result = open_ret;
        task->duration_ms = gh_now_ms() - t0;
        return NULL;
    }

    git_error_clear();
    task->result = task->task_fn(repo, task->out, task->arg);
    git_repository_free(repo);

    task->duration_ms = gh_now_ms() - t0;
    gh_log_step(__func__, __LINE__, task->name, task->result,
                task->duration_ms, task->optional);
    return NULL;
}

/* Helper to run tasks in parallel - define array first, then run */
#define RUN_PARALLEL_TASKS(tasks, n_tasks) do { \
    pthread_t threads[n_tasks]; \
    for (int i = 0; i < n_tasks; i++) { \
        pthread_create(&threads[i], NULL, parallel_task_runner, &tasks[i]); \
    } \
    for (int i = 0; i < n_tasks; i++) { \
        pthread_join(threads[i], NULL); \
    } \
} while(0)

/* For non-parallel tasks that need g_repo directly */
#define RUN_TASK(name, task, out, arg) \
    ({ \
        uint64_t t0_ = gh_now_ms(); \
        git_error_clear(); \
        int ret_ = task(g_repo, out, arg); \
        gh_log_step(__func__, __LINE__, name, ret_, gh_now_ms() - t0_, 0); \
        ret_; \
    })

#define RUN_TASK_OPT(name, task, out, arg) \
    ({ \
        uint64_t t0_ = gh_now_ms(); \
        git_error_clear(); \
        int ret_ = task(g_repo, out, arg); \
        gh_log_step(__func__, __LINE__, name, ret_, gh_now_ms() - t0_, 1); \
        ret_; \
    })
static void git_root_worker(uv_work_t *req) {
    git_root_req_T *data = req->data;
    const uint64_t id = data->id;
    const uint64_t t_start = gh_now_ms();
    git_repository *g_repo = NULL;

    GH_LOG_DEBUG("request %" PRIu64 ": worker started", id);

    int open_ret = git_repository_open_ext(&g_repo, data->repo_path->s, 0, NULL);
    if (open_ret < 0) {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, open_ret,
                          "git_repository_open_ext(%s)", data->repo_path->s);
        return;
    }
    data->repo = g_repo;

    /* Load commit-graph for fast history queries */
    load_commit_graph(g_repo);

    const char *root = git_repository_workdir(g_repo);
    char oid_str[GIT_OID_MAX_HEXSIZE + 1];

    /* Phase 1: Independent tasks - all run in parallel */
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

    parallel_task_t tasks[] = {
        {data->repo_path->s, task_config_list_z, data->list_z, NULL, "config_list_z", 0, 0, 0},
        {data->repo_path->s, task_head_subject, data->subj, NULL, "head_subject", 0, 0, 0},
        {data->repo_path->s, task_tag_desc, data->tag_desc, NULL, "tag_desc", 1, 0, 0},
        {data->repo_path->s, task_tag_desc_if_match, data->opt_tag_desc_head, NULL, "tag_desc_if_match", 0, 0, 0},
        {data->repo_path->s, task_worktrees_porcelain, data->worktree_porcelain, NULL, "worktrees_porcelain", 0, 0, 0},
        {data->repo_path->s, task_config_show_untracked, data->config_status_show_untracked_files, NULL, "config_show_untracked_files", 0, 0, 0},
        {data->repo_path->s, task_status_porcelain_z, data->status, NULL, "status_porcelain_z", 0, 0, 0},
        {data->repo_path->s, task_diff_patch, data->diff, NULL, "diff_patch", 0, 0, 0},
        {data->repo_path->s, task_staged, data->staged, NULL, "staged", 0, 0, 0},
        {data->repo_path->s, task_stash_oid, data->stash, NULL, "stash_oid", 1, 0, 0},
        {data->repo_path->s, task_branch_list, data->branches, NULL, "branch_list", 0, 0, 0},
        {data->repo_path->s, task_rev_parse_verify, data->revision_by_idx, NULL, "rev_parse_verify", 1, 0, 0},
        {data->repo_path->s, task_log, data->logs, NULL, "log", 0, 0, 0},
        {data->repo_path->s, task_rev_parse_short_head, data->rev_short_head, NULL, "rev_parse_short_head", 0, 0, 0},
        {data->repo_path->s, task_tag_master, data->tag_master, NULL, "tag_master", 1, 0, 0},
        {data->repo_path->s, task_tag_origin_master, data->tag_origin_master, NULL, "tag_origin_master", 1, 0, 0},
        {data->repo_path->s, task_tag_origin_head, data->tag_origin_head, NULL, "tag_origin_head", 1, 0, 0},
        {data->repo_path->s, task_origin_head, data->origin_head, NULL, "origin_head", 1, 0, 0},
        {data->repo_path->s, task_upstream_branch_master, data->upstream_branch_master, NULL, "upstream_branch_master", 1, 0, 0}
    };

    RUN_PARALLEL_TASKS(tasks, 19);

    /* Extract results from parallel tasks */
    int list_z_ret = tasks[0].result;
    int subj_ret = tasks[1].result;
    int tag_desc_ret = tasks[2].result;
    int opt_tag_desc_head_ret = tasks[3].result;
    int worktree_porcelain_ret = tasks[4].result;
    int config_status_show_untracked_files_ret = tasks[5].result;
    int status_ret = tasks[6].result;
    int diff_ret = tasks[7].result;
    int staged_ret = tasks[8].result;
    int stash_ret = tasks[9].result;
    int branches_ret = tasks[10].result;
    int revision_ret = tasks[11].result;
    int logs_ret = tasks[12].result;
    int rev_short_head = tasks[13].result;
    int tag_master = tasks[14].result;
    int tag_origin_master_ret = tasks[15].result;
    int tag_origin_head_ret = tasks[16].result;
    int origin_head_ret = tasks[17].result;
    int upstream_branch_master_ret = tasks[18].result;

    /* rev_head needs to run in main thread (uses oid_str buffer) */
    int rev_ret = RUN_TASK("rev_head", task_rev_head, NULL, oid_str);

    data->is_bare = git_repository_is_bare(g_repo) ? 1 : 0;

    /* Phase 2: Tasks that depend on branch */
    data->branch = str_create(NULL, 0);
    int branch_ret = RUN_TASK_OPT("symbolic_ref_short_head", task_symbolic_ref_short_head, data->branch, NULL);
    if (branch_ret != 0)
        GH_LOG_DEBUG("request %" PRIu64 ": no current branch (detached HEAD?) rc=%d, "
                     "branch left empty", id, branch_ret);

    /* Phase 3: Tasks that depend on upstream_branch */
    data->upstream_branch = str_create(NULL, 0);
    int upstream_branch_ret = -1;
    if (branch_ret == 0) {
        upstream_branch_ret = RUN_TASK_OPT("branch_upstream_name", task_branch_upstream_name, data->upstream_branch, data->branch->s);
        if (upstream_branch_ret != 0)
            GH_LOG_DEBUG("request %" PRIu64 ": branch '%s' has no upstream rc=%d",
                         id, data->branch->s, upstream_branch_ret);
    } else {
        GH_LOG_DEBUG("request %" PRIu64 ": skipping upstream lookup, no current branch", id);
    }

    /* Phase 4: Tasks that depend on upstream_subj */
    data->upstream_subj = str_create(NULL, 0);
    int upstream_subj_ret = -1;
    if (upstream_branch_ret == 0) {
        char target_str[] = "refs/remotes/";
        STR_CLEANUP kstring_t *target = str_create(target_str, sizeof(target_str) - 1);
        kputs(data->upstream_branch->s, target);
        upstream_subj_ret = RUN_TASK_OPT("upstream_subj", task_upstream_subj, data->upstream_subj, target->s);
    }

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
        int short_id_ret = git_revparse_single(&head_obj, data->repo, "HEAD");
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

    GH_LOG_DEBUG("request %" PRIu64 ": worker finished, result=%d, total %" PRIu64 " ms",
                 id, data->result, gh_now_ms() - t_start);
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

int git_handler_queue_git_status(uv_loop_t *loop, u_int64_t id, kstring_t *pwd) {
    /* calloc: the worker may return early, and cleanup must only ever see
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
    if (!g_repo) {
        GH_LOG_ERROR("request %" PRIu64 ": no repository is open "
                     "(git_handler_repo_init not called or failed)", (uint64_t)id);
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
    data->req.data = data;
    GH_LOG_DEBUG("request %" PRIu64 ": queueing git status for pwd=%s", (uint64_t)id,
                 (pwd && pwd->s) ? pwd->s : "(null)");
    uv_work_t *req = &data->req;
    int ret = uv_queue_work(loop, req, git_root_worker, after_git_root);
    if (ret == 0) {
        xfer(data); // until after_git_root
    } else {
        GH_LOG_ERROR("request %" PRIu64 ": uv_queue_work failed: %s (%d)", (uint64_t)id,
                     uv_strerror(ret), ret);
        msgpack_handler_send_error(id, "failed to queue request");
    }
    return ret;
}
