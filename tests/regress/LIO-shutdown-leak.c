/*
 * LIO-shutdown-leak — the end of a loop must release every connection it
 * still holds.
 *
 * lio_loop_run_threaded freed each worker's loop after the join with no
 * thought for its connections: the socket and the 64 KiB stack of every
 * slot still open stayed, for the life of the process, and lio_loop_destroy
 * unmapped the stacks of the loop's own but never closed their sockets. Now
 * both end a loop with one teardown, which cancels and reaps what is in
 * flight, then closes the socket of every slot that is not free and unmaps
 * its stack.
 *
 * Each test serves CLIENTS connections on port 0, each echoed once, so that
 * the loop has taken it, and then waiting in lio_read, and stops the loop
 * with all of them open: one runs lio_loop_run_threaded(loop, WORKERS),
 * then lio_loop_destroy, and the other lio_loop_run, then lio_loop_destroy.
 * Each client must then see its connection closed, within CLOSED_MS, and
 * the process must hold the fds it held before the loop was made, by
 * /proc/self/fd, and its VmSize, by /proc/self/status; and, as lw1.c, the
 * review's repro, checked, the same once lio_loop_run_threaded has returned
 * as before the call. The heap keeps up to 16 freed large blocks for
 * reuse, a loop's among them, so a first round of the same calls fills it,
 * and the counts are those around the second. With the defect, every
 * connection stayed open, its socket and, for the threaded loop, its stack
 * kept. The program needs io_uring, which qemu-user lacks, and skips there.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/io.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define WORKERS          4
#define CLIENTS          8
#define SO_RCVTIMEO_OPT  20       /* asm-generic, as on both arches */
#define MSG_DONTWAIT_OPT 0x40
#define REPLY_WAIT_MS    2000
#define CLOSED_MS        500

static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static void say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

static void say_number(const char *text, int64_t value) {
    say(text);
    lc_print_signed(TEST_FD, value);
}

/* ===== What the process holds ===== */

typedef struct {
    int32_t fds;      /* entries of /proc/self/fd, less the listing's own */
    int64_t vm_kb;    /* VmSize, in kB */
} held;

static int32_t count_fds(void) {
    lc_directory dir;
    if (lc_is_err(lc_directory_open(&dir, "/proc/self/fd"))) return -1;
    int32_t count = 0;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry))
        if (entry.name[0] != '.') count++;
    int32_t error = dir.error;
    lc_directory_close(&dir);
    return error == 0 ? count - 1 : -1;
}

static int64_t vm_size_kb(void) {
    static char text[8192];
    lc_sysret fd = lc_kernel_open_file("/proc/self/status", O_RDONLY, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text - 1);
    lc_kernel_close_file((int32_t)fd);
    for (lc_sysret i = 0; i + 7 < n; i++) {
        if ((i > 0 && text[i - 1] != '\n') || !lc_string_equal(text + i, 7, "VmSize:", 7)) continue;
        int64_t kb = 0;
        lc_sysret j = i + 7;
        while (j < n && (text[j] == ' ' || text[j] == '\t')) j++;
        while (j < n && text[j] >= '0' && text[j] <= '9') kb = kb * 10 + (text[j++] - '0');
        return kb;
    }
    return -1;
}

static held measure(void) {
    held now = { count_fds(), vm_size_kb() };
    return now;
}

static void say_held(const char *when, held h) {
    say(when);
    say_number(": fds ", h.fds);
    say_number(", VmSize ", h.vm_kb);
    say(" kB\n");
}

/* ===== The loop and its clients ===== */

static void echo(lio_stream *stream) {
    char buf[64];
    int32_t n;
    while ((n = lio_read(stream, buf, sizeof buf)) > 0) {
        if (lio_write(stream, buf, (uint32_t)n) <= 0) break;
    }
}

static lio_loop *loop;
static bool threaded;
static lc_result run_result;

static int32_t run_loop(void *arg) {
    (void)arg;
    if (threaded) run_result = lio_loop_run_threaded(loop, WORKERS);
    else lio_loop_run(loop);
    return 0;
}

/* The loop, listening on port 0: its port, or 0. The loop's ring takes the
 * lowest free fd and its eventfd the next, and the listener the one after. */
static uint16_t listening_loop(void) {
    lc_result_ptr made = lio_loop_create_ex();
    if (lc_ptr_is_err(made)) return 0;
    loop = made.value;
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe < 0) return 0;
    lc_kernel_close_file((int32_t)probe);
    if (lc_is_err(lio_tcp_serve(loop, 0, echo))) return 0;
    lc_socket_address bound;
    uint32_t length = sizeof bound;
    if (lc_kernel_getsockname((int32_t)probe, &bound, &length) != 0) return 0;
    return lc_network_to_host_16(bound.port);
}

/* A client that the loop has served once, or -1. */
static int32_t served_client(uint16_t port) {
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_err(c)) return -1;
    int32_t fd = (int32_t)c.value;
    struct { int64_t seconds, microseconds; } wait = { REPLY_WAIT_MS / 1000, 0 };
    (void)lc_socket_set_option(fd, LC_SOL_SOCKET, SO_RCVTIMEO_OPT, &wait, sizeof wait);
    char reply[8];
    lc_result got = lc_is_ok(lc_socket_send(fd, "ping", 4)) ? lc_socket_receive(fd, reply, sizeof reply)
                                                            : lc_err(LC_ERR_IO);
    if (lc_is_err(got) || got.value != 4 || !lc_string_equal(reply, 4, "ping", 4)) {
        lc_socket_close(fd);
        return -1;
    }
    return fd;
}

