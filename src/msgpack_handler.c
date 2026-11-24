#include "codes.h"
#include "kstring.h"
#include "util.h"
#include <msgpack.h>
#include <msgpack/object.h>
#include <msgpack/sbuffer.h>
#include <stdint.h>
#include <string.h>
#include <uv.h>
#include "msgpack_handler.h"
#include "git_handler.h"

#define MSGBUF_CLEANUP __attribute__((cleanup(msgpack_sbuffer_destroy)))
#define MSG_UNPACKED_CLEANUP __attribute__((cleanup(msgpack_unpacked_destroy)))


static void append_key_val_str(msgpack_packer *packer, enum MAGIT_RES_KEY key, kstring_t *val) {
    msgpack_pack_int(packer, key);
    if (val) {
        msgpack_pack_str(packer, val->l);
        msgpack_pack_str_body(packer, val->s, val->l);
    } else {
        msgpack_pack_str(packer, 0);
    }
}

static void append_key_val_int(msgpack_packer *packer, enum MAGIT_RES_KEY key, uint64_t val) {
    msgpack_pack_int(packer, key);
    msgpack_pack_int(packer, val);
}

static msgpack_sbuffer msgpack_handler_buf_create(magit_res_T *res) {
    msgpack_sbuffer buf;
    msgpack_sbuffer_init(&buf);
    msgpack_packer packer;
    msgpack_packer_init(&packer, &buf, msgpack_sbuffer_write);
    msgpack_pack_map(&packer, 28);
    append_key_val_int(&packer, MAGIT_RES_KEY_ID, res->id);
    append_key_val_str(&packer, MAGIT_RES_KEY_GIT_ROOT, res->git_root);
    append_key_val_str(&packer, MAGIT_RES_KEY_REV_HEAD, res->rev_head);
    append_key_val_str(&packer, MAGIT_RES_KEY_LIST_Z, res->list_z);
    append_key_val_str(&packer, MAGIT_RES_KEY_BRANCH, res->branch);
    append_key_val_str(&packer, MAGIT_RES_KEY_HEAD_LOG_LINE, res->head_log_line);
    append_key_val_str(&packer, MAGIT_RES_KEY_UPSTREAM_BRANCH, res->upstream_branch);
    append_key_val_str(&packer, MAGIT_RES_KEY_UPSTREAM_SUBJ, res->upstream_subj);
    append_key_val_str(&packer, MAGIT_RES_KEY_TAG_DESC, res->tag_desc);
    append_key_val_str(&packer, MAGIT_RES_KEY_OPT_TAG_DESC_HEAD, res->opt_tag_desc_head);
    append_key_val_str(&packer, MAGIT_RES_KEY_VERSION, res->version);
    append_key_val_str(&packer, MAGIT_RES_KEY_WORKTREE_PORCELAIN, res->worktree_porcelain);
    append_key_val_str(&packer, MAGIT_RES_KEY_DOT_GIT_DIR, res->dot_git_dir);
    append_key_val_str(&packer, MAGIT_RES_KEY_CONFIG_STATUS_SHOW_UNTRACKED_FILES, res->config_status_show_untracked_files);
    append_key_val_str(&packer, MAGIT_RES_KEY_STATUS, res->status);
    append_key_val_str(&packer, MAGIT_RES_KEY_DIFF, res->diff);
    append_key_val_str(&packer, MAGIT_RES_KEY_STAGED, res->staged);
    append_key_val_int(&packer, MAGIT_RES_KEY_IS_BARE, res->is_bare);
    append_key_val_str(&packer, MAGIT_RES_KEY_STASH, res->stash);
    append_key_val_str(&packer, MAGIT_RES_KEY_BRANCHES, res->branches);
    append_key_val_str(&packer, MAGIT_RES_KEY_REV_IDX, res->revision_by_idx);
    append_key_val_str(&packer, MAGIT_RES_KEY_LOGS, res->logs);
    append_key_val_str(&packer, MAGIT_RES_KEY_REV_SHORT_HEAD, res->rev_short_head);
    append_key_val_str(&packer, MAGIT_RES_KEY_TAG_MASTER, res->tag_master);
    append_key_val_str(&packer, MAGIT_RES_KEY_TAG_ORIGIN_MASTER, res->tag_origin_master);
    append_key_val_str(&packer, MAGIT_RES_KEY_ORIGIN_HEAD, res->origin_head);
    append_key_val_str(&packer, MAGIT_RES_KEY_TAG_ORIGIN_HEAD, res->tag_origin_head);
    append_key_val_str(&packer, MAGIT_RES_KEY_UPSTREAM_BRANCH_MASTER, res->upstream_branch_master);
    return buf;
}


