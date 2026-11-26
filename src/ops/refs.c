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
    git_repository *repo;
    const git_oid *target;
    char *match;
} find_tag_ctx;

static const char *shorten_upstream(const char *name) {
    if (strncmp(name, "refs/remotes/", sizeof("refs/remotes/") - 1) == 0)
        return name + sizeof("refs/remotes/") - 1;
    if (strncmp(name, "refs/heads/", sizeof("refs/heads/") - 1) == 0)
        return name + sizeof("refs/heads/") - 1;
    return name;
}

static int append_branch_record(git_repository *repo, git_reference *ref,
                                kstring_t *out) {
    const char *refname = git_reference_name(ref);
    const char *short_name = NULL;
    const char *up_name = NULL;
    const char *subject = "";
    CLEANUP_GIT_BUF git_buf up_buf = GIT_BUF_INIT;
    GIT_COMMIT_CLEANUP git_commit *commit = NULL;
    git_oid oid, up_oid;
    size_t ahead = 0, behind = 0;
    int track = 0;              /* 0 = none, 1 = counts, 2 = gone */
    int is_head, have_oid, ret;

    ret = git_branch_name(&short_name, ref);
    GH_CHECK_RET(ret, "git_branch_name(%s)", refname);

    is_head = (git_branch_is_head(ref) == 1);

    /* Reads branch.<name>.remote/merge from config. Does NOT require the
     * upstream ref to exist, which is what lets us report [gone]. */
    ret = git_branch_upstream_name(&up_buf, repo, refname);
    if (ret == 0) {
        up_name = up_buf.ptr;
    } else if (ret == GIT_ENOTFOUND) {
        git_error_clear();
    } else {
        GH_LOG_GIT_ERR(ret, "git_branch_upstream_name(%s)", refname);
        return ret;
    }

    /* name_to_id resolves symbolic refs too. */
    have_oid = (git_reference_name_to_id(&oid, repo, refname) == 0);
    if (!have_oid) {
        GH_LOG_DEBUG("cannot resolve %s to an oid", refname);
        git_error_clear();
    }

    if (up_name && have_oid) {
        if (git_reference_name_to_id(&up_oid, repo, up_name) == 0) {
            ret = git_graph_ahead_behind(&ahead, &behind, repo, &oid, &up_oid);
            GH_CHECK_RET(ret, "git_graph_ahead_behind(%s, %s)", refname, up_name);
            track = 1;
        } else {
            GH_LOG_DEBUG("upstream %s of %s is gone", up_name, refname);
            git_error_clear();
            track = 2;
        }
    }

    if (have_oid && git_commit_lookup(&commit, repo, &oid) == 0) {
        const char *s = git_commit_summary(commit);
        if (s)
            subject = s;
    } else {
        GH_LOG_DEBUG("no commit summary available for %s", refname);
        git_error_clear();
    }

    /* Everything is computed; now write the record. */
    kputs(is_head ? "*" : " ", out);          NUL(out);
    kputs(short_name, out);                   NUL(out);
    kputs(refname, out);                      NUL(out);
    kputs(up_name ? shorten_upstream(up_name) : "", out);  NUL(out);
    kputs(up_name ? up_name : "", out);       NUL(out);

    if (track == 1 && ahead && behind)
        ksprintf(out, "[ahead %zu, behind %zu]", ahead, behind);
    else if (track == 1 && ahead)
        ksprintf(out, "[ahead %zu]", ahead);
    else if (track == 1 && behind)
        ksprintf(out, "[behind %zu]", behind);
    else if (track == 2)
        kputs("[gone]", out);

    /* %00%00%00%00: one separator after track, two empty fields, and
     * one separator before subject. */
    NUL(out); NUL(out); NUL(out); NUL(out);

    kputs(subject, out);
    kputc('\n', out);
    return 0;
}

/* git for-each-ref '--format=%(HEAD)%00%(refname:short)%00%(refname)%00
 *   %(upstream:short)%00%(upstream)%00%(upstream:track)%00%00%00%00%(subject)'
 *   refs/heads */
