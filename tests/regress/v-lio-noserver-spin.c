/*
 * v-lio-noserver-spin — lio_loop_run_threaded on a loop with no listener
 * must fail at once, not spin.
 *
 * lio_loop_run returns at once from a loop that has no listener and no
 * connection, but lio_loop_run_threaded started its workers on it anyway.
 * Each submitted an accept on fd -1, got -EBADF back at once, and re-armed
 * it, so every worker spun at full CPU, serving nothing, until
 * lio_loop_stop: as when lio_tcp_serve failed, say with EADDRINUSE, and the
 * program went on. It now returns LC_ERR_BADF at once, and starts no
 * worker.
 *
 * Each case runs lio_loop_run_threaded(loop, 4) in a child, on a loop that
 * was never given a listener, and on one whose lio_tcp_serve failed on a
 * port another socket listens on. Each must get LC_ERR_BADF within 100 ms,
 * using under 5 ticks of CPU, a tick being 10 ms: the child's whole CPU
 * time, from fork to exit and over all its threads, which wait4 reports in
 * its rusage. The time is the call's own, which only a stall of the machine
 * stretches, so a case that got its error, under the CPU bound but late,
 * runs again, up to 3 times. With the defect the call never returned: the
 * child dies of SIGALRM after 1 s, having used about 100 ticks a worker.
 * The program needs io_uring, which qemu-user lacks, and skips there.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

#define WORKERS        4
#define ITIMER_REAL    0
#define TICK_US        10000        /* USER_HZ is 100 on both arches */
#define MAX_CPU_US     (5 * TICK_US)
#define MAX_ELAPSED_US 100000
#define TRIES          3

/* What a child reports, in a page it shares with the parent. */
typedef struct {
    int32_t error;        /* the call's .error */
    int32_t loop_error;   /* lio_loop_error after it */
    int64_t value;        /* the call's .value */
    int64_t elapsed_us;   /* the call's wall time */
    int32_t serve_error;  /* why lio_tcp_serve failed, or 0 */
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

/* The call each case makes, timed. */
static int32_t run_threaded(lio_loop *loop) {
    int64_t start = lc_time_start_timer();
    lc_result r = lio_loop_run_threaded(loop, WORKERS);
    shared->elapsed_us = lc_time_elapsed_microseconds(start);
    shared->error = r.error;
    shared->value = r.value;
    shared->loop_error = lio_loop_error(loop);
    return 0;
}

/* Runs body in a child under a watchdog of 1 s. Returns its wait status,
 * and its CPU time from fork to exit in *cpu_us. */
static int32_t in_child(int32_t (*body)(void), int64_t *cpu_us) {
    lc_bytes_fill(shared, 0, sizeof *shared);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, 1, 0 };   /* struct itimerval: 1 s, once */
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

/* Runs a case that must fail at once with LC_ERR_BADF, and checks it.
 * False when the child did not get to the call's result. */
static bool expect_ebadf_at_once(int32_t (*body)(void)) {
    int32_t status = -1;
    int64_t cpu_us = -1;
    for (int32_t attempt = 0; attempt < TRIES; attempt++) {
        status = in_child(body, &cpu_us);
        say_measured(status, cpu_us);
        bool right_but_late = status == 0 && shared->error == LC_ERR_BADF &&
                              cpu_us >= 0 && cpu_us < MAX_CPU_US &&
                              shared->elapsed_us >= MAX_ELAPSED_US;
        if (!right_but_late) break;
    }
    TEST_ASSERT_EQ(status & 0x7f, 0);          /* 14, SIGALRM: spinning after 1 s */
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* a step before the call failed */
    if (status != 0) return false;
    TEST_ASSERT_EQ(shared->error, LC_ERR_BADF);
    TEST_ASSERT_EQ(shared->loop_error, LC_ERR_BADF);
    TEST_ASSERT(shared->elapsed_us < MAX_ELAPSED_US);
    TEST_ASSERT(cpu_us >= 0 && cpu_us < MAX_CPU_US);
    return true;
}

/* ===== A loop never given a listener ===== */

static int32_t never_listened(void) {
    lio_loop *loop = lio_loop_create();
    if (!loop) return 10;
    return run_threaded(loop);
}

static void test_loop_that_never_listened(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    (void)expect_ebadf_at_once(never_listened);
}

/* ===== A loop whose lio_tcp_serve failed ===== */

static int32_t listen_failed(void) {
    /* Another socket listens on an ephemeral port, which the loop then
     * cannot bind: SO_REUSEADDR does not share a port that is listened on. */
    lc_socket_address any = lc_socket_address_any(0);
    lc_result held = lc_socket_listen_on(&any, 16);
    if (lc_is_err(held)) return 10;
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    if (lc_kernel_getsockname((int32_t)held.value, &bound, &bound_length) != 0) return 11;

    lio_loop *loop = lio_loop_create();
    if (!loop) return 12;
    lc_result served = lio_tcp_serve(loop, lc_network_to_host_16(bound.port), serve_nothing);
    if (lc_is_ok(served)) return 13;   /* the port was not taken */
    shared->serve_error = served.error;
    return run_threaded(loop);
}

static void test_loop_whose_listen_failed(void) {
    if (!have_io_uring) TEST_SKIP(NO_IO_URING);
    if (!expect_ebadf_at_once(listen_failed)) return;
    TEST_ASSERT_EQ(shared->serve_error, LC_ERR_ADDRINUSE);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr ring = lc_async_ring_create(4);
    have_io_uring = lc_ptr_is_ok(ring);
    if (have_io_uring) lc_async_ring_destroy(ring.value);
    shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) return 2;

    TEST_RUN(test_loop_that_never_listened);
    TEST_RUN(test_loop_whose_listen_failed);
    return test_main();
}
