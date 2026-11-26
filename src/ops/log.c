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

typedef struct {
    char oid[GIT_OID_HEXSZ + 1];
    char *sort_key;
    char *deco;
} log_deco_t;

static void log_deco_free(log_deco_t *d) {
    free(d->sort_key);
    free(d->deco);
}

/* a + sep + b as a malloc'd string; NULL on allocation failure. */
static char *join3(const char *a, const char *sep, const char *b) {
    size_t la = strlen(a), ls = strlen(sep), lb = strlen(b);
    char *r = malloc(la + ls + lb + 1);
    if (!r)
        return NULL;
    memcpy(r, a, la);
    memcpy(r + la, sep, ls);
    memcpy(r + la + ls, b, lb + 1);
    return r;
}

/* Decoration text for a reference, matching `git log --decorate=full'.
 * Returns NULL for references that get no decoration. */
static char *log_ref_deco(const char *name) {
    if (strncmp(name, "refs/tags/", 10) == 0)
        return join3("tag: ", "", name);
    return strdup(name);
}

/* Collect all decorations (HEAD plus every ref that peels to a commit)
 * into a malloc'd array.  Returns the count, or < 0 on error. */
static int collect_log_decorations(git_repository *repo,
                                   log_deco_t **out, size_t *out_n) {
    log_deco_t *items = NULL;
    size_t n = 0, cap = 0;
    git_reference_iterator *iter = NULL;
    git_reference *ref = NULL;
    git_object *obj = NULL;
    git_oid oid;
    char *head_target = NULL;
    int ret = 0;

#define DECO_PUSH(oid_, key_, deco_)                                       \
    do {                                                                   \
        if (n == cap) {                                                    \
            cap = cap ? cap * 2 : 16;                                      \
            log_deco_t *ni = realloc(items, cap * sizeof(*ni));            \
            if (!ni) { ret = -1; goto done; }                             \
            items = ni;                                                    \
        }                                                                  \
        git_oid_tostr(items[n].oid, sizeof(items[n].oid), (oid_));         \
        items[n].sort_key = strdup(key_);                                  \
        items[n].deco = strdup(deco_);                                     \
        if (!items[n].sort_key || !items[n].deco) {                        \
            free(items[n].sort_key);                                       \
            free(items[n].deco);                                           \
            ret = -1;                                                      \
            goto done;                                                     \
        }                                                                  \
        n++;                                                                \
    } while (0)

    /* HEAD: "HEAD -> <target>" when symbolic, plain "HEAD" when detached.
     * git_reference_lookup does not resolve HEAD, so its symbolic target
     * (the checked-out branch) is still visible. */
    git_reference *head = NULL;
    ret = git_reference_lookup(&head, repo, "HEAD");
    if (ret == 0) {
        char *deco = NULL;
        if (git_reference_type(head) == GIT_REFERENCE_SYMBOLIC) {
            const char *target = git_reference_symbolic_target(head);
            git_reference *resolved = NULL;
            if (target &&
                git_reference_lookup(&resolved, repo, target) == 0) {
                ret = git_reference_peel(&obj, resolved, GIT_OBJECT_COMMIT);
                git_reference_free(resolved);
            } else {
                git_error_clear();
                ret = -1;
            }
            deco = target ? join3("HEAD -> ", "", target) : strdup("HEAD");
            /* `git log --decorate` does not also list the branch ref
             * that HEAD's arrow already names. */
            if (target)
                head_target = strdup(target);
        } else {
            ret = git_reference_peel(&obj, head, GIT_OBJECT_COMMIT);
            deco = strdup("HEAD");
        }
        if (ret == 0 && obj && deco) {
            git_oid_cpy(&oid, git_object_id(obj));
            DECO_PUSH(&oid, "", deco);
            git_object_free(obj);
            obj = NULL;
        } else {
            /* Unborn HEAD or non-commit: no HEAD decoration. */
            git_error_clear();
            ret = 0;
            if (obj) {
                git_object_free(obj);
                obj = NULL;
            }
        }
        free(deco);
        git_reference_free(head);
        head = NULL;
    } else {
        git_error_clear();
        ret = 0; /* unborn HEAD: no decorations at all is fine */
    }

    ret = git_reference_iterator_glob_new(&iter, repo, "refs/*");
    if (ret < 0)
        goto done;

    while ((ret = git_reference_next(&ref, iter)) == 0) {
        const char *name = git_reference_name(ref);
        char *deco = NULL;
        char *sort_key = NULL;

        if (head_target && strcmp(name, head_target) == 0) {
            git_reference_free(ref);
            ref = NULL;
            continue;
        }

        /* Symbolic refs (e.g. refs/remotes/origin/HEAD) are listed by
         * name only — `git log --decorate` shows "X -> Y" solely for
         * HEAD, which is handled above.  Still peel via the target. */
        if (git_reference_type(ref) == GIT_REFERENCE_SYMBOLIC) {
            const char *target = git_reference_symbolic_target(ref);
            git_reference *resolved = NULL;
            deco = log_ref_deco(name);
            sort_key = strdup(name);
            if (deco && target &&
                git_reference_lookup(&resolved, repo, target) == 0) {
                ret = git_reference_peel(&obj, resolved, GIT_OBJECT_COMMIT);
                git_reference_free(resolved);
            } else {
                git_error_clear();
                ret = -1;
            }
        } else {
            deco = log_ref_deco(name);
            sort_key = strdup(name);
            ret = deco ? git_reference_peel(&obj, ref, GIT_OBJECT_COMMIT) : -1;
        }

        if (ret == 0 && obj && deco && sort_key) {
            git_oid_cpy(&oid, git_object_id(obj));
            DECO_PUSH(&oid, sort_key, deco);
            git_object_free(obj);
            obj = NULL;
        } else {
            git_error_clear();
            ret = 0;
            if (obj) {
                git_object_free(obj);
                obj = NULL;
            }
        }

        free(deco);
        free(sort_key);
        git_reference_free(ref);
        ref = NULL;
    }
    if (ret == GIT_ITEROVER)
        ret = 0;

done:
    free(head_target);
    if (obj)
        git_object_free(obj);
    if (ref)
        git_reference_free(ref);
    if (iter)
        git_reference_iterator_free(iter);
    if (ret < 0) {
        for (size_t i = 0; i < n; i++)
            log_deco_free(&items[i]);
        free(items);
        return ret;
    }
    *out = items;
    *out_n = n;
    return (int)n;

#undef DECO_PUSH
}

