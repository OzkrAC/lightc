/*
 * test_lightio.c — tests for the lightio async event loop.
 *
 * lightio needs io_uring (Linux 5.10+); if it is unavailable every test
 * skips, as in test_async. These exercise the accept -> coroutine ->
 * lio_read/lio_write -> completion -> slot-cleanup path end to end (previously
 * untested), which is exactly the path the H4 submission-handling and
 * slot-rollback fixes touch.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/socket.h>
#include <lightc/signal.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

/* Set by main's probe; without io_uring each test skips. */
static bool io_uring_available;
#define NO_IO_URING "io_uring not available (Linux 5.10+ required)"

/* ===== Echo handler + server thread ===== */

static void echo_handler(lio_stream *stream) {
    char buf[4096];
    for (;;) {
        int32_t n = lio_read(stream, buf, sizeof(buf));
        if (n <= 0) break;
        int32_t w = lio_write(stream, buf, (uint32_t)n);
        if (w <= 0) break;
    }
}

static int32_t server_thread(void *arg) {
    lio_loop_run((lio_loop *)arg);
    return 0;
}

/* Stop a running loop and join its thread. The loop may be parked in
 * io_uring_enter, so a throwaway connection triggers an accept completion to
 * wake it (same technique the lightio examples use). */
static void stop_and_join(lio_loop *loop, lc_thread *t, uint16_t port) {
    lio_loop_stop(loop);
    lc_result r = lc_socket_connect_to(127, 0, 0, 1, port);
    if (!lc_is_err(r)) lc_socket_close((int32_t)r.value);
    lc_thread_join(t);
}

/* One request/response over a fresh connection. Returns true on a correct echo. */
static bool echo_once(uint16_t port, const char *msg, size_t len) {
    lc_result r = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_err(r)) return false;
    int32_t fd = (int32_t)r.value;

    if (lc_is_err(lc_socket_send(fd, msg, len))) { lc_socket_close(fd); return false; }

    char buf[4096];
    lc_result rr = lc_socket_receive(fd, buf, sizeof(buf));
    lc_socket_close(fd);

    return !lc_is_err(rr) && rr.value == (int64_t)len &&
           lc_string_equal(buf, (size_t)rr.value, msg, len);
}

/* ===== Test: single echo round-trip ===== */

static void test_lightio_echo_roundtrip(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    const uint16_t port = 19910;

    lio_loop *loop = lio_loop_create();
    TEST_ASSERT_NOT_NULL(loop);
    TEST_ASSERT_OK(lio_tcp_serve(loop, port, echo_handler));

    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, server_thread, loop));
    lc_time_sleep_milliseconds(50);  /* let the server start accepting */

    const char msg[] = "hello lightio";
    TEST_ASSERT(echo_once(port, msg, sizeof(msg) - 1));

    stop_and_join(loop, &t, port);
    TEST_ASSERT_EQ(lio_loop_error(loop), 0);   /* stopped, not failed */
    lio_loop_destroy(loop);
}

/* ===== Test: many sequential connections recycle slots cleanly =====
 *
 * Each connection runs a handler coroutine to completion, which must free its
 * slot (state -> FREE, active_count decremented, stack unmapped). If slots
 * leaked instead of recycling, the server would run out after LIO_MAX_SLOTS and
 * stop echoing; 200 sequential round-trips on a single loop exercise that
 * recycling well past any small-slot boundary.
 */
static void test_lightio_sequential_reuse(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    const uint16_t port = 19911;

    lio_loop *loop = lio_loop_create();
    TEST_ASSERT_NOT_NULL(loop);
    TEST_ASSERT_OK(lio_tcp_serve(loop, port, echo_handler));

    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, server_thread, loop));
    lc_time_sleep_milliseconds(50);

    char msg[32];
    for (int i = 0; i < 200; i++) {
        /* Vary the payload so a stale buffer can't masquerade as a pass. */
        int32_t len = 0;
        msg[len++] = 'r'; msg[len++] = 'q';
        msg[len++] = (char)('0' + (i / 100) % 10);
        msg[len++] = (char)('0' + (i / 10) % 10);
        msg[len++] = (char)('0' + i % 10);
        TEST_ASSERT(echo_once(port, msg, (size_t)len));
    }

    stop_and_join(loop, &t, port);
    lio_loop_destroy(loop);
}

/* ===== Test: multiple concurrent clients ===== */

typedef struct { uint16_t port; _Atomic(int32_t) *passed; } client_args;

static int32_t client_thread(void *arg) {
    client_args *a = (client_args *)arg;
    lc_time_sleep_milliseconds(10);  /* stagger connects */
    const char msg[] = "concurrent";
    if (echo_once(a->port, msg, sizeof(msg) - 1)) {
        atomic_fetch_add(a->passed, 1);
    }
    return 0;
}

