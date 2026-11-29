/*
 * lio-4 — lio_loop_run_threaded must say at once when no worker starts,
 * instead of serving nothing until it is stopped.
 *
 * Each worker made its own loop in its own thread, and one whose ring could
 * not be made returned unseen; a worker whose thread could not be made was
 * passed over. With no worker left, lio_loop_run_threaded returned nothing
 * and waited for lio_loop_stop, while the listener's backlog completed
 * handshakes that nothing accepted. It now creates each worker's loop in
 * the calling thread, before it starts the worker, and returns the number
 * of workers that started. When none starts, it fails at once with the
 * errno of the first that failed.
 *
 * Each case runs lio_loop_run_threaded(loop, 4) in a child, on a loop that
 * listens:
 *
 *   - every worker's ring fails with EMFILE: RLIMIT_NOFILE is set to the
 *     lowest free fd, which is 6 when only 0, 1 and 2 were open before the
 *     loop's ring, its eventfd and its listener;
 *   - every worker's thread fails with EAGAIN: a fault rule fails every
 *     SYS_clone from the call on;
 *   - only the second worker's thread fails: three workers start, serve,
 *     and the call returns 3 once stopped.
 *
 * The first two must get their error within 100 ms, using under 5 ticks
 * of CPU, a tick being 10 ms: the child's whole CPU time, from fork to
 * exit and over all its threads, which wait4 reports in its rusage. The
 * time is the call's own, which only a stall of the machine stretches, so
 * a case that got its error, under the CPU bound but late, runs again, up
 * to 3 times. With the defect the call never returned: the child dies of
 * SIGALRM after 1 s. A fault rule needs the faultinject build, so only
 * there are the last two cases built and run; every build runs the first.
 * The program needs io_uring, which qemu-user lacks, and skips there.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/fault.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define WORKERS        4
#define RLIMIT_NOFILE  7
#define ITIMER_REAL    0
#define TICK_US        10000        /* USER_HZ is 100 on both arches */
#define MAX_CPU_US     (5 * TICK_US)
#define MAX_ELAPSED_US 100000
#define TRIES          3
#define PARTIAL_PORT   19951

/* What a child reports, in a page it shares with the parent. */
typedef struct {
    int32_t  error;            /* the call's .error */
    int32_t  loop_error;       /* lio_loop_error after it */
    int64_t  value;            /* the call's .value */
    int64_t  elapsed_us;       /* the call's wall time */
    int64_t  fd_limit;         /* the RLIMIT_NOFILE set, or 0 */
    uint64_t clone_failures;   /* the SYS_clone calls the rule failed */
    int32_t  echoed;           /* a client got its echo while the workers ran */
} outcome;

static outcome *shared;
static bool have_io_uring;
#define NO_IO_URING "io_uring not available"

static void say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

static void serve_nothing(lio_stream *stream) {
    (void)stream;
}

/* The call each failing case makes, timed. */
static int32_t run_threaded(lio_loop *loop) {
    int64_t start = lc_time_start_timer();
    lc_result r = lio_loop_run_threaded(loop, WORKERS);
    shared->elapsed_us = lc_time_elapsed_microseconds(start);
    shared->error = r.error;
    shared->value = r.value;
    shared->loop_error = lio_loop_error(loop);
    return 0;
}

/* A loop with a listener. Port 0 binds an ephemeral port: nothing
 * connects, as no worker starts. */
static lio_loop *listening_loop(uint16_t port, lio_handler handler) {
    lio_loop *loop = lio_loop_create();
    if (!loop) return NULL;
    if (lc_is_err(lio_tcp_serve(loop, port, handler))) return NULL;
    return loop;
}

/* Runs body in a child under a watchdog of `seconds`. Returns its wait
 * status, and its CPU time from fork to exit in *cpu_us. */
static int32_t in_child(int32_t (*body)(void), int64_t seconds, int64_t *cpu_us) {
    lc_bytes_fill(shared, 0, sizeof *shared);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, seconds, 0 };   /* struct itimerval: once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        lc_kernel_exit(body());
    }
    *cpu_us = -1;
    if (pid < 0) return -1;
    int32_t status = -1;
    int64_t usage[18] = { 0 };   /* struct rusage: ru_utime and ru_stime first */
    if (lc_syscall4(SYS_wait4, pid, (int64_t)&status, 0, (int64_t)usage) == pid)
        *cpu_us = (usage[0] + usage[2]) * 1000000 + usage[1] + usage[3];
    return status;
}

static void say_measured(int32_t status, int64_t cpu_us) {
    say("  ");
    if ((status & 0x7f) != 0) {
        say("no result: the child died of signal ");
        lc_print_signed(TEST_FD, status & 0x7f);
    } else {
        say(lc_error_name(shared->error));
        say(" after ");
        lc_print_signed(TEST_FD, shared->elapsed_us);
        say(" us");
    }
    say(", the child's CPU ");
    lc_print_signed(TEST_FD, cpu_us);
    say(" us (");
    lc_print_signed(TEST_FD, cpu_us / TICK_US);
    say(" ticks)\n");
}

/* Runs a case that must fail at once with `error`, and checks it. False
 * when the child did not get to the call's result. */