/* Decorations for OID_HEX, sorted like git: "HEAD..." first, then the
 * rest in reverse refname order (tags, remotes, heads).  Returns a
 * malloc'd string or NULL when there are no decorations. */
static char *log_decorations_for(const log_deco_t *items, size_t n,
                                 const char *oid_hex) {
    /* Collect matching indices: HEAD entry (empty sort_key) first. */
    const log_deco_t **match = NULL;
    size_t m = 0, cap = 0;
    int ret = 0;

    for (size_t i = 0; i < n; i++) {
        if (strcmp(items[i].oid, oid_hex) != 0)
            continue;
        if (m == cap) {
            cap = cap ? cap * 2 : 8;
            const log_deco_t **nm =
                realloc(match, cap * sizeof(*nm));
            if (!nm) {
                ret = -1;
                break;
            }
            match = nm;
        }
        match[m++] = &items[i];
    }
    if (ret < 0 || m == 0) {
        free(match);
        return NULL;
    }

    /* HEAD (empty sort_key) first; the rest sorted by sort_key
     * descending, matching git's decoration order. */
    for (size_t i = 0; i < m; i++) {
        for (size_t j = i + 1; j < m; j++) {
            int swap;
            if (match[i]->sort_key[0] == '\0')
                swap = 0;
            else if (match[j]->sort_key[0] == '\0')
                swap = 1;
            else
                swap = strcmp(match[i]->sort_key,
                              match[j]->sort_key) < 0;
            if (swap) {
                const log_deco_t *t = match[i];
                match[i] = match[j];
                match[j] = t;
            }
        }
    }

    size_t len = 0;
    for (size_t i = 0; i < m; i++)
        len += strlen(match[i]->deco) + 2;
    char *result = malloc(len + 1);
    if (!result) {
        free(match);
        return NULL;
    }
    result[0] = '\0';
    for (size_t i = 0; i < m; i++) {
        if (i)
            strcat(result, ", ");
        strcat(result, match[i]->deco);
    }
    free(match);
    return result;
}

typedef struct {
    log_deco_t *items;
    size_t n;
} log_deco_list_t;

static void log_deco_list_cleanup(log_deco_list_t *l) {
    if (l->items) {
        for (size_t i = 0; i < l->n; i++)
            log_deco_free(&l->items[i]);
        free(l->items);
    }
}
#define LOG_DECO_LIST_CLEANUP CLEANUP(log_deco_list_cleanup)

