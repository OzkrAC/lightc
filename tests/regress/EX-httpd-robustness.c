/*
 * EX-httpd-robustness — the defects of examples/httpd.c that the review of
 * 2026-11 found, one test each, named by the id of the defect it folds.
 *
 * The server is the example's own: tests/httpd_server.h includes httpd.c,
 * starts its main in a child process on a free port and talks to it over
 * loopback, and three tests call the example's functions in this process
 * instead, as what they check cannot be reached from outside: the shipped
 * responses are too small to be sent short or to overflow the buffer, and
 * the slot race is two stores wide. The example's header gives each
 * defect's disposition.
 *
 *   httpd-6  Freeing a slot stored active = false, then fd = -1: the
 *            accept thread could claim the slot between the two, and the
 *            second store then overwrote the new connection's fd, whose
 *            client got no response and whose fd leaked. The review saw it
 *            as race_natural.py did, under load from 48 threads with the
 *            server on one CPU, about once in 25,000 connections. Here a
 *            signal handler stands in for the accept thread, interrupting
 *            the main thread's free wherever it is, as a preemption on one
 *            CPU does: it claims the slot whenever it finds it free, and a
 *            claim between the two stores leaves the slot active with fd
 *            -1. It runs for RACE_MS, or to the first such claim. At
 *            fb4cad5 one came in 20 of 20 runs of the debug build, within
 *            the first 60,000 frees, and in 17 of 20 of the release build,
 *            whose two stores are adjacent instructions (15 of 20 on 4
 *            CPUs); now none comes.
 *   httpd-1  64 connections that send nothing held every slot, and every
 *            other client was accepted and closed, for ever. Now each is
 *            shut down CONNECTION_TIMEOUT_MS after its accept, here 400 ms,
 *            and the next client waits in the backlog until then.
 *   httpd-2  A request split over segments got 400, and headers over the
 *            4 KiB buffer an answer and then a reset. Now the receives go
 *            on until the headers end, and too large ones get 431 and a
 *            FIN.
 *   httpd-3  A send that the kernel completed short ended the connection:
 *            the rest of the response was never sent. The test hands the
 *            server a short completion, as the kernel gives one when the
 *            socket's send buffer is full, and the rest must reach the
 *            client.
 *   httpd-4  70000 listened on port 4464. Now it is refused.
 *   httpd-5  At the fd limit, accept4 fails with EMFILE at once, and the
 *            accept thread spun on it at a whole CPU. Now it backs off: it
 *            must use under a tenth of a CPU there.
 *   v-httpd-clamp      build_response cut a body that did not fit and
 *            kept its Content-Length. Now it fails.
 *   v-httpd-loginject  The path reached the log raw. Now its control
 *            bytes are escaped.
 *
 * The tests that start the server need io_uring, which qemu-user lacks,
 * and skip there, as does the one of the short send, which makes a ring.
 */

#include "httpd_server.h"
#include <lightc/signal.h>
#include <lightc/thread.h>
#include <stdatomic.h>

static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static httpd_server server;
static httpd_reply reply;

#define GET_HELLO "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n"

static void say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

/* ===== httpd-6: the slot race ===== */

#define RACE_MS     2000
#define CLAIMED_FD  7777   /* the fds of the claims: no real fd */
#define FREED_FD    5555

/* Called through pointers, so that each runs as the server's own code,
 * not inlined into the loop below, where the compiler could order the
 * stores otherwise. */
static int32_t (*volatile claim_slot)(int32_t) = connection_allocate;
static void (*volatile free_slot)(int32_t) = connection_free;

static int32_t race_tid;
static _Atomic(int32_t) race_over;
static _Atomic(uint64_t) race_signals;

/* The accept thread, on the main thread's CPU, between two of its
 * instructions: it claims a free slot. */
static void claim_on_signal(int signo) {
    (void)signo;
    atomic_fetch_add(&race_signals, 1);
    (void)claim_slot(CLAIMED_FD);
}

static int32_t interrupter(void *arg) {
    (void)arg;
    int32_t pid = lc_kernel_get_process_id();
    while (!atomic_load(&race_over)) (void)lc_kernel_send_thread_signal(pid, race_tid, LC_SIGUSR1);
    return 0;
}