/* How many of the clients see their connection closed, by an end of file
 * or a reset, within CLOSED_MS. */
static int32_t closed_clients(const int32_t *clients) {
    bool closed[CLIENTS] = { false };
    int32_t count = 0;
    for (int32_t ms = 0; ms <= CLOSED_MS && count < CLIENTS; ms += 5) {
        for (int32_t i = 0; i < CLIENTS; i++) {
            if (closed[i] || clients[i] < 0) continue;
            char byte;
            lc_sysret got = lc_syscall6(SYS_recvfrom, clients[i], (int64_t)&byte, 1,
                                        MSG_DONTWAIT_OPT, 0, 0);
            if (got == 0 || (got < 0 && got != -LC_ERR_AGAIN)) {
                closed[i] = true;
                count++;
            }
        }
        if (count < CLIENTS) lc_time_sleep_milliseconds(5);
    }
    return count;
}

/* One round: the loop, its clients, its run, stopped with them open, and
 * its destroy. What a round saw: */
typedef struct {
    bool    ok;           /* each step of its setup worked */
    int32_t served;       /* the clients served before the stop */
    int32_t closed;       /* of them, those that saw their connection closed */
    held    serving;      /* before the run, the loop listening */
    held    returned;     /* once the run returned and the clients closed */
    int32_t run_error;    /* lio_loop_run_threaded's .error */
    int64_t run_value;    /* its .value */
} round_seen;

static round_seen run_round(void) {
    round_seen seen = { false, 0, 0, { -1, -1 }, { -1, -1 }, -1, -1 };
    uint16_t port = listening_loop();
    if (port == 0) return seen;
    seen.serving = measure();
    lc_thread runner;
    if (lc_is_err(lc_thread_create(&runner, run_loop, NULL))) return seen;
    int32_t clients[CLIENTS];
    for (int32_t i = 0; i < CLIENTS; i++) {
        clients[i] = served_client(port);
        if (clients[i] >= 0) seen.served++;
    }
    lio_loop_stop(loop);
    lc_thread_join(&runner);
    seen.run_error = run_result.error;
    seen.run_value = run_result.value;
    /* lio_loop_run_threaded's workers end their connections as it
     * returns; lio_loop_run leaves its own to lio_loop_destroy. */
    if (!threaded) lio_loop_destroy(loop);
    seen.closed = closed_clients(clients);
    for (int32_t i = 0; i < CLIENTS; i++)
        if (clients[i] >= 0) lc_socket_close(clients[i]);
    if (threaded) {
        seen.returned = measure();
        lio_loop_destroy(loop);
    }
    seen.ok = true;
    return seen;
}

static void releases_open_connections(bool run_threaded) {
    threaded = run_threaded;
    held start = measure();
    round_seen first = run_round();
    TEST_REQUIRE(first.ok);
    held before = measure();
    round_seen second = run_round();
    TEST_REQUIRE(second.ok);
    held after = measure();

    say_held("  before the first round", start);
    say_held("  before the second", before);
    say_held("  after it", after);
    if (threaded) {
        say_held("  in it, before lio_loop_run_threaded", second.serving);
        say_held("  once it returned", second.returned);
    }
    say_number("  the clients served, of ", CLIENTS);
    say_number(": ", first.served);
    say_number(" and ", second.served);
    say_number("; of them closed by the loop's end: ", first.closed);
    say_number(" and ", second.closed);
    lc_print_newline(TEST_FD);

    TEST_ASSERT_EQ(first.served, CLIENTS);
    TEST_ASSERT_EQ(second.served, CLIENTS);
    TEST_ASSERT_EQ(first.closed, first.served);    /* each socket was closed */
    TEST_ASSERT_EQ(second.closed, second.served);
    TEST_ASSERT(start.fds >= 0 && start.vm_kb >= 0);
    TEST_ASSERT_EQ(after.fds, start.fds);
    TEST_ASSERT_EQ(after.fds, before.fds);
    TEST_ASSERT_EQ(after.vm_kb, before.vm_kb);     /* each stack was unmapped */
    if (threaded) {
        TEST_ASSERT_EQ(second.run_error, 0);
        TEST_ASSERT_EQ(second.run_value, (int64_t)WORKERS);
        TEST_ASSERT_EQ(second.returned.fds, second.serving.fds);
        TEST_ASSERT_EQ(second.returned.vm_kb, second.serving.vm_kb);
    }
}

static void test_threaded_run_releases_open_connections(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    releases_open_connections(true);
}

static void test_destroy_releases_open_connections(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    releases_open_connections(false);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr ring = lc_async_ring_create(4);
    have_io_uring = lc_ptr_is_ok(ring);
    if (have_io_uring) lc_async_ring_destroy(ring.value);

    TEST_RUN(test_threaded_run_releases_open_connections);
    TEST_RUN(test_destroy_releases_open_connections);
    return test_main();
}
