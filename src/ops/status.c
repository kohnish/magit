#include <git2.h>
#include <git2/sys/errors.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cleanup.h"
#include "common.h"
#include "kstring.h"
#include "log.h"
#include "ops.h"
#include "util.h"

/* Mirror `git status': honor status.showUntrackedFiles=no by skipping
 * untracked enumeration entirely.  Besides matching CLI output, this
 * avoids stating every untracked path — which can be slow on huge
 * worktrees and fatal on entries the platform filesystem layer
 * cannot resolve (e.g. MSYS-style symlinks on Windows). */
static int status_show_untracked(git_repository *repo) {
    git_config *cfg = NULL;
    git_config_entry *entry = NULL;
    int show = 1;

    if (git_repository_config_snapshot(&cfg, repo) == 0) {
        if (git_config_get_entry(&entry, cfg, "status.showUntrackedFiles") == 0) {
            if (entry->value &&
                (strcmp(entry->value, "no") == 0 ||
                 strcmp(entry->value, "false") == 0 ||
                 strcmp(entry->value, "off") == 0 ||
                 strcmp(entry->value, "0") == 0))
                show = 0;
            git_config_entry_free(entry);
        } else {
            git_error_clear();
        }
        git_config_free(cfg);
    } else {
        git_error_clear();
    }
    return show;
}

