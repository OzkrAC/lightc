/*
 * test_httpd.c — examples/httpd.c's server, driven over loopback.
 *
 * Each test starts the server in a child process on a free port, as
 * tests/httpd_server.h says, and talks to it as clients do: the four
 * endpoints, a request split over several segments, a client that closes
 * with a FIN before its request and one that resets after it, headers too
 * large for the server's buffer, connections past their time, many clients
 * at once, ports the server must refuse, and paths whose control bytes its
 * log must show escaped. tests/regress/EX-httpd-robustness.c checks the
 * review's defects one by one, some of them in the server's own functions.
 *
 * The server needs io_uring, which qemu-user lacks: there each test that
 * starts one skips, and the test of the ports, which the server refuses
 * before it makes its ring, runs.
 */

#include "httpd_server.h"
#include <lightc/thread.h>
#include <stdatomic.h>

static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static httpd_server server;
static httpd_reply reply;

#define GET_HELLO "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n"

/* Whether the body of the reply is the text. */
static bool body_is(const httpd_reply *r, const char *text, size_t length) {
    size_t body_length;
    const char *body = httpd_body(r, &body_length);
    return body != NULL && lc_string_equal(body, body_length, text, length);
}

static bool header_is(const httpd_reply *r, const char *name, const char *value) {
    const char *got;
    size_t length;
    return httpd_header(r, name, &got, &length) &&
           lc_string_equal(got, length, value, lc_string_length(value));
}

/* The number after "name": in the JSON of /stats, or -1. */
static int64_t stats_field(const httpd_reply *r, const char *name) {
    size_t body_length;
    const char *body = httpd_body(r, &body_length);
    if (body == NULL) return -1;
    size_t name_length = lc_string_length(name);
    int64_t at = lc_string_find_substring(body, body_length, name, name_length);
    if (at < 0) return -1;
    size_t start = (size_t)at + name_length, end = start;
    while (end < body_length && body[end] >= '0' && body[end] <= '9') end++;
    lc_result n = lc_parse_uint64(body + start, end - start, 0, UINT32_MAX);
    return lc_is_ok(n) ? n.value : -1;
}

/* Whether the server's log holds the line, whole. */
static bool log_has_line(const char *line) {
    size_t size;
    uint8_t *log = httpd_read_memfd(server.out, &size);
    if (log == NULL) return false;
    bool found = false;
    size_t length = lc_string_length(line);
    for (size_t at = 0; at < size && !found;) {
        int64_t end = lc_string_find_byte((const char *)log + at, size - at, '\n');
        size_t line_length = end < 0 ? size - at : (size_t)end;
        found = lc_string_equal((const char *)log + at, line_length, line, length);
        at += line_length + 1;
    }
    lc_heap_free(log);
    return found;
}

/* ===== The endpoints ===== */