static void print_msgpack_bytes(const char *data, size_t size) {
    msgpack_unpacked result;
    msgpack_unpacked_init(&result);

    if (msgpack_unpack_next(&result, data, size, NULL) != MSGPACK_UNPACK_SUCCESS) {
        printf("Failed to unpack\n");
        msgpack_unpacked_destroy(&result);
        return;
    }

    msgpack_object obj = result.data;

    if (obj.type != MSGPACK_OBJECT_MAP) {
        printf("Expected a map\n");
        msgpack_unpacked_destroy(&result);
        return;
    }

    for (uint32_t i = 0; i < obj.via.map.size; i++) {
        msgpack_object key = obj.via.map.ptr[i].key;
        msgpack_object val = obj.via.map.ptr[i].val;

        if (key.type == MSGPACK_OBJECT_POSITIVE_INTEGER) {
            printf("key: %llu, ", (unsigned long long)key.via.u64);
        }

        switch (val.type) {
        case MSGPACK_OBJECT_POSITIVE_INTEGER:
            printf("value: %llu\n", (unsigned long long)val.via.u64);
            break;

        case MSGPACK_OBJECT_STR:
            printf("value: %.*s\n", val.via.str.size, val.via.str.ptr);
            break;

        default:
            printf("unsupported value type\n");
            break;
        }
    }
    msgpack_unpacked_destroy(&result);
}

int msgpack_handler_send(magit_res_T *res) {
    MSGBUF_CLEANUP msgpack_sbuffer msg = msgpack_handler_buf_create(res);

    uint32_t len = (uint32_t)msg.size;

    uint8_t header[4] = {
        (uint8_t)((len >> 24) & 0xff),
        (uint8_t)((len >> 16) & 0xff),
        (uint8_t)((len >> 8) & 0xff),
        (uint8_t)(len & 0xff)
    };

    fwrite(header, 1, sizeof(header), stdout);
    fwrite(msg.data, 1, msg.size, stdout);

    // print_msgpack_bytes(msg.data, msg.size);

    fflush(stdout);

    return 0;
}

/* Sends {0: id, 1: ok, 2: <data>} where <data> is one already-packed
 * msgpack value whose raw bytes are appended verbatim. */
int msgpack_handler_send_op_result(uint64_t id, int ok,
                                   const unsigned char *data, size_t data_len) {
    MSGBUF_CLEANUP msgpack_sbuffer buf;
    msgpack_sbuffer_init(&buf);
    msgpack_packer packer;
    msgpack_packer_init(&packer, &buf, msgpack_sbuffer_write);

    msgpack_pack_map(&packer, 3);
    msgpack_pack_int(&packer, MAGIT_OP_KEY_ID);
    msgpack_pack_uint64(&packer, id);
    msgpack_pack_int(&packer, MAGIT_OP_KEY_OK);    /* 1 */
    msgpack_pack_int(&packer, ok ? 1 : 0);
    msgpack_pack_int(&packer, MAGIT_OP_KEY_DATA);  /* 2 */
    if (data && data_len)
        msgpack_sbuffer_write(&buf, (const char *)data, data_len);
    else
        msgpack_pack_nil(&packer);

    uint32_t len = (uint32_t)buf.size;
    uint8_t header[4] = {
        (uint8_t)((len >> 24) & 0xff),
        (uint8_t)((len >> 16) & 0xff),
        (uint8_t)((len >> 8) & 0xff),
        (uint8_t)(len & 0xff)
    };
    fwrite(header, 1, sizeof(header), stdout);
    fwrite(buf.data, 1, buf.size, stdout);
    fflush(stdout);
    return 0;
}