static void test_lightio_concurrent_clients(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    const uint16_t port = 19912;

    lio_loop *loop = lio_loop_create();
    TEST_ASSERT_NOT_NULL(loop);
    TEST_ASSERT_OK(lio_tcp_serve(loop, port, echo_handler));

    lc_thread server;
    TEST_ASSERT_OK(lc_thread_create(&server, server_thread, loop));
    lc_time_sleep_milliseconds(50);

    #define LIO_TEST_CLIENTS 8
    _Atomic(int32_t) passed = 0;
    client_args ca = { port, &passed };
    lc_thread clients[LIO_TEST_CLIENTS];
    for (int i = 0; i < LIO_TEST_CLIENTS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&clients[i], client_thread, &ca));
    }
    for (int i = 0; i < LIO_TEST_CLIENTS; i++) {
        lc_thread_join(&clients[i]);
    }

    TEST_ASSERT_EQ(atomic_load(&passed), LIO_TEST_CLIENTS);

    stop_and_join(loop, &server, port);
    lio_loop_destroy(loop);
}

/* ===== Test: a handler's stack is aligned as after a call =====
 *
 * lio_test_entry_sp reads the stack pointer as its first instruction, so as
 * the handler's call left it, as test_coroutine's probe does: the ABI has
 * rsp & 15 == 8 there on x86_64, after the pushed return address, and
 * sp & 15 == 0 on aarch64. A coroutine entered misaligned by 8 runs its
 * whole call tree so, and an aligned SSE spill (movaps) faults. */

#if defined(__x86_64__)
__asm__(".text\n"
        ".globl lio_test_entry_sp\n"
        ".type lio_test_entry_sp, @function\n"
        "lio_test_entry_sp:\n"
        "    mov %rsp, %rax\n"
        "    ret\n"
        ".size lio_test_entry_sp, . - lio_test_entry_sp\n");
#define ENTRY_SP_MOD 8u
#elif defined(__aarch64__)
__asm__(".text\n"
        ".globl lio_test_entry_sp\n"
        ".type lio_test_entry_sp, %function\n"
        "lio_test_entry_sp:\n"
        "    mov x0, sp\n"
        "    ret\n"
        ".size lio_test_entry_sp, . - lio_test_entry_sp\n");
#define ENTRY_SP_MOD 0u
#endif
extern uintptr_t lio_test_entry_sp(void);

static _Atomic(int32_t) probe_ran;
static uintptr_t probe_sp;

static void align_handler(lio_stream *stream) {
    (void)stream;
    probe_sp = lio_test_entry_sp();
    atomic_store(&probe_ran, 1);
}

/* Connects to `port`, and waits up to 5 s for *done. */
static void connect_and_wait(uint16_t port, _Atomic(int32_t) *done) {
    lc_result r = lc_socket_connect_to(127, 0, 0, 1, port);
    for (int i = 0; i < 500 && !atomic_load(done); i++) lc_time_sleep_milliseconds(10);
    if (!lc_is_err(r)) lc_socket_close((int32_t)r.value);
}

static void test_lightio_handler_stack_alignment(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    const uint16_t port = 19913;
    lio_loop *loop = lio_loop_create();
    TEST_REQUIRE_NOT_NULL(loop);
    TEST_ASSERT_OK(lio_tcp_serve(loop, port, align_handler));
    lc_thread server;
    TEST_ASSERT_OK(lc_thread_create(&server, server_thread, loop));
    lc_time_sleep_milliseconds(50);

    connect_and_wait(port, &probe_ran);
    stop_and_join(loop, &server, port);
    lio_loop_destroy(loop);

    TEST_ASSERT_EQ(atomic_load(&probe_ran), 1);
    TEST_ASSERT_EQ((unsigned)(probe_sp & 15), ENTRY_SP_MOD);
}

/* ===== Test: a handler's stack overflow faults =====
 *
 * Each handler's stack has a guard page below it, so a handler that
 * recurses past its 64 KiB dies of SIGSEGV where the overflow starts,
 * instead of running on into the mapping below. A child runs the loop,
 * under a watchdog of 5 s, and must die of SIGSEGV. */

[[gnu::noinline]] static int32_t recurse(int32_t depth) {
    volatile char frame[512];
    frame[0] = (char)depth;
    if (depth == 0) return frame[0];
    int32_t below = recurse(depth - 1);
    __asm__ volatile("" : : "r"(frame) : "memory");   /* keeps each frame */
    return below + frame[0];
}

static volatile int32_t recursed;

static void overflow_handler(lio_stream *stream) {
    (void)stream;
    recursed = recurse(4096);   /* 2 MiB of frames, on a 64 KiB stack */
}

static int32_t connect_once(void *arg) {
    uint16_t port = (uint16_t)(uintptr_t)arg;
    lc_time_sleep_milliseconds(50);
    lc_result r = lc_socket_connect_to(127, 0, 0, 1, port);
    if (!lc_is_err(r)) lc_time_sleep_milliseconds(5000);
    return 0;
}

static void test_lightio_handler_stack_overflow_faults(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    const uint16_t port = 19914;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, 5, 0 };   /* struct itimerval: 5 s, once */
        (void)lc_syscall3(SYS_setitimer, 0 /* ITIMER_REAL */, (int64_t)watchdog, 0);
        lio_loop *loop = lio_loop_create();
        if (!loop || lc_is_err(lio_tcp_serve(loop, port, overflow_handler))) lc_kernel_exit(2);
        lc_thread client;
        if (lc_is_err(lc_thread_create(&client, connect_once, (void *)(uintptr_t)port))) lc_kernel_exit(3);
        lio_loop_run(loop);
        lc_kernel_exit(4);   /* the overflow did not fault */
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = 0;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status & 0x7f, LC_SIGSEGV);
}