static int log_commits(git_repository *repo, size_t limit, kstring_t *out) {
    GIT_REVWALK_CLEANUP git_revwalk *walker = NULL;
    LOG_DECO_LIST_CLEANUP log_deco_list_t decos = {NULL, 0};
    git_oid oid;
    size_t count = 0;
    size_t walked = 0;
    int ret = 0;

    /* Decorations are needed for every emitted commit; collect them once. */
    ret = collect_log_decorations(repo, &decos.items, &decos.n);
    GH_CHECK_RET(ret, "collect_log_decorations");

    /* Create a revision walker */
    ret = git_revwalk_new(&walker, repo);
    GH_CHECK_RET(ret, "git_revwalk_new");

    /* Push HEAD as the starting point */
    ret = git_revwalk_push_head(walker);
    GH_CHECK_RET(ret, "git_revwalk_push_head");

    /* Do NOT call git_revwalk_sorting: any sort mode sets walk->limited,
     * which makes libgit2 eagerly traverse the ENTIRE reachable history
     * (limit_list) before emitting — ~1.5M commits / tens of seconds on
     * linux.git.  The default unsorted walk is already lazy and
     * date-ordered (parents are inserted by commit time as discovered),
     * matching `git log`'s default order closely enough for -n30. */

    /* Iterate through commits */
    while ((ret = git_revwalk_next(&oid, walker)) == 0) {
        walked++;
        if (count >= limit)
            break;

        /* Lookup the commit */
        GIT_COMMIT_CLEANUP git_commit *commit = NULL;
        ret = git_commit_lookup(&commit, repo, &oid);
        if (ret < 0) {
            GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, ret, "git_commit_lookup");
            ret = 0;
            continue;
        }

        /* %h: abbreviated hash, like `git log --format=%h` */
        CLEANUP_GIT_BUF git_buf sid = GIT_BUF_INIT;
        ret = git_object_short_id(&sid, (git_object *)commit);
        if (ret < 0) {
            GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, ret, "git_object_short_id");
            ret = 0;
            continue;
        }

        /* Get author name */
        const git_signature *author = git_commit_author(commit);
        const char *author_name = author ? author->name : "";

        /* Get author timestamp */
        int64_t author_time = author ? author->when.time : 0;

        /* Get commit subject */
        const char *message = git_commit_message(commit);
        const char *subject = message ? message : "";
        const char *newline = strchr(subject, '\n');
        size_t subject_len = newline ? (size_t)(newline - subject) : strlen(subject);

        /* Full hex for decoration lookup */
        char full_hex[GIT_OID_HEXSZ + 1];
        git_oid_tostr(full_hex, sizeof(full_hex), &oid);

        /* Format: %h%x0c%D%x0c%x0c%aN%x0c%at%x0c%s\n */
        kputs(sid.ptr, out);
        kputc('\x0c', out);
        char *deco = log_decorations_for(decos.items, decos.n, full_hex);
        if (deco) {
            kputs(deco, out);
            free(deco);
        }
        kputc('\x0c', out);
        kputc('\x0c', out);
        kputs(author_name, out);
        kputc('\x0c', out);
        kputl((long)author_time, out);
        kputc('\x0c', out);
        kputsn(subject, subject_len, out);
        kputc('\n', out);

        count++;
    }

    GH_LOG(GH_LOG_LEVEL_INFO, "log_commits: emitted %zu, walked %zu",
           count, walked);

    /* GIT_ITEROVER is expected when we've walked all commits; ret==0
     * means we stopped early at the limit. */
    if (ret == GIT_ITEROVER || ret == 0)
        ret = 0;
    else
        GH_LOG_GIT_ERR_AT(GH_LOG_LEVEL_WARN, ret, "git_revwalk_next");

    return ret;
}

static int log_head_subject(git_repository *repo, kstring_t *out, const char *target) {
    git_reference *head = NULL;
    git_object *obj = NULL;
    git_commit *commit = NULL;
    int error;

    error = git_reference_lookup(&head, repo, target);
    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_reference_lookup(%s)", target);
        return error;
    }

    error = git_reference_peel(&obj, head, GIT_OBJECT_COMMIT);
    git_reference_free(head);

    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_reference_peel(%s -> commit)", target);
        return error;
    }

    commit = (git_commit *)obj;

    kputs(git_commit_summary(commit), out);

    git_commit_free(commit);

    return 0;
}

int task_head_subject(git_repository *repo, kstring_t *out, void *arg) {
    return log_head_subject(repo, out, "HEAD");
}

/* "%h %s" of HEAD, like `git log -1 --format="%h %s"'. */
int task_head_log_line(git_repository *repo, kstring_t *out, void *arg) {
    (void)arg;
    GIT_OBJECT_CLEANUP git_object *obj = NULL;
    int rc = git_revparse_single(&obj, repo, "HEAD");
    GH_CHECK_RET(rc, "git_revparse_single(HEAD)");
    git_buf sid = GIT_BUF_INIT;
    if (git_object_short_id(&sid, obj) != 0) {
        git_buf_dispose(&sid);
        GH_LOG_ERROR("git_object_short_id failed");
        return -1;
    }
    kputs(sid.ptr, out);
    kputc(' ', out);
    git_buf_dispose(&sid);
    return log_head_subject(repo, out, "HEAD");
}

int task_log(git_repository *repo, kstring_t *out, void *arg) {
    return log_commits(repo, 30, out);
}

int task_upstream_subj(git_repository *repo, kstring_t *out, void *arg) {
    char *target = (char *)arg;
    return log_head_subject(repo, out, target);
}
