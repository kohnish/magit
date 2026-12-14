#include <git2.h>
#include <khash.h>
#include <msgpack.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <uv.h>
#ifdef _WIN32
#include <fcntl.h> /* _O_BINARY */
#include <io.h> /* _get_osfhandle, _read, _setmode */
#include <windows.h>
#include <process.h> /* _beginthreadex */
#endif
#include "platform.h"
#include "msgpack_handler.h"
#include <git2/sys/errors.h>
#include "dispatch.h"

#define MAX_MESSAGE_SIZE (64 * 1024)
#define LENGTH_SIZE 4

enum parser_state {
    READ_LENGTH,
    READ_PAYLOAD
};

static enum parser_state g_state = READ_LENGTH;
#ifndef _WIN32
static char g_read_buffer[65536];
#endif
static unsigned char g_length_buf[LENGTH_SIZE];
static size_t g_length_received = 0;
static char g_payload_buf[MAX_MESSAGE_SIZE];
static uint32_t g_payload_length = 0;
static size_t g_payload_received = 0;

static void protocol_error(uv_stream_t *stream, const char *msg) {
    fprintf(stderr, "protocol error: %s\n", msg);
    if (stream)
        uv_close((uv_handle_t *)stream, NULL);
    else
        exit(1);
}

static void reset_parser(void) {
    g_state = READ_LENGTH;
    g_length_received = 0;
    g_payload_length = 0;
    g_payload_received = 0;
}

static void consume_bytes(uv_loop_t *loop, uv_stream_t *stream,
                          const unsigned char *data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        if (g_state == READ_LENGTH) {
            size_t need = LENGTH_SIZE - g_length_received;
            size_t available = len - offset;
            size_t copy = need < available ? need : available;
            memcpy(g_length_buf + g_length_received, data + offset, copy);
            g_length_received += copy;
            offset += copy;
            if (g_length_received < LENGTH_SIZE) {
                continue;
            }

            uint32_t network_length = 0;
            memcpy(&network_length, g_length_buf, sizeof(network_length));
            g_payload_length = ntohl(network_length);
            if (g_payload_length == 0) {
                protocol_error(stream, "zero length message");
                return;
            }
            if (g_payload_length > MAX_MESSAGE_SIZE) {
                protocol_error(stream, "message too large");
                return;
            }
            g_payload_received = 0;
            g_state = READ_PAYLOAD;
        }

        if (g_state == READ_PAYLOAD) {
            size_t need = g_payload_length - g_payload_received;
            size_t available = len - offset;
            size_t copy = need < available ? need : available;
            memcpy(g_payload_buf + g_payload_received, data + offset, copy);
            g_payload_received += copy;
            offset += copy;
            if (g_payload_received < g_payload_length) {
                continue;
            }
            msgpack_handler_recv(loop, g_payload_buf, g_payload_length);
            reset_parser();
        }
    }
}

#ifndef _WIN32
static void alloc_buffer(uv_handle_t *handle, size_t suggested_size, uv_buf_t *buf) {
    (void)handle;
    (void)suggested_size;
    *buf = uv_buf_init(g_read_buffer, sizeof(g_read_buffer));
}

static void read_stdin(uv_stream_t *stream, ssize_t nread, const uv_buf_t *buf) {
    if (nread < 0) {
        uv_close((uv_handle_t *)stream, NULL);
        return;
    }
    if (nread == 0) {
        return;
    }
    consume_bytes(stream->loop, stream, (unsigned char *)buf->base, (size_t)nread);
}
#endif

static void on_signal(uv_signal_t *handle, int signum) {
    if (signum == SIGINT) {
        uv_stop(handle->loop);
    }
}

#ifdef _WIN32
/* libuv cannot read from a pipe on Windows (uv_pipe_open requires an
 * overlapped handle that a CRT stdin pipe does not have), so stdin is
 * drained on a plain reader thread instead.  msgpack_handler_recv only
 * parses and queues work via uv_queue_work, which is thread-safe. */
static unsigned __cdecl stdin_reader(void *param) {
    uv_loop_t *loop = param;
    unsigned char buf[65536];
    for (;;) {
        int n = _read(STDIN_FILENO, buf, (unsigned)sizeof(buf));
        if (n <= 0)
            break;
        consume_bytes(loop, NULL, buf, (size_t)n);
    }
    return 0;
}
#endif

int main(int argc, char* argv[]) {
    static uv_loop_t loop;
#ifndef _WIN32
    static uv_tty_t tty_handle;
#endif
    static uv_signal_t sig_handle;

#ifdef _WIN32
    /* The msgpack stream is binary: without this, the CRT text-mode
     * translation turns every 0x0a payload byte into 0x0d 0x0a on
     * stdout (and collapses 0x0d 0x0a on stdin), corrupting frame
     * lengths and desyncing the client. */
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    /* Op requests fan out over libuv's threadpool; the default of 4
     * would serialize ~20 ops into waves.  Must be set before the
     * threadpool initializes. */
    if (!getenv("UV_THREADPOOL_SIZE"))
        gh_setenv("UV_THREADPOOL_SIZE", "16");

    git_libgit2_init();

    if (argc > 1) {
        if (repo_init(argv[1]) != 0) {
            fprintf(stderr, "repo init fail");
            return -1;
        }
    }

    uv_loop_init(&loop);

#ifdef _WIN32
    {
        uintptr_t th = _beginthreadex(NULL, 0, stdin_reader, &loop, 0, NULL);
        if (!th) {
            fprintf(stderr, "failed to start stdin reader thread\n");
            return 1;
        }
        CloseHandle((HANDLE)th);
    }
#else
    uv_tty_init(&loop, &tty_handle, STDIN_FILENO, 1);
    uv_read_start((uv_stream_t *)&tty_handle, alloc_buffer, read_stdin);
#endif

    uv_signal_init(&loop, &sig_handle);
    uv_signal_start(&sig_handle, on_signal, SIGINT);

    uv_run(&loop, UV_RUN_DEFAULT);

    if (argc > 1) {
        repo_deinit();
    }
    git_libgit2_shutdown();

    return 0;
}
