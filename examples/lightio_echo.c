#include <lightio/lightio.h>
#include <lightc/print.h>
#include <lightc/string.h>
#include <lightc/format.h>
#include <lightc/syscall.h>
#include <lightc/signal.h>

#define S(literal) literal, sizeof(literal) - 1

static void handle_echo(lio_stream *stream) {
    char buf[4096];
    char msg[128];

    /* Log connection */
    lc_format fmt = lc_format_start(msg, sizeof(msg));
    lc_format_add_text(&fmt, "[echo] client connected (fd ");
    lc_format_add_signed(&fmt, lio_stream_fd(stream));
    lc_format_add_text(&fmt, ")");
    lc_format_finish(&fmt);
    lc_print_line(STDOUT, msg, lc_format_length(&fmt));

    /* Echo loop: read data, echo it back */
    while (true) {
        int32_t n = lio_read(stream, buf, sizeof(buf));
        if (n <= 0) break;  /* client disconnected or error */

        int32_t w = lio_write(stream, buf, (uint32_t)n);
        if (w <= 0) break;  /* write error */
    }

    fmt = lc_format_start(msg, sizeof(msg));
    lc_format_add_text(&fmt, "[echo] client disconnected (fd ");
    lc_format_add_signed(&fmt, lio_stream_fd(stream));
    lc_format_add_text(&fmt, ")");
    lc_format_finish(&fmt);
    lc_print_line(STDOUT, msg, lc_format_length(&fmt));
}

/* The loop that SIGINT and SIGTERM stop. lio_loop_stop is async-signal-safe,
 * so the handler may call it whatever the loop is doing: lio_loop_run then
 * returns, and main closes the server. */
static lio_loop *server_loop;

static void stop_server(int signo) {
    (void)signo;
    lio_loop_stop(server_loop);
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;

    uint16_t port = 9000;

    /* lio_loop_create_ex says why there is no loop: ENOSYS or EPERM where
     * io_uring is not available or not allowed, EMFILE at the fd limit. */
    lc_result_ptr created = lio_loop_create_ex();
    if (lc_ptr_is_err(created)) {
        char why[64];
        lc_format f = lc_format_start(why, sizeof(why));
        lc_format_add_text(&f, "failed to create event loop: ");
        lc_format_add_text(&f, lc_error_name(created.error));
        lc_format_finish(&f);
        lc_print_line(STDERR, why, lc_format_length(&f));
        return 1;
    }
    lio_loop *loop = created.value;

    if (lc_is_err(lio_tcp_serve(loop, port, handle_echo))) {
        lc_print_line(STDERR, S("failed to start server"));
        lio_loop_destroy(loop);
        return 1;
    }

    char msg[64];
    lc_format fmt = lc_format_start(msg, sizeof(msg));
    lc_format_add_text(&fmt, "lightio echo server on port ");
    lc_format_add_unsigned(&fmt, port);
    lc_format_finish(&fmt);
    lc_print_line(STDOUT, msg, lc_format_length(&fmt));

    /* Ctrl-C, or a SIGTERM, stops the server */
    server_loop = loop;
    lc_on_shutdown(stop_server);

    lio_loop_run(loop);

    lc_print_line(STDOUT, S("lightio echo server stopped"));
    lio_loop_destroy(loop);
    return 0;
}
