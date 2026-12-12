#ifndef MAGIT_CLEANUP_H
#define MAGIT_CLEANUP_H

#include <git2.h>

/* Cleanup-attribute wrappers for libgit2 types. Declare locals as
 *   CLEANUP_GIT_REFERENCE git_reference *ref = NULL;
 * and the pointer is freed on scope exit (including early returns).
 * The pointer is NOT nulled, so do not use the variable after the
 * scope ends; xfer() it first if ownership moves. */

#define CLEANUP(fn) __attribute__((cleanup(fn)))

#define DEFINE_GIT_CLEANUP(type, free_fn)                     \
    static inline void cleanup_##type(type **p) {             \
        if (p && *p)                                          \
            free_fn(*p);                                      \
    }

DEFINE_GIT_CLEANUP(git_reference,        git_reference_free)
DEFINE_GIT_CLEANUP(git_object,           git_object_free)
DEFINE_GIT_CLEANUP(git_commit,           git_commit_free)
DEFINE_GIT_CLEANUP(git_tree,             git_tree_free)
DEFINE_GIT_CLEANUP(git_blob,             git_blob_free)
DEFINE_GIT_CLEANUP(git_tag,              git_tag_free)
DEFINE_GIT_CLEANUP(git_index,            git_index_free)
DEFINE_GIT_CLEANUP(git_diff,             git_diff_free)
DEFINE_GIT_CLEANUP(git_status_list,      git_status_list_free)
DEFINE_GIT_CLEANUP(git_config,           git_config_free)
DEFINE_GIT_CLEANUP(git_revwalk,          git_revwalk_free)
DEFINE_GIT_CLEANUP(git_repository,       git_repository_free)
DEFINE_GIT_CLEANUP(git_odb,              git_odb_free)
DEFINE_GIT_CLEANUP(git_reference_iterator, git_reference_iterator_free)
DEFINE_GIT_CLEANUP(git_branch_iterator,  git_branch_iterator_free)

/* git_buf is a value type: cleanup takes git_buf *, not git_buf **. */
static inline void cleanup_git_buf(git_buf *b) { git_buf_dispose(b); }
#define CLEANUP_GIT_BUF CLEANUP(cleanup_git_buf)

/* Convenience aliases matching the existing local convention. */
#define GIT_REFERENCE_CLEANUP   CLEANUP(cleanup_git_reference)
#define GIT_OBJECT_CLEANUP      CLEANUP(cleanup_git_object)
#define GIT_COMMIT_CLEANUP      CLEANUP(cleanup_git_commit)
#define GIT_TREE_CLEANUP        CLEANUP(cleanup_git_tree)
#define GIT_INDEX_CLEANUP       CLEANUP(cleanup_git_index)
#define GIT_DIFF_CLEANUP        CLEANUP(cleanup_git_diff)
#define GIT_STATUS_CLEANUP      CLEANUP(cleanup_git_status_list)
#define GIT_CONFIG_CLEANUP      CLEANUP(cleanup_git_config)
#define GIT_REVWALK_CLEANUP     CLEANUP(cleanup_git_revwalk)
#define GIT_REPOSITORY_CLEANUP  CLEANUP(cleanup_git_repository)
#define GIT_BRANCH_ITERATOR_CLEANUP CLEANUP(cleanup_git_branch_iterator)
#define GIT_REF_ITERATOR_CLEANUP    CLEANUP(cleanup_git_reference_iterator)
#define GIT_ODB_CLEANUP         CLEANUP(cleanup_git_odb)

#endif /* MAGIT_CLEANUP_H */