static int refs_branch_list(git_repository *repo, kstring_t *out) {
    GIT_BRANCH_ITERATOR_CLEANUP git_branch_iterator *iter = NULL;
    int ret;

    ret = git_branch_iterator_new(&iter, repo, GIT_BRANCH_LOCAL);
    GH_CHECK_RET(ret, "git_branch_iterator_new");

    for (;;) {
        GIT_REFERENCE_CLEANUP git_reference *ref = NULL;
        git_branch_t type;
        ret = git_branch_next(&ref, &type, iter);
        if (ret == GIT_ITEROVER)
            return 0;
        GH_CHECK_RET(ret, "git_branch_next");
        ret = append_branch_record(repo, ref, out);
        if (ret < 0) {
            GH_LOG_ERROR("append_branch_record(%s) failed: code=%d",
                         git_reference_name(ref), ret);
            return ret;
        }
    }
}

/* git rev-parse --verify refs/tags/master */
static int refs_tag_master_oid(git_repository *repo, kstring_t *out) {
    return git_ref_oid(repo, "refs/tags/master", out);
}

/* git rev-parse --verify <spec>
 * Appends "<oid>\n" on success. Returns < 0 if the spec doesn't resolve. */
static int refs_rev_parse_verify(git_repository *repo, const char *spec,
                                kstring_t *out) {
    git_object *obj = NULL;
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    int ret;

    ret = git_revparse_single(&obj, repo, spec);
    GH_CHECK_RET(ret, "git_revparse_single(%s)", spec);

    git_oid_tostr(hex, sizeof(hex), git_object_id(obj));
    kputs(hex, out);
    kputc('\n', out);

    git_object_free(obj);
    return 0;
}
static int tag_cb(const char *name, git_oid *oid, void *payload)
{
    find_tag_ctx *ctx = payload;
    git_object *obj = NULL, *commit = NULL;
    int ret = 0;

    if (git_object_lookup(&obj, ctx->repo, oid, GIT_OBJECT_ANY) < 0) {
        GH_LOG_DEBUG("tag %s: object lookup failed, skipping", name);
        return 0;
    }

    if (git_object_peel(&commit, obj, GIT_OBJECT_COMMIT) == 0 &&
        git_oid_equal(git_object_id(commit), ctx->target)) {
        const char *n = name;
        if (strncmp(n, "refs/tags/", 10) == 0)
            n += 10;
        ctx->match = strdup(n);
        if (!ctx->match)
            GH_LOG_ERROR("strdup failed for tag %s", n);
        ret = 1; /* nonzero stops git_tag_foreach */
    }

    if (commit) git_object_free(commit);
    git_object_free(obj);
    return ret;
}

static int refs_tag_desc_if_match(git_repository *repo, kstring_t *out) {
    git_object *head = NULL;
    find_tag_ctx ctx = {.repo = repo};
    int ret;

    ret = git_revparse_single(&head, repo, "HEAD");
    GH_CHECK_RET(ret, "git_revparse_single(HEAD)");

    ctx.target = git_object_id(head);

    ret = git_tag_foreach(repo, tag_cb, &ctx);
    git_object_free(head);
    if (ret < 0 && ret != GIT_ENOTFOUND) {
        GH_LOG_GIT_ERR(ret, "git_tag_foreach");
        return ret;
    }

    if (ctx.match) {
        GH_LOG_DEBUG("HEAD is tagged: %s", ctx.match);
        kputs(ctx.match, out);
        free(ctx.match);
    }

    return 0;
}

static int refs_tag_desc(git_repository *repo, kstring_t *out) {
    /* `git describe --long --tags HEAD` via the git CLI: libgit2's
     * git_describe_commit is ~100x slower on huge repos without a
     * commit-graph (26s vs 0.3s on linux.git), and reimplementing
     * git's candidate selection is error-prone.  Failure (no
     * reachable tag, or git missing) just means no description. */
    char *argv[] = { "git", "describe", "--long", "--tags", "HEAD", NULL };
    size_t start = out->l;

    if (run_git_capture(repo, out, argv) < 0)
        return 0;

    while (out->l > start &&
           (out->s[out->l - 1] == '\n' || out->s[out->l - 1] == '\r'))
        out->l--;
    if (out->s)
        out->s[out->l] = '\0';
    return 0;
}