static int status_porcelain_z(git_repository *repo, kstring_t *out) {
    GIT_STATUS_CLEANUP git_status_list *status = NULL;
    git_status_options opts = GIT_STATUS_OPTIONS_INIT;
    GIT_INDEX_CLEANUP git_index *index = NULL;
    size_t i, n;
    int ret;

    opts.version = GIT_STATUS_OPTIONS_VERSION;
    opts.show = GIT_STATUS_SHOW_INDEX_AND_WORKDIR;
    /* git status detects renames head->index (staged) but never
     * index->workdir: a worktree "rename" shows as deleted plus
     * untracked.  Skip GIT_STATUS_OPT_RENAMES_INDEX_TO_WORKDIR both
     * to match porcelain output and to avoid the content-similarity
     * scoring, which is the expensive part of status on large
     * changesets. */
    opts.flags = GIT_STATUS_OPT_INCLUDE_UNREADABLE |
                 GIT_STATUS_OPT_RENAMES_HEAD_TO_INDEX |
                 GIT_STATUS_OPT_UPDATE_INDEX |
                 GIT_STATUS_OPT_SORT_CASE_SENSITIVELY;
    if (status_show_untracked(repo))
        opts.flags |= GIT_STATUS_OPT_INCLUDE_UNTRACKED;
    /* untracked-files=normal: do NOT set
     * GIT_STATUS_OPT_RECURSE_UNTRACKED_DIRS -- that corresponds to
     * --untracked-files=all and lists every file inside new dirs
     * instead of collapsing them to "dirname/". */

    ret = git_status_list_new(&status, repo, &opts);
    GH_CHECK_RET(ret, "git_status_list_new");

    n = git_status_list_entrycount(status);
    GH_LOG_DEBUG("status: %zu entries", n);
    for (i = 0; i < n; i++) {
        const git_status_entry *e = git_status_byindex(status, i);
        unsigned int s = e->status;
        char X = ' ', Y = ' ';
        const char *path = NULL;
        const char *old_path = NULL;

        if (s == GIT_STATUS_CURRENT)
            continue;

        /* pick path, preferring workdir diff (has the newest name) */
        if (e->index_to_workdir && e->index_to_workdir->new_file.path) {
            path = e->index_to_workdir->new_file.path;
            if (e->index_to_workdir->old_file.path &&
                strcmp(e->index_to_workdir->old_file.path, path) != 0)
                old_path = e->index_to_workdir->old_file.path;
        } else if (e->head_to_index && e->head_to_index->new_file.path) {
            path = e->head_to_index->new_file.path;
        }

        if (!old_path && e->head_to_index && e->head_to_index->old_file.path &&
            e->head_to_index->new_file.path &&
            strcmp(e->head_to_index->old_file.path,
                   e->head_to_index->new_file.path) != 0)
            old_path = e->head_to_index->old_file.path;

        if (!path) {
            GH_LOG_DEBUG("status entry %zu has no path (flags=0x%x), skipped", i, s);
            continue;
        }

        if (s & GIT_STATUS_CONFLICTED) {
            /* Porcelain XY for unmerged entries is derived from which
             * index stages exist for the path:
             *   base+ours+theirs -> UU   base+ours       -> UD
             *   base+theirs      -> DU   base only       -> DD
             *   ours+theirs      -> AA   ours only       -> AU
             *   theirs only      -> UA                    */
            int st1, st2, st3;
            if (!index) {
                ret = git_repository_index(&index, repo);
                if (ret < 0) {
                    GH_LOG_GIT_ERR(ret, "git_repository_index");
                    return ret;
                }
                ret = git_index_read(index, 0);
                if (ret < 0) {
                    GH_LOG_GIT_ERR(ret, "git_index_read");
                    return ret;
                }
            }
            st1 = git_index_get_bypath(index, path, GIT_INDEX_STAGE_ANCESTOR) != NULL;
            st2 = git_index_get_bypath(index, path, GIT_INDEX_STAGE_OURS) != NULL;
            st3 = git_index_get_bypath(index, path, GIT_INDEX_STAGE_THEIRS) != NULL;
            if (st1 && st2 && st3)      { X = 'U'; Y = 'U'; }
            else if (st1 && st2)        { X = 'U'; Y = 'D'; }
            else if (st1 && st3)        { X = 'D'; Y = 'U'; }
            else if (st1)               { X = 'D'; Y = 'D'; }
            else if (st2 && st3)        { X = 'A'; Y = 'A'; }
            else if (st2)               { X = 'A'; Y = 'U'; }
            else if (st3)               { X = 'U'; Y = 'A'; }
            else                        { X = 'U'; Y = 'U'; }
        } else {
            if (s & GIT_STATUS_INDEX_NEW)          X = 'A';
            else if (s & GIT_STATUS_INDEX_MODIFIED)  X = 'M';
            else if (s & GIT_STATUS_INDEX_DELETED)   X = 'D';
            else if (s & GIT_STATUS_INDEX_RENAMED)   X = 'R';
            else if (s & GIT_STATUS_INDEX_TYPECHANGE) X = 'T';

            if (s & GIT_STATUS_WT_NEW)          Y = '?';
            else if (s & GIT_STATUS_WT_MODIFIED)  Y = 'M';
            else if (s & GIT_STATUS_WT_DELETED)   Y = 'D';
            else if (s & GIT_STATUS_WT_RENAMED)   Y = 'R';
            else if (s & GIT_STATUS_WT_TYPECHANGE) Y = 'T';

            /* untracked: index side stays '?' too, matching porcelain "??" */
            if ((s & GIT_STATUS_WT_NEW) &&
                !(s & (GIT_STATUS_INDEX_NEW | GIT_STATUS_INDEX_MODIFIED |
                       GIT_STATUS_INDEX_DELETED | GIT_STATUS_INDEX_RENAMED |
                       GIT_STATUS_INDEX_TYPECHANGE)))
                X = '?';
        }

        kputc(X, out);
        kputc(Y, out);
        kputc(' ', out);
        kputs(path, out);
        kputc('\0', out);

        if (old_path) {
            kputs(old_path, out);
            kputc('\0', out);
        }
    }

    return ret;
}


static int status_config_show_untracked(git_repository *repo, kstring_t *out) {
    git_config *config = NULL;
    git_buf value = GIT_BUF_INIT;
    int error;

    error = git_repository_config(&config, repo);
    if (error < 0) {
        GH_LOG_GIT_ERR(error, "git_repository_config");
        return error;
    }

    /* git_config_get_string() rejects a live config object; the _buf variant
     * works on it and copies the value, so no snapshot is needed. */
    error = git_config_get_string_buf(&value, config, "status.showUntrackedFiles");

    if (error == 0 && value.ptr != NULL) {
        kputs(value.ptr, out);
    } else if (error < 0) {
        /* ENOTFOUND (option unset) is the common case and logs at DEBUG. */
        GH_LOG_GIT_ERR(error, "git_config_get_string_buf(status.showUntrackedFiles)");
    }
    git_buf_dispose(&value);
    git_config_free(config);
    return 0;
}

