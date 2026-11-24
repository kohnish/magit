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

static int git_config_list_z(git_repository *repo, kstring_t *out) {
    git_config *cfg = NULL;
    git_config_iterator *iter = NULL;
    git_config_entry *entry = NULL;
    int error;

    error = git_repository_config(&cfg, repo);
    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_repository_config");
        return error;
    }

    error = git_config_iterator_new(&iter, cfg);
    if (error != 0) {
        GH_LOG_GIT_ERR(error, "git_config_iterator_new");
        git_config_free(cfg);
        return error;
    }

    while ((error = git_config_next(&entry, iter)) == 0) {
        kputs(entry->name, out);
        kputc('\n', out);
        if (entry->value) {
            kputs(entry->value, out);
        }
        kputc('\0', out);
    }

    git_config_iterator_free(iter);
    git_config_free(cfg);

    if (error != GIT_ITEROVER)
        GH_LOG_GIT_ERR(error, "git_config_next");

    return (error == GIT_ITEROVER) ? 0 : error;
}

int task_config_list_z(git_repository *repo, kstring_t *out, void *arg) {
    return git_config_list_z(repo, out);
}
