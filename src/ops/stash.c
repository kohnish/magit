#include <git2.h>
#include <git2/sys/errors.h>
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

/* git rev-parse --verify refs/stash */
static int get_stash_oid(git_repository *repo, kstring_t *out) {
    return get_ref_oid(repo, "refs/stash", out);
}


int task_stash_oid(git_repository *repo, kstring_t *out, void *arg) {
    return get_stash_oid(repo, out);
}