static int status_worktrees_porcelain(git_repository *repo, kstring_t *out) {
    git_reference *head_ref = NULL;
    git_strarray wt_names = {0};
    int is_bare = git_repository_is_bare(repo);
    int ret;
    /* ---- main worktree ---- */
    {
        const char *main_path = is_bare ? git_repository_path(repo) : git_repository_workdir(repo);
        int head_ret;

        kputs("worktree ", out);
        kputs(main_path, out);
        kputc(0, out);

        head_ret = git_repository_head(&head_ref, repo);
        if (head_ret == 0) {
            char oidstr[GIT_OID_HEXSZ + 1];
            git_oid_tostr(oidstr, sizeof(oidstr), git_reference_target(head_ref));

            kputs("HEAD ", out);
            kputs(oidstr, out);
            kputc(0, out);

            if (git_repository_head_detached(repo) == 1) {
                kputs("detached", out);
                kputc(0, out);
            } else {
                kputs("branch ", out);
                kputs(git_reference_name(head_ref), out);
                kputc(0, out);
            }
            git_reference_free(head_ref);
        } else {
            /* unborn HEAD logs at DEBUG; anything else at ERROR */
            GH_LOG_GIT_ERR(head_ret, "git_repository_head (main worktree %s)", main_path);
        }
        /* unborn HEAD case skipped here; real git prints an all-zero oid line */

        if (is_bare) {
            kputs("bare", out);
            kputc(0, out);
        }

        kputc(0, out); /* entry terminator */
    }

    /* ---- linked worktrees ---- */
    ret = git_worktree_list(&wt_names, repo);
    if (ret < 0) {
        GH_LOG_GIT_ERR(ret, "git_worktree_list");
        return ret;
    }
    GH_LOG_DEBUG("%zu linked worktree(s)", wt_names.count);

    for (size_t i = 0; i < wt_names.count; i++) {
        git_worktree *wt = NULL;
        git_repository *wt_repo = NULL;
        git_buf lock_reason = GIT_BUF_INIT;
        int r;

        r = git_worktree_lookup(&wt, repo, wt_names.strings[i]);
        if (r < 0) {
            GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, r, "git_worktree_lookup(%s)",
                              wt_names.strings[i]);
            continue;
        }

        kputs("worktree ", out);
        kputs(git_worktree_path(wt), out);
        kputc(0, out);

        r = git_repository_open_from_worktree(&wt_repo, wt);
        if (r == 0) {
            int head_ret = git_repository_head(&head_ref, wt_repo);
            if (head_ret == 0) {
                char oidstr[GIT_OID_HEXSZ + 1];
                git_oid_tostr(oidstr, sizeof(oidstr), git_reference_target(head_ref));

                kputs("HEAD ", out);
                kputs(oidstr, out);
                kputc(0, out);

                if (git_repository_head_detached(wt_repo) == 1) {
                    kputs("detached", out);
                    kputc(0, out);
                } else {
                    kputs("branch ", out);
                    kputs(git_reference_name(head_ref), out);
                    kputc(0, out);
                }
                git_reference_free(head_ref);
            } else {
                GH_LOG_GIT_ERR(head_ret, "git_repository_head (worktree %s)",
                               wt_names.strings[i]);
            }
            git_repository_free(wt_repo);
        } else {
            GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, r,
                              "git_repository_open_from_worktree(%s)",
                              wt_names.strings[i]);
        }

        if (git_worktree_is_locked(&lock_reason, wt) > 0) {
            kputs("locked", out);
            if (lock_reason.ptr && *lock_reason.ptr) {
                kputc(' ', out);
                kputs(lock_reason.ptr, out);
            }
            kputc(0, out);
        }
        git_buf_dispose(&lock_reason);

        if (git_worktree_is_prunable(wt, NULL) > 0) {
            kputs("prunable", out);
            kputc(0, out);
        }

        kputc(0, out); /* entry terminator */
        git_worktree_free(wt);
    }

    git_strarray_free(&wt_names);
    return 0;
}

int task_worktrees_porcelain(git_repository *repo, kstring_t *out, void *arg) {
    return status_worktrees_porcelain(repo, out);
}

int task_config_show_untracked(git_repository *repo, kstring_t *out, void *arg) {
    return status_config_show_untracked(repo, out);
}

int task_status_porcelain_z(git_repository *repo, kstring_t *out, void *arg) {
    return status_porcelain_z(repo, out);
}