static bool expect_error_at_once(int32_t (*body)(void), int32_t error) {
    int32_t status = -1;
    int64_t cpu_us = -1;
    for (int32_t attempt = 0; attempt < TRIES; attempt++) {
        status = in_child(body, 1, &cpu_us);
        say_measured(status, cpu_us);
        bool right_but_late = status == 0 && shared->error == error &&
                              cpu_us >= 0 && cpu_us < MAX_CPU_US &&
                              shared->elapsed_us >= MAX_ELAPSED_US;
        if (!right_but_late) break;
    }
    TEST_ASSERT_EQ(status & 0x7f, 0);          /* 14, SIGALRM: no result after 1 s */
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* a step before the call failed */
    if (status != 0) return false;
    TEST_ASSERT_EQ(shared->error, error);
    TEST_ASSERT_EQ(shared->loop_error, error);
    TEST_ASSERT(shared->elapsed_us < MAX_ELAPSED_US);
    TEST_ASSERT(cpu_us >= 0 && cpu_us < MAX_CPU_US);
    return true;
}

/* ===== No worker gets a ring ===== */

static int32_t workers_without_fds(void) {
    lio_loop *loop = listening_loop(0, serve_nothing);
    if (!loop) return 10;
    /* The lowest free fd, above the ring's and the listener's. */
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe < 0) return 11;
    lc_kernel_close_file((int32_t)probe);
    uint64_t limit[2] = { (uint64_t)probe, (uint64_t)probe };   /* struct rlimit */
    if (lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)limit, 0) < 0) return 12;
    shared->fd_limit = probe;
    return run_threaded(loop);
}

static void test_no_worker_gets_a_ring(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    (void)expect_error_at_once(workers_without_fds, LC_ERR_MFILE);
    say("  RLIMIT_NOFILE was ");
    lc_print_signed(TEST_FD, shared->fd_limit);
    lc_print_newline(TEST_FD);
}

#ifdef LC_FAULTINJECT

/* ===== No worker gets a thread ===== */

static int32_t workers_without_threads(void) {
    lio_loop *loop = listening_loop(0, serve_nothing);
    if (!loop) return 10;
    lc_fault_rule every_clone = { .nr = SYS_clone, .nth = 1, .count = 0, .error = LC_ERR_AGAIN };
    lc_result rule = lc_fault_arm(&every_clone);
    if (lc_is_err(rule)) return 11;
    int32_t status = run_threaded(loop);
    shared->clone_failures = lc_fault_hits(rule.value);
    return status;
}

static void test_no_worker_gets_a_thread(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    if (!expect_error_at_once(workers_without_threads, LC_ERR_AGAIN)) return;
    TEST_ASSERT_EQ(shared->clone_failures, (uint64_t)WORKERS);   /* each worker was tried */
}

/* ===== Three of four workers start ===== */

static lio_loop *partial_loop;
static _Atomic(int32_t) partial_returned;

static void echo(lio_stream *stream) {
    char buf[64];
    int32_t n = lio_read(stream, buf, sizeof buf);
    if (n > 0) (void)lio_write(stream, buf, (uint32_t)n);
}

/* Started before the rule is armed. Echoes once through the workers, then
 * stops the loop until the call returns. One stop would do now, as a stop
 * made before the workers have started is kept (lio-5); this was written
 * when such a stop was lost. */
static int32_t client_then_stop(void *arg) {
    (void)arg;
    lc_time_sleep_milliseconds(100);
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, PARTIAL_PORT);
    if (lc_is_ok(c)) {
        int32_t fd = (int32_t)c.value;
        char reply[8];
        if (lc_is_ok(lc_socket_send(fd, "ping", 4))) {
            lc_result got = lc_socket_receive(fd, reply, sizeof reply);
            shared->echoed = lc_is_ok(got) && got.value == 4 &&
                             lc_string_equal(reply, 4, "ping", 4);
        }
        lc_socket_close(fd);
    }
    for (int i = 0; i < 40 && !atomic_load(&partial_returned); i++) {
        lio_loop_stop(partial_loop);
        lc_time_sleep_milliseconds(100);
    }
    return 0;
}

static int32_t three_of_four_start(void) {
    partial_loop = listening_loop(PARTIAL_PORT, echo);
    if (!partial_loop) return 10;
    lc_thread client;
    if (lc_is_err(lc_thread_create(&client, client_then_stop, NULL))) return 11;
    lc_fault_rule second_clone = { .nr = SYS_clone, .nth = 2, .count = 1, .error = LC_ERR_AGAIN };
    lc_result rule = lc_fault_arm(&second_clone);
    if (lc_is_err(rule)) return 12;
    lc_result r = lio_loop_run_threaded(partial_loop, WORKERS);
    atomic_store(&partial_returned, 1);
    shared->error = r.error;
    shared->value = r.value;
    shared->loop_error = lio_loop_error(partial_loop);
    shared->clone_failures = lc_fault_hits(rule.value);
    lc_thread_join(&client);
    return 0;
}

static void test_three_of_four_workers_start(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    int64_t cpu_us = -1;
    int32_t status = in_child(three_of_four_start, 10, &cpu_us);
    TEST_REQUIRE_EQ(status & 0x7f, 0);         /* 14, SIGALRM: it did not stop */
    TEST_REQUIRE_EQ((status >> 8) & 0xff, 0);
    TEST_ASSERT_EQ(shared->error, 0);
    TEST_ASSERT_EQ(shared->value, WORKERS - 1);
    TEST_ASSERT_EQ(shared->loop_error, 0);
    TEST_ASSERT_EQ(shared->clone_failures, (uint64_t)1);
    TEST_ASSERT_EQ(shared->echoed, 1);
}

#endif /* LC_FAULTINJECT */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr ring = lc_async_ring_create(4);
    have_io_uring = lc_ptr_is_ok(ring);
    if (have_io_uring) lc_async_ring_destroy(ring.value);
    shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) return 2;

    TEST_RUN(test_no_worker_gets_a_ring);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_no_worker_gets_a_thread);
    TEST_RUN(test_three_of_four_workers_start);
#endif
    return test_main();
}
