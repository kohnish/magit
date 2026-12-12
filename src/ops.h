#ifndef MAGIT_OPS_H
#define MAGIT_OPS_H

#include <git2.h>
#include "kstring.h"

/* Uniform signature for all query tasks; dispatch stores these in
 * parallel_task_t and each ops module provides the implementations. */
typedef int (*magit_task_fn)(git_repository *repo, kstring_t *out, void *arg);

int task_rev_head(git_repository *repo, kstring_t *out, void *arg);
int task_config_list_z(git_repository *repo, kstring_t *out, void *arg);
int task_head_subject(git_repository *repo, kstring_t *out, void *arg);
int task_head_log_line(git_repository *repo, kstring_t *out, void *arg);
int task_symbolic_ref_short_head(git_repository *repo, kstring_t *out, void *arg);
int task_branch_upstream_name(git_repository *repo, kstring_t *out, void *arg);
int task_tag_desc(git_repository *repo, kstring_t *out, void *arg);
int task_tag_desc_if_match(git_repository *repo, kstring_t *out, void *arg);
int task_worktrees_porcelain(git_repository *repo, kstring_t *out, void *arg);
int task_config_show_untracked(git_repository *repo, kstring_t *out, void *arg);
int task_status_porcelain_z(git_repository *repo, kstring_t *out, void *arg);
int task_diff_patch(git_repository *repo, kstring_t *out, void *arg);
int task_staged(git_repository *repo, kstring_t *out, void *arg);
int task_stash_oid(git_repository *repo, kstring_t *out, void *arg);
int task_branch_list(git_repository *repo, kstring_t *out, void *arg);
int task_rev_parse_verify(git_repository *repo, kstring_t *out, void *arg);
int task_log(git_repository *repo, kstring_t *out, void *arg);
int task_rev_parse_short_head(git_repository *repo, kstring_t *out, void *arg);
int task_tag_master(git_repository *repo, kstring_t *out, void *arg);
int task_tag_origin_master(git_repository *repo, kstring_t *out, void *arg);
int task_tag_origin_head(git_repository *repo, kstring_t *out, void *arg);
int task_origin_head(git_repository *repo, kstring_t *out, void *arg);
int task_upstream_branch_master(git_repository *repo, kstring_t *out, void *arg);
int task_upstream_subj(git_repository *repo, kstring_t *out, void *arg);

#endif /* MAGIT_OPS_H */