static int refs_branch_upstream_name(git_repository *repo, const char *branch_name, kstring_t *out) {
    git_reference *branch = NULL;
    git_reference *upstream = NULL;
    const char *name = NULL;
    int ret;

    ret = git_branch_lookup(&branch, repo, branch_name, GIT_BRANCH_LOCAL);
    GH_CHECK_RET(ret, "git_branch_lookup(%s)", branch_name);

    ret = git_branch_upstream(&upstream, branch);
    git_reference_free(branch);
    GH_CHECK_RET(ret, "git_branch_upstream(%s)", branch_name);   /* ENOTFOUND: no upstream */

    ret = git_branch_name(&name, upstream);
    if (ret == 0)
        kputs(name, out);
    else
        GH_LOG_GIT_ERR(ret, "git_branch_name(upstream of %s)", branch_name);

    git_reference_free(upstream);
    return ret;
}
static int refs_symbolic_ref_short_head(git_repository *repo, kstring_t *out) {
    git_reference *head_ref = NULL;
    git_reference *resolved_ref = NULL;
    const char *target = NULL;
    int error;

    error = git_reference_lookup(&head_ref, repo, "HEAD");
    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_reference_lookup(HEAD)");
        return error;
    }

    if (git_reference_type(head_ref) != GIT_REFERENCE_SYMBOLIC) {
        GH_LOG_DEBUG("HEAD is not a symbolic ref (detached HEAD)");
        git_reference_free(head_ref);
        return GIT_ENOTFOUND;
    }

    target = git_reference_symbolic_target(head_ref);
    if (!target) {
        GH_LOG_ERROR("HEAD is symbolic but has no target");
        git_reference_free(head_ref);
        return GIT_ERROR;
    }

    error = git_reference_lookup(&resolved_ref, repo, target);
    if (error != 0) {
        const char *shorthand = target;
        if (strncmp(target, "refs/heads/", 11) == 0) {
            shorthand = target + 11;
        }
        GH_LOG_DEBUG("HEAD -> %s does not resolve (unborn branch?), using '%s'",
                     target, shorthand);
        kputs(shorthand, out);
        git_reference_free(head_ref);
        return 0;
    }

    kputs(git_reference_shorthand(resolved_ref), out);

    git_reference_free(resolved_ref);
    git_reference_free(head_ref);

    return 0;
}

int task_rev_head(git_repository *repo, kstring_t *out, void *arg) {
    char *oid_str = (char *)arg;
    return git_rev_head(repo, oid_str);
}

int task_symbolic_ref_short_head(git_repository *repo, kstring_t *out, void *arg) {
    return refs_symbolic_ref_short_head(repo, out);
}

int task_branch_upstream_name(git_repository *repo, kstring_t *out, void *arg) {
    char *branch_name = (char *)arg;
    return refs_branch_upstream_name(repo, branch_name, out);
}

int task_branch_list(git_repository *repo, kstring_t *out, void *arg) {
    return refs_branch_list(repo, out);
}

int task_rev_parse_verify(git_repository *repo, kstring_t *out, void *arg) {
    return refs_rev_parse_verify(repo, "HEAD~30", out);
}

int task_rev_parse_short_head(git_repository *repo, kstring_t *out, void *arg) {
    return git_rev_parse_short_head(repo, out);
}

int task_tag_master(git_repository *repo, kstring_t *out, void *arg) {
    return refs_tag_master_oid(repo, out);
}

int task_tag_origin_master(git_repository *repo, kstring_t *out, void *arg) {
    return git_ref_oid(repo, "refs/tags/origin/master", out);
}

int task_tag_origin_head(git_repository *repo, kstring_t *out, void *arg) {
    return git_ref_oid(repo, "refs/tags/origin/HEAD", out);
}

int task_origin_head(git_repository *repo, kstring_t *out, void *arg) {
    return git_origin_head(repo, out);
}

int task_upstream_branch_master(git_repository *repo, kstring_t *out, void *arg) {
    return git_upstream_branch(repo, "master", out);
}

int task_tag_desc(git_repository *repo, kstring_t *out, void *arg) {
    return refs_tag_desc(repo, out);
}

int task_tag_desc_if_match(git_repository *repo, kstring_t *out, void *arg) {
    return refs_tag_desc_if_match(repo, out);
}
