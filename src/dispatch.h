int dispatch_queue_status(uv_loop_t *loop, u_int64_t id, kstring_t *pwd);
int dispatch_queue_op(uv_loop_t *loop, uint64_t id, const char *op,
                         unsigned char *args, size_t args_len,
                         kstring_t *pwd);
int repo_init(const char *path);
void repo_deinit();
