#ifndef MAGIT_REPO_H
#define MAGIT_REPO_H

#include <git2.h>
#include "kstring.h"

/* The repository opened at startup (git_handler_repo_init). The dispatch
 * layer reads g_repo for the non-parallel tasks; ops receive their own
 * per-thread repo handles. */
extern git_repository *g_repo;
extern kstring_t *g_dot_git_dir;

int git_handler_repo_init(const char *path);
void git_handler_repo_deinit(void);

/* Load the commit-graph for fast history queries (called once per repo). */
int load_commit_graph(git_repository *repo);

#endif /* MAGIT_REPO_H */
