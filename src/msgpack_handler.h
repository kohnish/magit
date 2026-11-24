/* { */
/*     "id": 1, */
/*     "cmd": 1 */

/* } */

#include "kstring.h"
#include <stdint.h>
#include <uv.h>

typedef struct magit_res_T {
    uint64_t id;
    kstring_t *git_root;
    kstring_t *rev_head;
    kstring_t *list_z;
    kstring_t *branch;
    kstring_t *upstream_branch;
    kstring_t *head_log_line;
    kstring_t *upstream_subj;
    kstring_t *tag_desc;
    kstring_t *opt_tag_desc_head;
    kstring_t *version;
    kstring_t *worktree_porcelain;
    kstring_t *dot_git_dir;
    kstring_t *config_status_show_untracked_files;
    kstring_t *status;
    kstring_t *diff;
    kstring_t *staged;
    uint64_t is_bare;
    kstring_t *stash;
    kstring_t *branches;
    kstring_t *revision_by_idx;
    kstring_t *logs;
    kstring_t *rev_short_head;
    kstring_t *tag_master;
    kstring_t *tag_origin_master;
    kstring_t *origin_head;
    kstring_t *tag_origin_head;
    kstring_t *upstream_branch_master;
} magit_res_T;

#include <msgpack.h>

enum MAGIT_RES_KEY {
    MAGIT_RES_KEY_ID = 0,
    MAGIT_RES_KEY_GIT_ROOT,
    MAGIT_RES_KEY_REV_HEAD,
    MAGIT_RES_KEY_MAGIT_EXTENSION,
    MAGIT_RES_KEY_LIST_Z,
    MAGIT_RES_KEY_BRANCH,
    MAGIT_RES_KEY_HEAD_LOG_LINE,
    MAGIT_RES_KEY_UPSTREAM_BRANCH,
    MAGIT_RES_KEY_UPSTREAM_SUBJ,
    MAGIT_RES_KEY_TAG_DESC,
    MAGIT_RES_KEY_OPT_TAG_DESC_HEAD,
    MAGIT_RES_KEY_VERSION,
    MAGIT_RES_KEY_WORKTREE_PORCELAIN,
    MAGIT_RES_KEY_DOT_GIT_DIR,
    MAGIT_RES_KEY_CONFIG_STATUS_SHOW_UNTRACKED_FILES,
    MAGIT_RES_KEY_STATUS,
    MAGIT_RES_KEY_DIFF,
    MAGIT_RES_KEY_STAGED,
    MAGIT_RES_KEY_IS_BARE,
    MAGIT_RES_KEY_STASH,
    MAGIT_RES_KEY_BRANCHES,
    MAGIT_RES_KEY_REV_IDX,
    MAGIT_RES_KEY_LOGS,
    MAGIT_RES_KEY_REV_SHORT_HEAD,
    MAGIT_RES_KEY_TAG_MASTER,
    MAGIT_RES_KEY_TAG_ORIGIN_MASTER,
    MAGIT_RES_KEY_ORIGIN_HEAD,
    MAGIT_RES_KEY_TAG_ORIGIN_HEAD,
    MAGIT_RES_KEY_UPSTREAM_BRANCH_MASTER,
    MAGIT_RES_KEY_ERROR,
};

/* Keys in the op-result envelope {id, ok, data}; unrelated to the
 * positional MAGIT_RES_KEY_* status-bundle schema. */
enum MAGIT_OP_KEY {
    MAGIT_OP_KEY_ID = 0,
    MAGIT_OP_KEY_OK,
    MAGIT_OP_KEY_DATA,
};

int msgpack_handler_recv(uv_loop_t *loop, const char *data, size_t len);
int msgpack_handler_send(magit_res_T *res);
int msgpack_handler_send_error(uint64_t id, const char *msg);
int msgpack_handler_send_op_result(uint64_t id, int ok,
                                   const unsigned char *data, size_t data_len);