static void test_httpd_6_slot_is_not_claimed_between_the_stores_of_its_free(void) {
    /* Every slot but 0 holds a connection, so a claim can take only 0 */
    for (int32_t i = 1; i < MAX_CONNECTIONS; i++) {
        connections[i].fd = 1000 + i;
        connections[i].active = true;
    }
    race_tid = lc_kernel_get_thread_id();
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, claim_on_signal));
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, interrupter, NULL));

    uint64_t frees = 0, hits = 0;
    int64_t deadline = httpd_deadline(RACE_MS);
    while (hits == 0 && lc_time_now_monotonic() < deadline) {
        for (int i = 0; i < 1000; i++) {
            /* Slot 0 holds a connection, which the main thread frees */
            connections[0].fd = FREED_FD;
            connections[0].active = true;
            atomic_signal_fence(memory_order_seq_cst);
            free_slot(0);
            atomic_signal_fence(memory_order_seq_cst);
            /* Claimed between the two stores: active, and the fd lost */
            if (connections[0].active && connections[0].fd == -1) hits++;
            frees++;
        }
    }
    atomic_store(&race_over, 1);
    lc_thread_join(&thread);

    say("  ");
    lc_print_unsigned(TEST_FD, frees);
    say(" frees, ");
    lc_print_unsigned(TEST_FD, atomic_load(&race_signals));
    say(" signals, ");
    lc_print_unsigned(TEST_FD, hits);
    say(" slots claimed between the stores\n");
    TEST_ASSERT(atomic_load(&race_signals) > 0);
    TEST_ASSERT_EQ(hits, (uint64_t)0);
}

/* ===== httpd-1: idle connections ===== */

/* 64 connections that send nothing take every slot. Within their time and
 * a sweep, the server shuts them down, and serves the next client. */
static void test_httpd_1_idle_connections_free_their_slots(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    httpd_timeout_ms = 400;
    TEST_REQUIRE(httpd_start(&server));
    int32_t own_fds = httpd_fd_count(&server);
    TEST_REQUIRE(own_fds > 0);
    int32_t idle[MAX_CONNECTIONS];
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        idle[i] = httpd_connect(server.port);
        TEST_REQUIRE(idle[i] >= 0);
    }
    /* The server holds all 64: the next client waits in the backlog until
     * the sweep frees a slot, where it was accepted and closed at fb4cad5,
     * and every one after it, for as long as the 64 stayed */
    TEST_REQUIRE(httpd_wait_fd_count(&server, own_fds + MAX_CONNECTIONS, httpd_deadline(3000)));

    int64_t start = httpd_now_ms();
    int32_t status = -1, tries = 0;
    while (status != 200 && httpd_now_ms() - start < 3000) {
        tries++;
        if (httpd_request(server.port, GET_HELLO, &reply)) status = httpd_status(&reply);
        if (status != 200) lc_time_sleep_milliseconds(50);
    }
    say("  served after ");
    lc_print_signed(TEST_FD, httpd_now_ms() - start);
    say(" ms, at try ");
    lc_print_signed(TEST_FD, tries);
    say("\n");
    TEST_ASSERT_EQ(status, 200);

    /* Each idle client saw the server's FIN */
    size_t shut = 0;
    int64_t deadline = httpd_deadline(status == 200 ? 1000 : 0);
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        httpd_receive(idle[i], &reply, sizeof reply.data, deadline);
        if (reply.length == 0 && reply.end == 0) shut++;
        lc_socket_close(idle[i]);
    }
    TEST_ASSERT_EQ(shut, (size_t)MAX_CONNECTIONS);
    httpd_stop(&server);
}

/* ===== httpd-2: requests over several receives ===== */

static void test_httpd_2_split_request_is_answered(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    int32_t fd = httpd_connect(server.port);
    TEST_REQUIRE(fd >= 0);
    /* The first segment ends inside the path, as the review's did */
    const char *parts[] = { "GET /hel", "lo HTTP/1.1\r\nHost: x\r\n\r\n" };
    TEST_ASSERT(httpd_send_parts(fd, parts, 2, 100));
    httpd_receive(fd, &reply, sizeof reply.data, httpd_deadline(HTTPD_REPLY_MS));
    lc_socket_close(fd);
    TEST_ASSERT_EQ(httpd_status(&reply), 200);   /* was 400 */
    TEST_ASSERT(httpd_whole(&reply));
    httpd_stop(&server);
}