static void test_get_root_answers_the_index(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    TEST_REQUIRE(httpd_request(server.port, "GET / HTTP/1.1\r\nHost: x\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT_EQ(reply.end, 0);   /* the server ended with a FIN */
    TEST_ASSERT(httpd_whole(&reply));
    TEST_ASSERT(header_is(&reply, "Content-Type", "text/html; charset=utf-8"));
    TEST_ASSERT(header_is(&reply, "Connection", "close"));
    TEST_ASSERT(body_is(&reply, INDEX_BODY, sizeof(INDEX_BODY) - 1));
    TEST_ASSERT(log_has_line("[httpd] GET / -> 200"));
    httpd_stop(&server);
}

static void test_get_hello_answers_the_greeting(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    TEST_REQUIRE(httpd_request(server.port, GET_HELLO, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT_EQ(reply.end, 0);
    TEST_ASSERT(httpd_whole(&reply));
    TEST_ASSERT(header_is(&reply, "Content-Type", "text/plain"));
    TEST_ASSERT(body_is(&reply, HELLO_BODY, sizeof(HELLO_BODY) - 1));
    TEST_ASSERT(log_has_line("[httpd] GET /hello -> 200"));
    httpd_stop(&server);
}

static void test_get_stats_counts_the_requests(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    TEST_REQUIRE(httpd_request(server.port, GET_HELLO, &reply));
    TEST_REQUIRE(httpd_request(server.port, "GET /nothing HTTP/1.1\r\n\r\n", &reply));
    TEST_REQUIRE(httpd_request(server.port, "GET /stats HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT(httpd_whole(&reply));
    TEST_ASSERT(header_is(&reply, "Content-Type", "application/json"));
    TEST_ASSERT_EQ(stats_field(&reply, "{\"requests\":"), 3);   /* this one too */
    TEST_ASSERT(stats_field(&reply, ",\"active_connections\":") >= 1);
    httpd_stop(&server);
}

static void test_unknown_path_answers_404(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    TEST_REQUIRE(httpd_request(server.port, "GET /nothing/here HTTP/1.1\r\nHost: x\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 404);
    TEST_ASSERT_EQ(reply.end, 0);
    TEST_ASSERT(httpd_whole(&reply));
    TEST_ASSERT(body_is(&reply, NOT_FOUND_BODY, sizeof(NOT_FOUND_BODY) - 1));
    TEST_ASSERT(log_has_line("[httpd] GET /nothing/here -> 404"));
    /* Not a GET */
    TEST_REQUIRE(httpd_request(server.port, "POST /hello HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 400);
    TEST_ASSERT(log_has_line("[httpd] (bad request) -> 400"));
    httpd_stop(&server);
}

/* ===== How clients send and close ===== */

/* A request in four segments, 30 ms apart, the first of which ends in the
 * middle of the path: the server receives on until the blank line. */
static void test_request_split_over_several_writes(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    int32_t fd = httpd_connect(server.port);
    TEST_REQUIRE(fd >= 0);
    const char *parts[] = { "GET /hel", "lo HTTP/1.1\r\n", "Host: x\r\n", "\r\n" };
    TEST_ASSERT(httpd_send_parts(fd, parts, 4, 30));
    httpd_receive(fd, &reply, sizeof reply.data, httpd_deadline(HTTPD_REPLY_MS));
    lc_socket_close(fd);
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT_EQ(reply.end, 0);
    TEST_ASSERT(body_is(&reply, HELLO_BODY, sizeof(HELLO_BODY) - 1));
    TEST_ASSERT(log_has_line("[httpd] GET /hello -> 200"));

    /* Lines that end in "\n" alone end the request too */
    TEST_REQUIRE(httpd_request(server.port, "GET /hello HTTP/1.0\n\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    httpd_stop(&server);
}

/* A client that connects and shuts its sending down at once: the server's
 * receive ends with 0, and it closes the connection. */
static void test_client_closing_with_fin_before_a_request(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    int32_t fd = httpd_connect(server.port);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_OK(lc_socket_shutdown(fd, LC_SHUT_WRITE));
    httpd_receive(fd, &reply, sizeof reply.data, httpd_deadline(HTTPD_REPLY_MS));
    lc_socket_close(fd);
    TEST_ASSERT_EQ(reply.length, (size_t)0);
    TEST_ASSERT_EQ(reply.end, 0);   /* closed, not reset, and before the deadline */

    TEST_REQUIRE(httpd_request(server.port, "GET /stats HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT_EQ(stats_field(&reply, "{\"requests\":"), 1);   /* the FIN was none */
    httpd_stop(&server);
}

/* A client that sends its request, shuts its sending down (FIN) and closes
 * with a reset, as the review's v_killer did: the server's send to it then
 * fails with EPIPE, which raised SIGPIPE when it wrote, and ended it. It
 * must live, and serve the next client. */
static void test_client_resetting_after_its_request(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    for (int i = 0; i < 3; i++) {
        int32_t fd = httpd_connect(server.port);
        TEST_REQUIRE(fd >= 0);
        const char *parts[] = { GET_HELLO };
        TEST_ASSERT(httpd_send_parts(fd, parts, 1, 0));
        TEST_ASSERT_OK(lc_socket_shutdown(fd, LC_SHUT_WRITE));
        httpd_close_with_reset(fd);
    }
    TEST_REQUIRE(httpd_request(server.port, GET_HELLO, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    TEST_ASSERT(body_is(&reply, HELLO_BODY, sizeof(HELLO_BODY) - 1));
    lc_result ended = lc_wait_fd(server.pidfd, LC_POLLIN, httpd_deadline(50));
    TEST_ASSERT_EQ(ended.error, LC_ERR_TIMEDOUT);   /* it runs still */
    httpd_stop(&server);
}

/* Headers that fill the 4 KiB buffer before they end get 431, and the
 * server shuts its sending down and reads the rest before it closes, so
 * that the client sees the reply and a FIN, not a reset. */
static void test_oversized_headers_answer_431_then_fin(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    static char request[8192];
    size_t n = 0;
    lc_bytes_copy(request, "GET /hello HTTP/1.1\r\nCookie: ", 29);
    n = 29;
    lc_bytes_fill(request + n, 'a', 6000);
    n += 6000;
    lc_bytes_copy(request + n, "\r\n\r\n", 5);
    TEST_REQUIRE(httpd_request(server.port, request, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 431);
    TEST_ASSERT_EQ(reply.end, 0);
    TEST_ASSERT(httpd_whole(&reply));
    TEST_ASSERT(log_has_line("[httpd] (bad request) -> 431"));
    httpd_stop(&server);
}

/* A connection has CONNECTION_TIMEOUT_MS from its accept: past it, the
 * server shuts it down, whether it sent nothing or half a request. */
static void test_connections_past_their_time_are_shut_down(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    httpd_timeout_ms = 300;   /* the sweep runs every 30 ms */
    TEST_REQUIRE(httpd_start(&server));
    int64_t start = httpd_now_ms();
    int32_t idle = httpd_connect(server.port);
    int32_t partial = httpd_connect(server.port);
    TEST_REQUIRE(idle >= 0 && partial >= 0);
    const char *parts[] = { "GET /hel" };
    TEST_ASSERT(httpd_send_parts(partial, parts, 1, 0));
    static httpd_reply partial_reply;
    httpd_receive(idle, &reply, sizeof reply.data, httpd_deadline(3000));
    httpd_receive(partial, &partial_reply, sizeof partial_reply.data, httpd_deadline(3000));
    int64_t took = httpd_now_ms() - start;
    lc_socket_close(idle);
    lc_socket_close(partial);
    TEST_ASSERT_EQ(reply.end, 0);           /* shut down, before the deadline */
    TEST_ASSERT_EQ(reply.length, (size_t)0);
    TEST_ASSERT_EQ(partial_reply.end, 0);
    TEST_ASSERT_EQ(partial_reply.length, (size_t)0);
    TEST_ASSERT(took >= 250);               /* not before its time */
    TEST_ASSERT(took < 2000);

    /* A client that is quick enough is served still */
    TEST_REQUIRE(httpd_request(server.port, GET_HELLO, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    httpd_stop(&server);
}

/* ===== Many clients at once ===== */

#define CLIENTS            16
#define REQUESTS_EACH      25

static httpd_reply client_replies[CLIENTS];
static _Atomic(int32_t) answered;

static int32_t client(void *arg) {
    httpd_reply *mine = &client_replies[(uintptr_t)arg];
    for (int i = 0; i < REQUESTS_EACH; i++) {
        if (!httpd_request(server.port, GET_HELLO, mine)) continue;
        if (httpd_status(mine) == 200 && mine->end == 0 && httpd_whole(mine)) atomic_fetch_add(&answered, 1);
    }
    return 0;
}

/* Sixteen clients send 25 requests each, at once: each gets its whole
 * reply, and once they have closed, the server holds the fds it held
 * before them, so none leaked. */
static void test_many_clients_at_once(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    int32_t own_fds = httpd_fd_count(&server);
    TEST_REQUIRE(own_fds > 0);
    lc_thread threads[CLIENTS];
    for (uintptr_t i = 0; i < CLIENTS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], client, (void *)i));
    for (int i = 0; i < CLIENTS; i++) lc_thread_join(&threads[i]);
    TEST_ASSERT_EQ(atomic_load(&answered), CLIENTS * REQUESTS_EACH);
    TEST_ASSERT(httpd_wait_fd_count(&server, own_fds, httpd_deadline(3000)));
    TEST_REQUIRE(httpd_request(server.port, "GET /stats HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(stats_field(&reply, "{\"requests\":"), CLIENTS * REQUESTS_EACH + 1);
    TEST_ASSERT_EQ(stats_field(&reply, ",\"active_connections\":"), 1);
    httpd_stop(&server);
}

/* ===== The port ===== */

/* A port out of 1 to 65535, or not a number as lc_parse_uint64 takes one,
 * is refused before the server makes its ring: it exits with 1 and says
 * so. 70000 listened on 4464, as the port wrapped (httpd-4). */
static void test_ports_out_of_range_are_refused(void) {
    static const char *const ports[] = { "70000", "65536", "99999", "655360", "0", "08080",
                                         "-1", "+80", "80x", " 80", "" };
    for (size_t i = 0; i < sizeof ports / sizeof ports[0]; i++) {
        httpd_server refused;
        TEST_REQUIRE(httpd_spawn(&refused, ports[i]));
        lc_wait_status status;
        bool ended = httpd_wait_end(&refused, httpd_deadline(HTTPD_START_MS), &status);
        if (!ended) {
            _test_print_text("  port \"");
            _test_print_text(ports[i]);
            _test_print_text("\": the server did not end, so it took the port\n");
            httpd_stop(&refused);
            TEST_ASSERT(ended);
            continue;
        }
        bool said = httpd_memfd_has(refused.err, "httpd: invalid port number");
        httpd_release(&refused);
        TEST_ASSERT_EQ(status.state, LC_CHILD_EXITED);
        TEST_ASSERT_EQ(status.code, 1);
        TEST_ASSERT(said);
    }
}

/* ===== The log ===== */

/* The path is the client's: its control bytes, any byte that is not
 * printable ASCII, and the backslash, are logged as \xNN, so no ESC
 * reaches the operator's terminal and no newline forges a line; and a long
 * path is cut. Each line of the log then holds no control byte. */
static void test_paths_are_logged_escaped(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    /* The review's: a title for the terminal, a clear screen, and a forged line */
    TEST_REQUIRE(httpd_request(server.port,
        "GET /\x1b]0;owned\x07\x1b[2J\r\n[httpd]\tGET\t/admin\t->\t200 HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 404);
    TEST_REQUIRE(httpd_request(server.port, "GET /a\\b\x7f\xc3\xa9 HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 404);
    static char long_request[400];
    lc_bytes_copy(long_request, "GET /", 5);
    lc_bytes_fill(long_request + 5, 'a', 299);
    lc_bytes_copy(long_request + 304, " HTTP/1.1\r\n\r\n", 14);
    TEST_REQUIRE(httpd_request(server.port, long_request, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 404);

    TEST_ASSERT(log_has_line("[httpd] GET /\\x1b]0;owned\\x07\\x1b[2J\\x0d\\x0a[httpd]\\x09GET"
                             "\\x09/admin\\x09->\\x09200 -> 404"));
    TEST_ASSERT(log_has_line("[httpd] GET /a\\x5cb\\x7f\\xc3\\xa9 -> 404"));
    static char cut[300];
    lc_bytes_copy(cut, "[httpd] GET /", 13);
    lc_bytes_fill(cut + 13, 'a', 255);
    lc_bytes_copy(cut + 268, "... -> 404", 11);
    TEST_ASSERT(log_has_line(cut));

    size_t size;
    uint8_t *log = httpd_read_memfd(server.out, &size);
    TEST_REQUIRE_NOT_NULL(log);
    size_t lines = 0, with_control = 0;
    for (size_t at = 0; at < size;) {
        int64_t end = lc_string_find_byte((const char *)log + at, size - at, '\n');
        size_t length = end < 0 ? size - at : (size_t)end;
        if (lc_string_has_control((const char *)log + at, length)) with_control++;
        if (lc_string_starts_with((const char *)log + at, length, S("[httpd]\t"))) with_control++;
        lines++;
        at += length + 1;
    }
    lc_heap_free(log);
    TEST_ASSERT_EQ(lines, (size_t)5);   /* the two at the start, and three requests */
    TEST_ASSERT_EQ(with_control, (size_t)0);
    httpd_stop(&server);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    have_io_uring = httpd_have_io_uring();

    TEST_RUN(test_get_root_answers_the_index);
    TEST_RUN(test_get_hello_answers_the_greeting);
    TEST_RUN(test_get_stats_counts_the_requests);
    TEST_RUN(test_unknown_path_answers_404);
    TEST_RUN(test_request_split_over_several_writes);
    TEST_RUN(test_client_closing_with_fin_before_a_request);
    TEST_RUN(test_client_resetting_after_its_request);
    TEST_RUN(test_oversized_headers_answer_431_then_fin);
    TEST_RUN(test_connections_past_their_time_are_shut_down);
    TEST_RUN(test_many_clients_at_once);
    TEST_RUN(test_ports_out_of_range_are_refused);
    TEST_RUN(test_paths_are_logged_escaped);
    return test_main();
}
