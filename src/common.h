#ifndef MAGIT_COMMON_H
#define MAGIT_COMMON_H

#include <git2.h>
#include <stdint.h>
#include "kstring.h"

/* Shared helpers used by the ops modules and dispatch. */

#define NUL(out) kputc('\0', (out))

/* git rev-parse --verify --abbrev-ref <branch>@{upstream}
 * Appends "<upstream-short-name>\n" on success.
 * Returns GIT_ENOTFOUND if the branch doesn't exist, has no upstream
 * configured, or its upstream ref is gone. */
int get_upstream_branch(git_repository *repo, const char *branch_name,
                        kstring_t *out);

/* git rev-parse --abbrev-ref HEAD (symbolic ref short name) */
int get_rev_parse_short_head(git_repository *repo, kstring_t *out);

/* Resolve a symbolic ref to its target short name. */
int get_symbolic_ref(git_repository *repo, const char *refname,
                     kstring_t *out);

/* git symbolic-ref refs/remotes/origin/HEAD */
int get_origin_head(git_repository *repo, kstring_t *out);

/* Run `git <args>` inside the repo and capture stdout into `out`.
 * Used for queries where libgit2 is pathologically slower than the CLI
 * (e.g. git describe on repos without a commit-graph). */
int run_git_capture(git_repository *repo, kstring_t *out, char **argv);

/* git rev-parse --verify <full-refname>: append "<oid>\n". */
int get_ref_oid(git_repository *repo, const char *refname, kstring_t *out);

/* `git --version` string for the version field. */
kstring_t *git_version_create(void);

/* Full HEAD oid hex into result_buf (GIT_OID_MAX_HEXSIZE + 1). */
int git_rev_head(git_repository *repo, char result_buf[GIT_OID_MAX_HEXSIZE + 1]);

#endif /* MAGIT_COMMON_H */