static void test_httpd_2_oversized_headers_end_with_a_fin(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    static char request[8192];
    lc_bytes_copy(request, "GET /hello HTTP/1.1\r\nHost: x\r\nCookie: ", 38);
    lc_bytes_fill(request + 38, 'a', 6000);
    lc_bytes_copy(request + 6038, "\r\n\r\n", 5);
    TEST_REQUIRE(httpd_request(server.port, request, &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 431);   /* was 200, from the first 4 KiB */
    TEST_ASSERT_EQ(reply.end, 0);                /* was a reset: ECONNRESET */
    TEST_ASSERT(httpd_whole(&reply));
    httpd_stop(&server);
}

/* ===== httpd-3: a short send ===== */

/* Two ends of a connection on loopback. */
static bool tcp_pair(int32_t *server_end, int32_t *client_end) {
    lc_socket_address loopback = lc_socket_address_create(127, 0, 0, 1, 0);
    lc_result listener = lc_socket_listen_on(&loopback, 1);
    if (lc_is_err(listener)) return false;
    lc_socket_address bound;
    uint32_t length = sizeof bound;
    bool made = false;
    if (lc_kernel_getsockname((int32_t)listener.value, &bound, &length) == 0) {
        *client_end = httpd_connect(lc_network_to_host_16(bound.port));
        lc_result accepted = lc_socket_accept_flags((int32_t)listener.value, NULL, NULL, 0);
        *server_end = lc_is_ok(accepted) ? (int32_t)accepted.value : -1;
        made = *client_end >= 0 && *server_end >= 0;
    }
    lc_socket_close((int32_t)listener.value);
    return made;
}

/* A connection whose response of 1000 bytes is being sent, and whose send
 * the kernel completes with 100: the server must send the other 900. */
static void test_httpd_3_short_send_is_resumed(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    lc_result_ptr made = lc_async_ring_create(8);
    TEST_REQUIRE_PTR_OK(made);
    lc_async_ring *ring = made.value;
    int32_t server_end, client_end;
    TEST_REQUIRE(tcp_pair(&server_end, &client_end));

    int32_t slot = connection_allocate(server_end);
    TEST_REQUIRE(slot >= 0);
    connection *conn = &connections[slot];
    for (size_t i = 0; i < 1000; i++) conn->response[i] = (uint8_t)('a' + i % 26);
    conn->response_len = 1000;
    lc_async_result short_send = { .tag = MAKE_TAG(slot, OP_WRITE), .result = 100 };
    handle_completion(ring, &short_send);

    httpd_receive(client_end, &reply, 900, httpd_deadline(2000));
    say("  the client got ");
    lc_print_unsigned(TEST_FD, reply.length);
    say(" bytes of the 900 left\n");
    TEST_ASSERT_EQ(reply.length, (size_t)900);   /* was 0: the connection was closed */
    TEST_ASSERT(lc_string_equal(reply.data, reply.length, (const char *)conn->response + 100, 900));
}

/* ===== httpd-4: the port ===== */

static void test_httpd_4_port_70000_is_refused(void) {
    httpd_server refused;
    TEST_REQUIRE(httpd_spawn(&refused, "70000"));
    lc_wait_status status;
    bool ended = httpd_wait_end(&refused, httpd_deadline(1000), &status);
    if (!ended) {
        say("  the server runs: it listens on 70000 % 65536, 4464\n");
        httpd_stop(&refused);
    }
    TEST_REQUIRE(ended);
    bool said = httpd_memfd_has(refused.err, "httpd: invalid port number");
    httpd_release(&refused);
    TEST_ASSERT_EQ(status.state, LC_CHILD_EXITED);
    TEST_ASSERT_EQ(status.code, 1);
    TEST_ASSERT(said);
}

/* ===== httpd-5: the fd limit ===== */

/* The CPU time the process has used, user and system, all its threads, in
 * clock ticks (10 ms), from /proc/<pid>/stat; -1 if it cannot be read. */
static int64_t cpu_ticks(int32_t pid) {
    char path[48] = "/proc/";
    httpd_decimal((uint64_t)pid, path + lc_string_length(path));
    lc_bytes_copy(path + lc_string_length(path), "/stat", 6);
    uint8_t *data;
    size_t size;
    if (lc_is_err(lc_file_read_all(path, &data, &size))) return -1;
    /* Field 3 follows the name, in parentheses; utime and stime are 14 and 15 */
    size_t at = size;
    while (at > 0 && data[at - 1] != ')') at--;
    int64_t ticks = 0;
    for (int field = 3; field <= 15 && at < size; field++) {
        while (at < size && data[at] == ' ') at++;
        size_t start = at;
        while (at < size && data[at] != ' ') at++;
        if (field >= 14) {
            lc_result n = lc_parse_uint64((const char *)data + start, at - start, 0, INT64_MAX);
            if (lc_is_err(n)) ticks = -1;
            else if (ticks >= 0) ticks += n.value;
        }
    }
    lc_heap_free(data);
    return ticks;
}

/* The server's fd limit leaves it two fds for clients. Three connect: two
 * take the fds, the third waits in the backlog, and accept4 fails with
 * EMFILE at once. Over 500 ms the server must use under 50 ms of CPU. Once
 * a client closes, the third is served. */
static void test_httpd_5_accept_at_the_fd_limit_does_not_spin(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    httpd_fd_room = 2;
    TEST_REQUIRE(httpd_start(&server));
    int32_t own_fds = httpd_fd_count(&server);
    int32_t first = httpd_connect(server.port);
    int32_t second = httpd_connect(server.port);
    int32_t third = httpd_connect(server.port);
    TEST_REQUIRE(first >= 0 && second >= 0 && third >= 0);
    TEST_REQUIRE(httpd_wait_fd_count(&server, own_fds + 2, httpd_deadline(3000)));

    int64_t before = cpu_ticks(server.pid);
    lc_time_sleep_milliseconds(500);
    int64_t used = cpu_ticks(server.pid) - before;
    say("  at the fd limit the server used ");
    lc_print_signed(TEST_FD, used * 10);
    say(" ms of CPU in 500 ms\n");
    TEST_ASSERT(before >= 0);
    TEST_ASSERT(used < 5);   /* was 50: a whole CPU */

    lc_socket_close(first);
    const char *parts[] = { GET_HELLO };
    TEST_ASSERT(httpd_send_parts(third, parts, 1, 0));
    httpd_receive(third, &reply, sizeof reply.data, httpd_deadline(HTTPD_REPLY_MS));
    TEST_ASSERT_EQ(httpd_status(&reply), 200);
    lc_socket_close(second);
    lc_socket_close(third);
    httpd_stop(&server);
}

/* ===== v-httpd-clamp: a response too large ===== */

static void test_v_httpd_clamp_response_too_large_is_not_cut(void) {
    static uint8_t buf[RESPONSE_BUF_SIZE];
    static char body[10000];
    lc_bytes_fill(body, 'x', sizeof body);
    size_t n = build_response(buf, sizeof buf, S("200 OK"), S("text/plain"), body, sizeof body);
    if (n != 0) {
        say("  build_response gave ");
        lc_print_unsigned(TEST_FD, n);
        say(" bytes, under \"Content-Length: 10000\"\n");
    }
    TEST_ASSERT_EQ(n, (size_t)0);   /* was 8192, the body cut */
    /* One that fits is built whole */
    n = build_response(buf, sizeof buf, S("200 OK"), S("text/plain"), body, 8000);
    TEST_ASSERT(n > 8000 && n <= sizeof buf);
    TEST_ASSERT(lc_string_ends_with((const char *)buf, n, body, 8000));
}

/* ===== v-httpd-loginject: the path in the log ===== */

static void test_v_httpd_loginject_path_is_logged_escaped(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE(httpd_start(&server));
    /* The review's: a title for the terminal, a clear screen, and a forged line */
    TEST_REQUIRE(httpd_request(server.port,
        "GET /\x1b]0;owned\x07\x1b[2J\r\n[httpd]\tGET\t/admin\t->\t200 HTTP/1.1\r\n\r\n", &reply));
    TEST_ASSERT_EQ(httpd_status(&reply), 404);
    size_t size;
    uint8_t *log = httpd_read_memfd(server.out, &size);
    TEST_REQUIRE_NOT_NULL(log);
    bool escaped = lc_string_contains((const char *)log, size,
                                      S("GET /\\x1b]0;owned\\x07\\x1b[2J\\x0d\\x0a[httpd]"));
    size_t controls = 0;
    for (size_t i = 0; i < size; i++)
        if ((log[i] < 0x20 && log[i] != '\n') || log[i] == 0x7f) controls++;
    lc_heap_free(log);
    TEST_ASSERT(escaped);
    TEST_ASSERT_EQ(controls, (size_t)0);   /* was 8: two ESC, a BEL, a CR and four tabs */
    httpd_stop(&server);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    have_io_uring = httpd_have_io_uring();

    TEST_RUN(test_httpd_6_slot_is_not_claimed_between_the_stores_of_its_free);
    TEST_RUN(test_httpd_1_idle_connections_free_their_slots);
    TEST_RUN(test_httpd_2_split_request_is_answered);
    TEST_RUN(test_httpd_2_oversized_headers_end_with_a_fin);
    TEST_RUN(test_httpd_3_short_send_is_resumed);
    TEST_RUN(test_httpd_4_port_70000_is_refused);
    TEST_RUN(test_httpd_5_accept_at_the_fd_limit_does_not_spin);
    TEST_RUN(test_v_httpd_clamp_response_too_large_is_not_cut);
    TEST_RUN(test_v_httpd_loginject_path_is_logged_escaped);
    return test_main();
}