/* ===== lio_loop_create_ex =====
 *
 * It gives the errno that lio_loop_create drops. A child sets RLIMIT_NOFILE
 * to its lowest free fd, so a ring can get no fd: lc_async_ring_create
 * fails with EMFILE, and lio_loop_create_ex must give the same, where
 * lio_loop_create gives NULL.
 */

#define RLIMIT_NOFILE 7

static int32_t create_ex_at_the_fd_limit(void) {
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe < 0) return 10;
    lc_kernel_close_file((int32_t)probe);
    uint64_t limit[2] = { (uint64_t)probe, (uint64_t)probe };   /* struct rlimit */
    if (lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)limit, 0) < 0) return 11;
    lc_result_ptr ring = lc_async_ring_create(4);
    if (ring.error != LC_ERR_MFILE) return 12;
    lc_result_ptr loop = lio_loop_create_ex();
    if (loop.error != LC_ERR_MFILE || loop.value != NULL) return 13;
    if (lio_loop_create() != NULL) return 14;
    return 0;
}

static void test_lightio_loop_create_ex(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    lc_result_ptr created = lio_loop_create_ex();
    TEST_REQUIRE_PTR_OK(created);
    TEST_REQUIRE_NOT_NULL(created.value);
    TEST_ASSERT_EQ(lio_loop_error(created.value), 0);
    lio_loop_destroy(created.value);

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(create_ex_at_the_fd_limit());
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status & 0x7f, 0);
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* 12 to 14 name the check that failed */
}

/* ===== lio_loop_run_threaded counts its workers =====
 *
 * Once stopped, it returns the number of workers that started: as many as
 * asked for, and 4 for 0. It echoes through them first. It returns at once
 * only when none started, which tests/regress/lio-4 and
 * v-lio-noserver-spin check. A stop that comes before it has started its
 * workers is lost, so the test stops it until it returns.
 */

typedef struct {
    lio_loop        *loop;
    uint32_t         workers;    /* what it is asked for */
    lc_result        result;
    _Atomic(int32_t) returned;
} threaded_run;

static int32_t threaded_server_thread(void *arg) {
    threaded_run *run = (threaded_run *)arg;
    run->result = lio_loop_run_threaded(run->loop, run->workers);
    atomic_store(&run->returned, 1);
    return 0;
}

static void check_threaded_count(uint16_t port, uint32_t workers, int64_t started) {
    lio_loop *loop = lio_loop_create();
    TEST_REQUIRE_NOT_NULL(loop);
    lc_result served = lio_tcp_serve(loop, port, echo_handler);
    TEST_ASSERT_OK(served);
    if (lc_is_err(served)) { lio_loop_destroy(loop); return; }

    /* Static, as a server that never returns goes on to write it. */
    static threaded_run run;
    run.loop = loop;
    run.workers = workers;
    run.result = lc_ok(0);
    atomic_store(&run.returned, 0);
    lc_thread server;
    lc_result made = lc_thread_create(&server, threaded_server_thread, &run);
    TEST_ASSERT_OK(made);
    if (lc_is_err(made)) { lio_loop_destroy(loop); return; }
    lc_time_sleep_milliseconds(50);

    /* Nothing would serve the echo had it returned already. */
    bool running = !atomic_load(&run.returned);
    TEST_ASSERT(running);
    if (running) {
        const char msg[] = "threaded";
        TEST_ASSERT(echo_once(port, msg, sizeof(msg) - 1));
    }

    for (int i = 0; i < 50 && !atomic_load(&run.returned); i++) {
        lio_loop_stop(loop);
        lc_time_sleep_milliseconds(100);
    }
    TEST_REQUIRE(atomic_load(&run.returned));   /* else the join would wait for ever */
    lc_thread_join(&server);

    TEST_ASSERT_OK(run.result);
    TEST_ASSERT_EQ(run.result.value, started);
    TEST_ASSERT_EQ(lio_loop_error(loop), 0);
    lio_loop_destroy(loop);
}

static void test_lightio_threaded_counts_its_workers(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    check_threaded_count(19920, 3, 3);
    check_threaded_count(19921, 0, 4);
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr probe = lc_async_ring_create(4);
    io_uring_available = lc_ptr_is_ok(probe);
    if (io_uring_available) lc_async_ring_destroy(probe.value);

    TEST_RUN(test_lightio_echo_roundtrip);
    TEST_RUN(test_lightio_sequential_reuse);
    TEST_RUN(test_lightio_concurrent_clients);
    TEST_RUN(test_lightio_handler_stack_alignment);
    TEST_RUN(test_lightio_handler_stack_overflow_faults);
    TEST_RUN(test_lightio_loop_create_ex);
    TEST_RUN(test_lightio_threaded_counts_its_workers);

    return test_main();
}
