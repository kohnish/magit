#include <git2.h>
#include <git2/sys/commit_graph.h>
#include <git2/sys/errors.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cleanup.h"
#include "kstring.h"
#include "log.h"
#include "repo.h"
#include "util.h"

git_repository *g_repo = NULL;
kstring_t *g_dot_git_dir = NULL;


/* Load commit-graph for the repository to enable fast history queries.
 * This is done once per repository and the commit-graph is automatically
 * used by revwalk operations. */
int load_commit_graph(git_repository *repo) {
    git_odb *odb = NULL;
    git_commit_graph *cgraph = NULL;
    int ret = 0;

    /* Get the object database */
    ret = git_repository_odb(&odb, repo);
    if (ret < 0) {
        GH_LOG_DEBUG("Failed to get ODB for commit-graph loading: %d", ret);
        return ret;
    }

    /* Get the repository path */
    const char *repo_path = git_repository_path(repo);
    if (!repo_path) {
        GH_LOG_DEBUG("Failed to get repository path for commit-graph");
        git_odb_free(odb);
        return -1;
    }

    /* Build the objects/info directory path */
    size_t path_len = strlen(repo_path) + strlen("objects/info") + 1;
    char *objects_info_path = malloc(path_len);
    if (!objects_info_path) {
        GH_LOG_ERROR("malloc failed for objects info path");
        git_odb_free(odb);
        return -1;
    }
    snprintf(objects_info_path, path_len, "%sobjects/info", repo_path);

    /* Try to open the commit-graph file */
    ret = git_commit_graph_open(&cgraph, objects_info_path);
    free(objects_info_path);
    if (ret < 0) {
        /* Commit-graph may not exist, which is fine */
        GH_LOG_DEBUG("No commit-graph found (code=%d)", ret);
        git_odb_free(odb);
        return 0; /* Not an error - commit-graph is optional */
    }

    /* Attach the commit-graph to the ODB */
    ret = git_odb_set_commit_graph(odb, cgraph);
    if (ret < 0) {
        GH_LOG_ERROR("Failed to set commit-graph on ODB: %d", ret);
        git_commit_graph_free(cgraph);
        git_odb_free(odb);
        return ret;
    }

    GH_LOG_INFO("Successfully loaded commit-graph");
    git_odb_free(odb);
    /* Ownership of cgraph is transferred to libgit2 */
    return 0;
}
int git_handler_repo_init(const char *path) {
    git_buf gitdir = GIT_BUF_INIT;
    kstring_t *out = str_create(NULL, 0);
    int ret;

    GH_LOG_INFO("opening repository at %s", path ? path : "(null)");

    ret = git_repository_discover(&gitdir, path, 0, NULL);
    if (ret == 0) {
        kputs(gitdir.ptr, out);
        g_dot_git_dir = out;
        git_buf_dispose(&gitdir);
        GH_LOG_DEBUG("discovered git dir %s", g_dot_git_dir->s);
    } else {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, ret, "git_repository_discover(%s)",
                          path ? path : "(null)");
    }

    ret = git_repository_open_ext(&g_repo, path, 0, NULL);
    if (ret < 0) {
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_ERROR, ret, "git_repository_open_ext(%s)",
                          path ? path : "(null)");
        return ret;
    }

    GH_LOG_INFO("repository opened: workdir=%s bare=%d",
                git_repository_workdir(g_repo) ? git_repository_workdir(g_repo) : "(none)",
                git_repository_is_bare(g_repo));
    return ret;
}

void git_handler_repo_deinit(void) {
    GH_LOG_INFO("closing repository");
    git_repository_free(g_repo);
    if (g_dot_git_dir) {
        free(g_dot_git_dir->s);
        free(g_dot_git_dir);
    }
}