int msgpack_handler_send_error(uint64_t id, const char *msg) {
    msgpack_sbuffer buf;
    msgpack_sbuffer_init(&buf);
    msgpack_packer packer;
    msgpack_packer_init(&packer, &buf, msgpack_sbuffer_write);
    msgpack_pack_map(&packer, 2);
    msgpack_pack_int(&packer, MAGIT_RES_KEY_ID);
    msgpack_pack_uint64(&packer, id);
    msgpack_pack_int(&packer, MAGIT_RES_KEY_ERROR);
    msgpack_pack_str(&packer, strlen(msg));
    msgpack_pack_str_body(&packer, msg, strlen(msg));

    uint32_t len = (uint32_t)buf.size;
    uint8_t header[4] = {
        (uint8_t)((len >> 24) & 0xff),
        (uint8_t)((len >> 16) & 0xff),
        (uint8_t)((len >> 8) & 0xff),
        (uint8_t)(len & 0xff)
    };
    fwrite(header, 1, sizeof(header), stdout);
    fwrite(buf.data, 1, buf.size, stdout);
    fflush(stdout);
    msgpack_sbuffer_destroy(&buf);
    return 0;
}

int msgpack_handler_recv(uv_loop_t *loop, const char *data, size_t len) {

    MSG_UNPACKED_CLEANUP msgpack_unpacked result;
    msgpack_unpacked_init(&result);

    if (msgpack_unpack_next(&result, data, len, NULL) != MSGPACK_UNPACK_SUCCESS) {
        return -1;
    }

    msgpack_object *obj = &result.data;
    if (obj->type != MSGPACK_OBJECT_MAP) {
        return -1;
    }

    uint64_t id = 0;
    uint64_t cmd = 0;
    STR_CLEANUP kstring_t *pwd = NULL;
    STR_CLEANUP kstring_t *op = NULL;
    unsigned char *args = NULL;
    size_t args_len = 0;

    for (uint32_t i = 0; i < obj->via.map.size; i++) {
        msgpack_object key = obj->via.map.ptr[i].key;
        msgpack_object val = obj->via.map.ptr[i].val;

        if (key.type != MSGPACK_OBJECT_POSITIVE_INTEGER) {
            return ERR_INVALID_KEY_TYPE;
        }

        switch ((enum MSGKEY)key.via.u64) {
        case MSGKEY_ID_UINT:
            if (val.type != MSGPACK_OBJECT_POSITIVE_INTEGER) {
                return ERR_INVALID_KEY_VAL_TYPE;
            }
            id = val.via.u64;
            break;
        case MSGKEY_CMD_UINT:
            if (val.type != MSGPACK_OBJECT_POSITIVE_INTEGER) {
                return ERR_INVALID_CMD_VAL_TYPE;
            }
            cmd = val.via.u64;
            break;
        case MSGKEY_PWD_STR:
            if (val.type != MSGPACK_OBJECT_STR) {
                return ERR_INVALID_PWD_VAL_TYPE;
            }
            pwd = str_create(val.via.str.ptr, val.via.str.size);
            break;
        case MSGKEY_OP_STR:
            if (val.type != MSGPACK_OBJECT_STR) {
                return ERR_INVALID_KEY_VAL_TYPE;
            }
            op = str_create(val.via.str.ptr, val.via.str.size);
            break;
        case MSGKEY_ARGS_MAP:
            /* Re-pack the args object into owned bytes; the unpacked
             * result (and its zone) dies at scope exit. */
            {
                MSGBUF_CLEANUP msgpack_sbuffer buf;
                msgpack_sbuffer_init(&buf);
                msgpack_packer packer;
                msgpack_packer_init(&packer, &buf, msgpack_sbuffer_write);
                if (msgpack_pack_object(&packer, val) < 0)
                    return ERR_UNEXPECTED_MSG;
                args_len = buf.size;
                args = malloc(args_len ? args_len : 1);
                if (!args)
                    return ERR_UNEXPECTED_MSG;
                memcpy(args, buf.data, args_len);
            }
            break;
        };
    }

    if (id == 0) {
        free(args);
        return ERR_UNEXPECTED_MSG;
    }

    /* Op-based request: {id, op, args?} takes precedence over cmd.
     * queue_op takes ownership of args and copies the op name;
     * pwd ownership transfers as usual. */
    if (op && op->l > 0) {
        return git_handler_queue_op(loop, id, op->s, args, args_len,
                                    xfer(pwd));
    }

    if (cmd == 0) {
        msgpack_handler_send_error(id, "missing cmd");
        free(args);
        return ERR_UNEXPECTED_MSG;
    }

    switch ((enum CMD)cmd) {
    case CMD_GIT_STATUS:
        git_handler_queue_git_status(loop, id, xfer(pwd));
        free(args);
        return 0;
    }

    msgpack_handler_send_error(id, "unknown cmd");
    free(args);
    return ERR_UNEXPECTED_MSG;
}
