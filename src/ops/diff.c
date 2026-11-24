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

static int get_staged(git_repository *repo, kstring_t *out) {
    GIT_INDEX_CLEANUP git_index *index = NULL;
    GIT_REFERENCE_CLEANUP git_reference *head_ref = NULL;
    GIT_OBJECT_CLEANUP git_object *head_obj = NULL;
    git_tree *head_tree = NULL;
    GIT_DIFF_CLEANUP git_diff *diff = NULL;
    git_diff_options opts = GIT_DIFF_OPTIONS_INIT;
    git_diff_find_options find_opts = GIT_DIFF_FIND_OPTIONS_INIT;
    CLEANUP_GIT_BUF git_buf buf = GIT_BUF_INIT;
    int ret;

    ret = git_repository_index(&index, repo);
    GH_CHECK_RET(ret, "git_repository_index");

    ret = git_index_read(index, 0);
    GH_CHECK_RET(ret, "git_index_read");

    /* Unborn HEAD: leave head_tree NULL so we diff against the empty tree. */
    ret = git_repository_head(&head_ref, repo);
    if (ret == GIT_EUNBORNBRANCH || ret == GIT_ENOTFOUND) {
        GH_LOG_DEBUG("HEAD is unborn, diffing index against the empty tree");
        git_error_clear();
    } else if (ret < 0) {
        GH_LOG_GIT_ERR(ret, "git_repository_head");
        return ret;
    } else {
        ret = git_reference_peel(&head_obj, head_ref, GIT_OBJECT_TREE);
        GH_CHECK_RET(ret, "git_reference_peel(HEAD -> tree)");
        head_tree = (git_tree *)head_obj;
    }

    opts.flags = GIT_DIFF_NORMAL | GIT_DIFF_INDENT_HEURISTIC;
    opts.old_prefix = "";
    opts.new_prefix = "";

    ret = git_diff_tree_to_index(&diff, repo, head_tree, index, &opts);
    GH_CHECK_RET(ret, "git_diff_tree_to_index");

    find_opts.flags = GIT_DIFF_FIND_RENAMES;
    ret = git_diff_find_similar(diff, &find_opts);
    GH_CHECK_RET(ret, "git_diff_find_similar");

    ret = git_diff_to_buf(&buf, diff, GIT_DIFF_FORMAT_PATCH);
    GH_CHECK_RET(ret, "git_diff_to_buf");

    kputsn(buf.ptr, buf.size, out);
    GH_LOG_DEBUG("staged diff: %zu bytes", (size_t)buf.size);
    return 0;
}

/* git diff --ita-visible-in-index --no-ext-diff --no-prefix --
 * (index -> worktree, no pathspec) */
static int get_diff_patch(git_repository *repo, kstring_t *out) {
    GIT_DIFF_CLEANUP git_diff *diff = NULL;
    git_diff_options opts = GIT_DIFF_OPTIONS_INIT;
    git_diff_find_options find_opts = GIT_DIFF_FIND_OPTIONS_INIT;
    CLEANUP_GIT_BUF git_buf buf = GIT_BUF_INIT;
    int ret;

    /* git's default since 2.14; --ita-visible-in-index is also the default */
    opts.flags = GIT_DIFF_NORMAL | GIT_DIFF_INDENT_HEURISTIC;

    /* --no-prefix */
    opts.old_prefix = "";
    opts.new_prefix = "";

    /* NULL index = use the repo's own index. No pathspec = whole tree. */
    ret = git_diff_index_to_workdir(&diff, repo, NULL, &opts);
    GH_CHECK_RET(ret, "git_diff_index_to_workdir");

    /* diff.renames defaults to true in git */
    find_opts.flags = GIT_DIFF_FIND_RENAMES;
    ret = git_diff_find_similar(diff, &find_opts);
    GH_CHECK_RET(ret, "git_diff_find_similar");

    ret = git_diff_to_buf(&buf, diff, GIT_DIFF_FORMAT_PATCH);
    GH_CHECK_RET(ret, "git_diff_to_buf");

    kputsn(buf.ptr, buf.size, out);
    GH_LOG_DEBUG("worktree diff: %zu bytes", (size_t)buf.size);
    return 0;
}

int task_diff_patch(git_repository *repo, kstring_t *out, void *arg) {
    return get_diff_patch(repo, out);
}

int task_staged(git_repository *repo, kstring_t *out, void *arg) {
    return get_staged(repo, out);
}
