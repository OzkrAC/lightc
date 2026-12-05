/*
 * test_lightio.c — tests for the lightio async event loop.
 *
 * lightio needs io_uring (Linux 5.10+); if it is unavailable every test
 * that runs a loop skips, as in test_async. These exercise the accept -> coroutine ->
 * lio_read/lio_write -> completion -> slot-cleanup path end to end (previously
 * untested), which is exactly the path the H4 submission-handling and
 * slot-rollback fixes touch.
 */

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/socket.h>
#include <lightc/signal.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include "uring_fault.h"   /* in_child and the seccomp filter's parts */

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
 * io_uring_enter: the stop's write to the loop's eventfd wakes it, so no
 * connection is needed (tests/regress/lio-1 checks that). */
static void stop_and_join(lio_loop *loop, lc_thread *t) {
    lio_loop_stop(loop);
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

    stop_and_join(loop, &t);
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

    stop_and_join(loop, &t);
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

    stop_and_join(loop, &server);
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
    stop_and_join(loop, &server);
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
 * v-lio-noserver-spin check. One stop ends it, and the test waits 5 s at
 * most for it to return, so that the join cannot wait for ever.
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

    lio_loop_stop(loop);
    for (int i = 0; i < 500 && !atomic_load(&run.returned); i++) lc_time_sleep_milliseconds(10);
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

/* ===== A loop's fds =====
 *
 * A loop holds two fds, its ring's and the eventfd by which lio_loop_stop
 * wakes it, and both are close-on-exec. lio_loop_run_threaded closes its
 * workers' fds as it returns, and lio_loop_destroy closes the loop's: the
 * fds open after each are those open before the loop, and its listener.
 */

#define FD_SCAN    1024
#define F_GETFD_OP 1
#define CLOEXEC    1

/* Whether fd is open; when it is, what it is in kind, as readlink of
 * /proc/self/fd gives it, such as "anon_inode:[eventfd]". */
static bool fd_open(int32_t fd, char *kind, size_t size) {
    if (lc_syscall3(SYS_fcntl, fd, F_GETFD_OP, 0) < 0) return false;
    char path[32];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/fd/");
    lc_format_add_signed(&f, fd);
    lc_format_finish(&f);
    lc_sysret len = lc_kernel_readlinkat(AT_FDCWD, path, kind, size - 1);
    kind[len > 0 ? len : 0] = 0;
    return true;
}

static void open_fds(bool open[FD_SCAN]) {
    char kind[64];
    for (int32_t fd = 0; fd < FD_SCAN; fd++) open[fd] = fd_open(fd, kind, sizeof kind);
}

/* The fds open now and not in before: how many, and of them how many are
 * close-on-exec, rings and eventfds. */
typedef struct { int32_t count, close_on_exec, rings, eventfds; } new_fds;

static new_fds fds_since(const bool before[FD_SCAN]) {
    new_fds found = { 0, 0, 0, 0 };
    char kind[64];
    for (int32_t fd = 0; fd < FD_SCAN; fd++) {
        if (before[fd] || !fd_open(fd, kind, sizeof kind)) continue;
        found.count++;
        if (lc_syscall3(SYS_fcntl, fd, F_GETFD_OP, 0) & CLOEXEC) found.close_on_exec++;
        size_t n = lc_string_length(kind);
        if (lc_string_equal(kind, n, "anon_inode:[io_uring]", 21)) found.rings++;
        if (lc_string_equal(kind, n, "anon_inode:[eventfd]", 20)) found.eventfds++;
    }
    return found;
}

static void test_lightio_loop_fds(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    static bool before[FD_SCAN], serving[FD_SCAN];
    open_fds(before);

    lio_loop *loop = lio_loop_create();
    TEST_REQUIRE_NOT_NULL(loop);
    new_fds made = fds_since(before);
    TEST_ASSERT_EQ(made.count, 2);
    TEST_ASSERT_EQ(made.rings, 1);
    TEST_ASSERT_EQ(made.eventfds, 1);
    TEST_ASSERT_EQ(made.close_on_exec, 2);

    /* A threaded run, which a stop made before it ends once its workers
     * have started: their rings and eventfds are closed when it returns. */
    lc_result served = lio_tcp_serve(loop, 0, echo_handler);
    TEST_ASSERT_OK(served);
    if (lc_is_ok(served)) {
        open_fds(serving);
        lio_loop_stop(loop);
        lc_result run = lio_loop_run_threaded(loop, 3);
        TEST_ASSERT_OK(run);
        TEST_ASSERT_EQ(run.value, (int64_t)3);
        TEST_ASSERT_EQ(fds_since(serving).count, 0);
    }

    lio_loop_destroy(loop);
    TEST_ASSERT_EQ(fds_since(before).count, 0);
}

/* ===== A loop whose eventfd the program closed =====
 *
 * Closed before the run, the loop's read of its eventfd fails, with EBADF,
 * and the loop stops, with that errno in lio_loop_error, instead of arming
 * the read again at once for ever, at full CPU. Closed while the run waits,
 * with the read in flight, a stop's write fails, but a stop from a handler
 * on the loop's thread still ends the wait by its signal, and the run
 * returns, with 0, without waiting for the read on its way out. Each runs
 * in a child under a watchdog of 5 s, which exits 0 when the run returned
 * as it should.
 */

static lio_loop *closed_loop;

static void stop_closed_loop(int signo) {
    (void)signo;
    lio_loop_stop(closed_loop);
}

static int32_t run_closed_loop(void *arg) {
    (void)arg;
    lio_loop_run(closed_loop);
    return 0;
}

/* A loop listening on port 0, and in *eventfd the fd of its eventfd. */
static lio_loop *loop_and_its_eventfd(int32_t *eventfd) {
    static bool before[FD_SCAN];
    open_fds(before);
    lio_loop *loop = lio_loop_create();
    if (!loop) return NULL;
    char kind[64];
    *eventfd = -1;
    for (int32_t fd = 0; fd < FD_SCAN; fd++) {
        if (before[fd] || !fd_open(fd, kind, sizeof kind)) continue;
        if (lc_string_equal(kind, lc_string_length(kind), "anon_inode:[eventfd]", 20)) *eventfd = fd;
    }
    if (*eventfd < 0 || lc_is_err(lio_tcp_serve(loop, 0, echo_handler))) return NULL;
    return loop;
}

static int32_t eventfd_closed_before_the_run(void) {
    int32_t eventfd;
    lio_loop *loop = loop_and_its_eventfd(&eventfd);
    if (!loop) return 10;
    lc_kernel_close_file(eventfd);
    lio_loop_run(loop);   /* returns, or the watchdog ends the child */
    return lio_loop_error(loop) == LC_ERR_BADF ? 0 : 11;
}

static int32_t eventfd_closed_while_the_run_waits(void) {
    int32_t eventfd;
    closed_loop = loop_and_its_eventfd(&eventfd);
    if (!closed_loop) return 10;
    if (lc_is_err(lc_signal_handle(LC_SIGUSR1, stop_closed_loop))) return 11;
    lc_thread runner;
    lc_result started = lc_thread_create(&runner, run_closed_loop, NULL);
    if (lc_is_err(started)) return 12;
    lc_time_sleep_milliseconds(50);   /* the run waits, its read in flight */
    lc_kernel_close_file(eventfd);
    (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), (int32_t)started.value, LC_SIGUSR1);
    lc_thread_join(&runner);   /* returns, or the watchdog ends the child */
    return lio_loop_error(closed_loop) == 0 ? 0 : 13;
}

static void expect_returns_in_child(int32_t (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, 5, 0 };   /* struct itimerval: 5 s, once */
        (void)lc_syscall3(SYS_setitimer, 0 /* ITIMER_REAL */, (int64_t)watchdog, 0);
        lc_kernel_exit(body());
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status & 0x7f, 0);          /* 14, SIGALRM: the run did not return */
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* the run returned with the wrong errno */
}

static void test_lightio_closed_eventfd_stops_the_loop(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    expect_returns_in_child(eventfd_closed_before_the_run);
    expect_returns_in_child(eventfd_closed_while_the_run_waits);
}

/* ===== A listener's error is kept until a new listener =====
 *
 * An accept that fails with an error of the listener's, here EBADF, as
 * the program closed it, stops the loop's accepting: a run with no
 * connection returns at once, with that errno for lio_loop_error, and so
 * does the next run of the loop, which does not try the listener again.
 * lio_tcp_serve gives the loop a new listener, and a run then serves it,
 * and returns with 0 once stopped. tests/regress/lio-2 checks the other
 * errors. It runs in a child under a watchdog of 5 s, which exits with 0
 * when each step did as it should, or with the step that did not.
 */

static lio_loop *relisten_loop;

static int32_t run_relisten_loop(void *arg) {
    (void)arg;
    lio_loop_run(relisten_loop);
    return 0;
}

/* The lowest free fd: the next socket's. */
static int32_t next_fd(void) {
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (probe >= 0) lc_kernel_close_file((int32_t)probe);
    return (int32_t)probe;
}

static int32_t listener_error_kept_until_relisten(void) {
    relisten_loop = lio_loop_create();
    if (!relisten_loop) return 10;
    int32_t listener = next_fd();
    if (listener < 0 || lc_is_err(lio_tcp_serve(relisten_loop, 0, echo_handler))) return 11;
    lc_kernel_close_file(listener);
    for (int32_t run = 0; run < 2; run++) {
        lio_loop_run(relisten_loop);   /* returns at once, or the watchdog ends the child */
        if (lio_loop_error(relisten_loop) != LC_ERR_BADF) return 12 + run;
    }
    listener = next_fd();
    if (listener < 0 || lc_is_err(lio_tcp_serve(relisten_loop, 0, echo_handler))) return 14;
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    if (lc_kernel_getsockname(listener, &bound, &bound_length) != 0) return 15;
    lc_thread server;
    if (lc_is_err(lc_thread_create(&server, run_relisten_loop, NULL))) return 16;
    const char msg[] = "again";
    bool echoed = echo_once(lc_network_to_host_16(bound.port), msg, sizeof msg - 1);
    stop_and_join(relisten_loop, &server);
    if (!echoed) return 17;
    return lio_loop_error(relisten_loop) == 0 ? 0 : 18;
}

static void test_lightio_listener_error_kept_until_relisten(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    expect_returns_in_child(listener_error_kept_until_relisten);
}

/* ===== A run after a stop accepts again =====
 *
 * A connection that comes as the loop stops completes its accept while the
 * stop is pending. The loop armed no accept after one then, and no run
 * armed one, so a loop run again after such a stop served the connections
 * it had and accepted no more. Each run now arms the accept in its first
 * pass. Here the first client's handler stops the loop, then keeps the
 * loop's thread busy until a second client has connected and 20 ms more,
 * so the second's accept completes with the stop pending. The next run
 * must serve the second, then accept and serve a third. It runs in a child
 * under a watchdog of 5 s, which exits with 0 when each step did as it
 * should, or with the step that did not.
 */

#define AGAIN_WAIT_MS 2000

static lio_loop *again_loop;
static _Atomic(int32_t) again_stopping;    /* the first handler stopped the loop */
static _Atomic(int32_t) again_connected;   /* the second client connected */

static void stop_or_echo(lio_stream *stream) {
    char buf[16];
    int32_t n = lio_read(stream, buf, sizeof buf);
    if (n <= 0) return;
    if (!lc_string_equal(buf, (size_t)n, "stop", 4)) {
        (void)lio_write(stream, buf, (uint32_t)n);
        return;
    }
    lio_loop_stop(again_loop);
    atomic_store(&again_stopping, 1);
    /* Busy on the loop's thread, which so waits for no completion */
    while (!atomic_load(&again_connected)) { }
    int64_t until = lc_time_now_monotonic() + 20 * 1000000;
    while (lc_time_now_monotonic() < until) { }
}

static int32_t run_again_loop(void *arg) {
    (void)arg;
    lio_loop_run(again_loop);
    return 0;
}

/* A client of port whose receives wait AGAIN_WAIT_MS at most, or -1. */
static int32_t again_client(uint16_t port) {
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_err(c)) return -1;
    struct { int64_t seconds, microseconds; } wait = { AGAIN_WAIT_MS / 1000, 0 };
    (void)lc_socket_set_option((int32_t)c.value, LC_SOL_SOCKET, 20 /* SO_RCVTIMEO */,
                               &wait, sizeof wait);
    return (int32_t)c.value;
}

/* Whether fd gets the echo of msg back, AGAIN_WAIT_MS at most. The receive
 * starts again after an EINTR: a thread that used a ring is interrupted
 * when the kernel tears that ring down, as the loop's teardown does. */
static bool again_echoed(int32_t fd, const char *msg) {
    char buf[16];
    lc_result got;
    do
        got = lc_socket_receive(fd, buf, sizeof buf);
    while (got.error == LC_ERR_INTR);
    return lc_is_ok(got) && lc_string_equal(buf, (size_t)got.value, msg, lc_string_length(msg));
}

static int32_t accepts_again_after_a_stop(void) {
    again_loop = lio_loop_create();
    if (!again_loop) return 10;
    int32_t listener = next_fd();
    if (listener < 0 || lc_is_err(lio_tcp_serve(again_loop, 0, stop_or_echo))) return 11;
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    if (lc_kernel_getsockname(listener, &bound, &bound_length) != 0) return 12;
    uint16_t port = lc_network_to_host_16(bound.port);
    lc_thread server;
    if (lc_is_err(lc_thread_create(&server, run_again_loop, NULL))) return 13;

    int32_t first = again_client(port);
    if (first < 0 || lc_is_err(lc_socket_send(first, "stop", 4))) return 14;
    while (!atomic_load(&again_stopping)) lc_time_sleep_milliseconds(1);
    int32_t second = again_client(port);
    if (second < 0 || lc_is_err(lc_socket_send(second, "two", 3))) return 15;
    atomic_store(&again_connected, 1);
    lc_thread_join(&server);   /* the first run returns, for the stop */
    if (lio_loop_error(again_loop) != 0) return 16;

    if (lc_is_err(lc_thread_create(&server, run_again_loop, NULL))) return 17;
    bool second_served = again_echoed(second, "two");
    int32_t third = again_client(port);
    bool third_served = third >= 0 && lc_is_ok(lc_socket_send(third, "three", 5)) &&
                        again_echoed(third, "three");
    stop_and_join(again_loop, &server);
    if (!second_served) return 18;
    if (!third_served) return 19;   /* no accept was armed */
    return 0;
}

static void test_lightio_accepts_again_after_a_stop(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    expect_returns_in_child(accepts_again_after_a_stop);
}

/* ===== A loop's port binds again at once =====
 *
 * The loop's teardown cancels the accept in flight on its listener, the
 * loop's own after lio_loop_run and each worker's in
 * lio_loop_run_threaded, and reaps it, before lio_loop_destroy closes the
 * listener: nothing holds the listener then, and a new one binds the port
 * at once. Before, an accept left in flight as its ring was destroyed held
 * the listener, listening, until the kernel's asynchronous teardown of the
 * ring had cancelled it, and the bind failed with EADDRINUSE meanwhile.
 * Each round's connection is closed by the server first, so that it waits
 * in TIME_WAIT on the port, which a bind gets past only with SO_REUSEADDR:
 * lio_tcp_serve sets it, which getsockopt checks. The loop's thread runs
 * it and destroys it, as a program does, and the test binds the port again
 * as soon as that thread has been joined, REBIND_ROUNDS times, single and
 * threaded. It runs in a child under a watchdog of 5 s, which exits with
 * 0, or with the step that failed.
 */

#define REBIND_ROUNDS    5
#define REBIND_WORKERS   2
#define SO_REUSEADDR_OPT 2   /* asm-generic, as on both arches */

static lio_loop *rebind_loop;
static bool rebind_threaded;
static _Atomic(int32_t) rebind_stopped;   /* lio_loop_stop has returned */

/* Echoes once, and returns: the loop closes the connection first. */
static void reply_and_close(lio_stream *stream) {
    char buf[16];
    int32_t n = lio_read(stream, buf, sizeof buf);
    if (n > 0) (void)lio_write(stream, buf, (uint32_t)n);
}

/* The run, then the destroy, once the stop that ended the run has
 * returned, as it reads the loop after its flag ends the run. */
static int32_t run_and_destroy(void *arg) {
    (void)arg;
    if (rebind_threaded) (void)lio_loop_run_threaded(rebind_loop, REBIND_WORKERS);
    else lio_loop_run(rebind_loop);
    while (!atomic_load(&rebind_stopped)) lc_time_sleep_milliseconds(1);
    lio_loop_destroy(rebind_loop);
    return 0;
}

/* A receive of the client's that a signal does not end: the kernel's
 * teardown of a ring interrupts each thread that used it, as one that made
 * it, as a signal would, and a receive with a timeout, SO_RCVTIMEO, then
 * fails with EINTR, where one without restarts. */
static lc_result rebind_receive(int32_t fd, void *buf, size_t size) {
    lc_result got;
    do got = lc_socket_receive(fd, buf, size);
    while (got.error == LC_ERR_INTR);
    return got;
}

/* A loop listening on `port`, and in *listener its listener's fd. */
static lio_loop *rebind_listen(uint16_t port, lio_handler handler, int32_t *listener) {
    lio_loop *loop = lio_loop_create();
    if (!loop) return NULL;
    *listener = next_fd();
    lc_result served = lio_tcp_serve(loop, port, handler);
    if (lc_is_err(served)) {
        lio_loop_destroy(loop);
        return NULL;
    }
    return loop;
}

static int32_t rebind_round(void) {
    int32_t listener;
    rebind_loop = rebind_listen(0, reply_and_close, &listener);
    if (!rebind_loop) return 10;
    int32_t reuse = 0;
    uint32_t reuse_size = sizeof reuse;
    lc_result got = lc_socket_get_option(listener, LC_SOL_SOCKET, SO_REUSEADDR_OPT, &reuse, &reuse_size);
    if (lc_is_err(got) || reuse != 1) return 11;
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    if (lc_kernel_getsockname(listener, &bound, &bound_length) != 0) return 12;
    uint16_t port = lc_network_to_host_16(bound.port);

    atomic_store(&rebind_stopped, 0);
    lc_thread server;
    if (lc_is_err(lc_thread_create(&server, run_and_destroy, NULL))) return 13;
    int32_t client = again_client(port);
    if (client < 0 || lc_is_err(lc_socket_send(client, "bye", 3))) return 14;
    char reply[8];
    lc_result echoed = rebind_receive(client, reply, sizeof reply);
    if (lc_is_err(echoed) || !lc_string_equal(reply, (size_t)echoed.value, "bye", 3)) return 15;
    lc_result end = rebind_receive(client, reply, sizeof reply);
    if (lc_is_err(end) || end.value != 0) return 16;   /* the loop closed first */
    lc_socket_close(client);
    lio_loop_stop(rebind_loop);
    atomic_store(&rebind_stopped, 1);
    lc_thread_join(&server);

    lio_loop *again = rebind_listen(port, reply_and_close, &listener);
    if (!again) return 17;   /* EADDRINUSE */
    lio_loop_destroy(again);
    return 0;
}

static int32_t port_binds_again(void) {
    for (int32_t round = 0; round < 2 * REBIND_ROUNDS; round++) {
        rebind_threaded = round >= REBIND_ROUNDS;
        int32_t failed = rebind_round();
        if (failed != 0) {
            lc_print_string(TEST_FD, "  failed in round ", 18);
            lc_print_signed(TEST_FD, round);
            lc_print_newline(TEST_FD);
            return failed + (rebind_threaded ? 20 : 0);
        }
    }
    return 0;
}

static void test_lightio_port_binds_again_after_the_loop(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    expect_returns_in_child(port_binds_again);
}

/* ===== One listener a loop =====
 *
 * A second lio_tcp_serve on a loop whose listener accepts fails with
 * LC_ERR_BUSY and makes no socket: its accept may be in flight on the
 * first, as a run leaves it. Once an error of the listener's has stopped
 * the accepting, a new listener replaces it: one that was shut down, as
 * EINVAL says, is the loop's still, and is closed then. One whose number
 * the program closed, as EBADF says, or made another file's, as ENOTSOCK
 * says, is dropped instead, so that neither lio_tcp_serve nor
 * lio_loop_destroy closes the program's file at that number, after
 * lio_loop_run, and after lio_loop_run_threaded, whose workers find it so.
 * It runs in a child under a watchdog of 5 s, which exits with 0, or with
 * the step that failed.
 */

static bool fd_is_open(int32_t fd) {
    return lc_syscall3(SYS_fcntl, fd, F_GETFD_OP, 0) >= 0;
}

static int32_t one_listener_a_loop(void) {
    int32_t first;
    lio_loop *loop = rebind_listen(0, echo_handler, &first);
    if (!loop) return 10;
    int32_t next = next_fd();
    lc_result second = lio_tcp_serve(loop, 0, echo_handler);
    if (second.error != LC_ERR_BUSY) return 11;
    if (next_fd() != next) return 12;   /* it made a socket */

    /* Shut down: EINVAL stops the accepting, and the listener is replaced */
    if (lc_is_err(lc_socket_shutdown(first, LC_SHUT_READ))) return 13;
    lio_loop_run(loop);
    if (lio_loop_error(loop) != LC_ERR_INVAL) return 14;
    int32_t replacement = next_fd();
    if (lc_is_err(lio_tcp_serve(loop, 0, echo_handler))) return 15;
    if (fd_is_open(first) || !fd_is_open(replacement)) return 16;
    lio_loop_destroy(loop);
    if (fd_is_open(replacement)) return 17;
    return 0;
}

static int32_t run_threaded_closed_loop(void *arg) {
    (void)arg;
    (void)lio_loop_run_threaded(closed_loop, REBIND_WORKERS);
    return 0;
}

/* The program's file at the number of the listener it closed, or made
 * /dev/null, before the run: open still after lio_loop_destroy. */
static int32_t lost_listener(bool closed, bool threaded) {
    int32_t listener;
    lio_loop *loop = rebind_listen(0, echo_handler, &listener);
    if (!loop) return 30;
    lc_sysret null = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    if (null < 0) return 31;
    if (closed) {
        lc_kernel_close_file(listener);
        lc_kernel_close_file((int32_t)null);
    } else {
        if (lc_kernel_duplicate_fd((int32_t)null, listener, 0) < 0) return 32;
        lc_kernel_close_file((int32_t)null);
    }
    if (threaded) {
        closed_loop = loop;
        lc_thread runner;
        if (lc_is_err(lc_thread_create(&runner, run_threaded_closed_loop, NULL))) return 33;
        lc_time_sleep_milliseconds(50);   /* the workers find it so, and end */
        lio_loop_stop(loop);
        lc_thread_join(&runner);
    } else {
        lio_loop_run(loop);
    }
    int32_t expected = closed ? LC_ERR_BADF : LC_ERR_NOTSOCK;
    if (lio_loop_error(loop) != expected) return 34;
    if (closed) {
        /* The program's next file takes the number */
        lc_sysret file = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
        if (file != listener) return 35;
    }
    lio_loop_destroy(loop);
    if (!fd_is_open(listener)) return 36;   /* the loop closed the program's file */
    lc_kernel_close_file(listener);
    return 0;
}

static int32_t lost_listeners_stay_the_programs(void) {
    int32_t failed;
    if ((failed = lost_listener(true, false)) != 0) return failed;
    if ((failed = lost_listener(false, false)) != 0) return failed + 10;
    if ((failed = lost_listener(false, true)) != 0) return failed + 20;
    return 0;
}

static void test_lightio_one_listener_a_loop(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    expect_returns_in_child(one_listener_a_loop);
    expect_returns_in_child(lost_listeners_stay_the_programs);
}

/* ===== A handler's FP control state is its own =====
 *
 * Each handler runs in a coroutine, which starts with the FP control state
 * the loop's thread has when it accepts the connection, and keeps its own
 * across the switches that lio_read makes (MXCSR and the x87 control word
 * on x86_64, FPCR on aarch64). The loop's thread sets round up and runs
 * the loop. The first handler sets round toward zero and blocks in
 * lio_read; the second, accepted while the first waits, must start in
 * round up, the loop's, and sets round down and blocks too, as the loop
 * runs on one thread. The client then wakes the first, which must find
 * toward zero, then the second, which must find down, and the loop's
 * thread must have round up after the run. */

#if defined(__x86_64__)
static uint64_t fp_mode(void) {
    uint32_t mxcsr;
    uint16_t x87;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    __asm__ volatile("fnstcw %0" : "=m"(x87));
    return (uint64_t)(mxcsr & ~0x3fu) | (uint64_t)x87 << 32;   /* not the flags */
}
static void fp_set_mode(uint64_t word) {
    uint32_t mxcsr = (uint32_t)word;
    uint16_t x87 = (uint16_t)(word >> 32);
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
    __asm__ volatile("fldcw %0" : : "m"(x87));
}
static int64_t fp_round(double x) {
    int64_t r;
    __asm__ volatile("cvtsd2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}
#define FP_UP          0x00000b7f00005f80ull   /* MXCSR and the x87 control word */
#define FP_TOWARD_ZERO 0x00000f7f00007f80ull
#define FP_DOWN        0x0000077f00003f80ull
#elif defined(__aarch64__)
static uint64_t fp_mode(void) {
    uint64_t word;
    __asm__ volatile("mrs %0, fpcr" : "=r"(word));
    return word;
}
static void fp_set_mode(uint64_t word) {
    __asm__ volatile("msr fpcr, %0" : : "r"(word));
}
static int64_t fp_round(double x) {
    double r;
    __asm__ volatile("frinti %d0, %d1" : "=w"(r) : "w"(x));
    return (int64_t)r;
}
#define FP_UP          0x00400000ull           /* FPCR's RMode */
#define FP_TOWARD_ZERO 0x00c00000ull
#define FP_DOWN        0x00800000ull
#endif

static lio_loop *fp_loop;
static _Atomic(int32_t) fp_handlers;          /* handlers started */
static _Atomic(int32_t) fp_blocked[2];        /* handler i set its mode, and reads */
static _Atomic(int32_t) fp_done[2];           /* handler i resumed */
static uint64_t fp_started[2], fp_resumed[2], fp_loop_after;
static int64_t fp_rounded[2][2];              /* 2.7 and -2.7, rounded on resuming */
static volatile double fp_two_point_seven = 2.7;

static void fp_mode_handler(lio_stream *stream) {
    int32_t i = atomic_fetch_add(&fp_handlers, 1);
    if (i > 1) return;
    fp_started[i] = fp_mode();
    fp_set_mode(i == 0 ? FP_TOWARD_ZERO : FP_DOWN);
    atomic_store(&fp_blocked[i], 1);
    char byte;
    (void)lio_read(stream, &byte, 1);         /* the loop and the other handler run */
    fp_resumed[i] = fp_mode();
    fp_rounded[i][0] = fp_round(fp_two_point_seven);
    fp_rounded[i][1] = fp_round(-fp_two_point_seven);
    atomic_store(&fp_done[i], 1);
}

static int32_t run_fp_loop(void *arg) {
    (void)arg;
    fp_set_mode(FP_UP);
    lio_loop_run(fp_loop);
    fp_loop_after = fp_mode();
    return 0;
}

/* Waits up to 5 s for *flag; whether it was set. */
static bool fp_wait(_Atomic(int32_t) *flag) {
    for (int i = 0; i < 5000 && !atomic_load(flag); i++) lc_time_sleep_milliseconds(1);
    return atomic_load(flag) != 0;
}

/* Connects to port and sends nothing yet; the fd, or -1. */
static int32_t fp_connect(uint16_t port) {
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, port);
    return lc_is_ok(c) ? (int32_t)c.value : -1;
}

static void test_lightio_handler_fp_mode_is_its_own(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    fp_loop = lio_loop_create();
    TEST_REQUIRE_NOT_NULL(fp_loop);
    int32_t listener = next_fd();
    TEST_REQUIRE(listener >= 0);
    TEST_REQUIRE_OK(lio_tcp_serve(fp_loop, 0, fp_mode_handler));
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    TEST_REQUIRE(lc_kernel_getsockname(listener, &bound, &bound_length) == 0);
    uint16_t port = lc_network_to_host_16(bound.port);
    lc_thread server;
    TEST_REQUIRE_OK(lc_thread_create(&server, run_fp_loop, NULL));

    int32_t first = fp_connect(port);
    bool first_blocked = first >= 0 && fp_wait(&fp_blocked[0]);
    int32_t second = fp_connect(port);
    bool second_blocked = second >= 0 && fp_wait(&fp_blocked[1]);
    bool first_done = first_blocked && lc_is_ok(lc_socket_send(first, "1", 1)) &&
                      fp_wait(&fp_done[0]);
    bool second_done = second_blocked && lc_is_ok(lc_socket_send(second, "2", 1)) &&
                       fp_wait(&fp_done[1]);
    if (first >= 0) lc_socket_close(first);
    if (second >= 0) lc_socket_close(second);
    stop_and_join(fp_loop, &server);
    lio_loop_destroy(fp_loop);

    TEST_ASSERT(first_blocked);
    TEST_ASSERT(second_blocked);
    TEST_ASSERT(first_done);
    TEST_ASSERT(second_done);
    TEST_ASSERT_EQ(fp_started[0], (uint64_t)FP_UP);          /* the loop's */
    TEST_ASSERT_EQ(fp_started[1], (uint64_t)FP_UP);          /* the loop's, not the first's */
    TEST_ASSERT_EQ(fp_resumed[0], (uint64_t)FP_TOWARD_ZERO); /* its own, not the second's */
    TEST_ASSERT_EQ(fp_rounded[0][0], 2);
    TEST_ASSERT_EQ(fp_rounded[0][1], -2);
    TEST_ASSERT_EQ(fp_resumed[1], (uint64_t)FP_DOWN);        /* its own */
    TEST_ASSERT_EQ(fp_rounded[1][0], 2);
    TEST_ASSERT_EQ(fp_rounded[1][1], -3);
    TEST_ASSERT_EQ(fp_loop_after, (uint64_t)FP_UP);          /* the loop's thread's own */
}

/* ===== lightio's TLS key =====
 *
 * lightio keeps each thread's current loop under a TLS key of its own,
 * which the first create of the process makes. With every key taken
 * first, no loop can be made: lio_loop_create returns NULL, and
 * lio_loop_create_ex LC_ERR_AGAIN, every time, before either allocates or
 * opens anything. That needs no io_uring, so it runs under qemu-user too.
 * Each test runs in a child of its own, so taking every key here is safe.
 */

static void test_lightio_loop_create_with_every_key_taken(void) {
    static bool before[FD_SCAN];
    lc_tls_key key;
    int32_t taken = 0;
    while (lc_tls_key_create(&key)) taken++;
    TEST_ASSERT_EQ(taken, LC_TLS_MAX_KEYS);

    open_fds(before);
    lc_heap_stats heap_before, heap_after;
    lc_heap_get_stats(&heap_before);
    for (int round = 0; round < 2; round++) {   /* the second does not try again */
        TEST_ASSERT_NULL(lio_loop_create());
        lc_result_ptr created = lio_loop_create_ex();
        TEST_ASSERT_EQ(created.error, LC_ERR_AGAIN);
        TEST_ASSERT_NULL(created.value);
    }
    lc_heap_get_stats(&heap_after);
    TEST_ASSERT_EQ(fds_since(before).count, 0);
    TEST_ASSERT_EQ(heap_after.total_allocations, heap_before.total_allocations);
    TEST_ASSERT_EQ(heap_after.active_allocations, heap_before.active_allocations);
}

/* A loop made first takes one key, and the program gets every other: the
 * program's values stay its own, as a handler sees them and after the
 * run, which runs on this thread. */
static lc_tls_key program_keys[LC_TLS_MAX_KEYS];
static int32_t program_key_count;
static lio_loop *keys_loop;
static uint16_t keys_port;
static _Atomic(int32_t) keys_seen_by_handler;   /* 1 kept, -1 not */
static _Atomic(int32_t) keys_echoed;            /* 1 echoed, -1 not */

static bool program_keys_kept(void) {
    for (int32_t i = 0; i < program_key_count; i++)
        if (lc_tls_get(program_keys[i]) != &program_keys[i]) return false;
    return true;
}

static void key_checking_echo(lio_stream *stream) {
    atomic_store(&keys_seen_by_handler, program_keys_kept() ? 1 : -1);
    echo_handler(stream);
}

static int32_t keys_client(void *arg) {
    (void)arg;
    atomic_store(&keys_echoed, echo_once(keys_port, "keys", 4) ? 1 : -1);
    lio_loop_stop(keys_loop);
    return 0;
}

static void test_lightio_key_is_not_the_programs(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    keys_loop = lio_loop_create();
    TEST_REQUIRE_NOT_NULL(keys_loop);
    lc_tls_key key;
    while (program_key_count < LC_TLS_MAX_KEYS && lc_tls_key_create(&key)) {
        program_keys[program_key_count] = key;
        lc_tls_set(key, &program_keys[program_key_count]);
        program_key_count++;
    }
    TEST_ASSERT_EQ(program_key_count, LC_TLS_MAX_KEYS - 1);   /* lightio took one */

    int32_t listener = next_fd();
    TEST_REQUIRE(listener >= 0);
    TEST_REQUIRE_OK(lio_tcp_serve(keys_loop, 0, key_checking_echo));
    lc_socket_address bound;
    uint32_t bound_length = sizeof bound;
    TEST_REQUIRE(lc_kernel_getsockname(listener, &bound, &bound_length) == 0);
    keys_port = lc_network_to_host_16(bound.port);

    lc_thread client;
    TEST_REQUIRE_OK(lc_thread_create(&client, keys_client, NULL));
    lio_loop_run(keys_loop);   /* until the client's stop */
    lc_thread_join(&client);

    TEST_ASSERT_EQ(atomic_load(&keys_echoed), 1);
    TEST_ASSERT_EQ(atomic_load(&keys_seen_by_handler), 1);
    TEST_ASSERT(program_keys_kept());
    TEST_ASSERT_EQ(lio_loop_error(keys_loop), 0);
    lio_loop_destroy(keys_loop);
}

/* ===== A loop where io_uring_setup fails =====
 *
 * Moved here from tests/test_probe.c, which checks lc_async_ring_create
 * there. io_uring_setup fails with ENOSYS where the kernel lacks io_uring
 * or a filter takes it away, and with EPERM where kernel.io_uring_disabled
 * forbids it, which a filter stands in for here: lio_loop_create returns
 * NULL, and lio_loop_create_ex that errno, as lc_async_ring_create gives
 * it. The filter stays for the life of the process, so each runs in a
 * child; qemu-user runs no guest's filter, so there the test skips.
 */

static int32_t refused_setup_error;

static int32_t loop_without_io_uring(void) {
    static uf_bpf_insn filter[6];
    static uf_bpf_program program = { 6, filter };
    uf_bpf_insn f[6] = {
        { UF_BPF_LD_W_ABS, 0, 0, 4 },                                /* arch */
        { UF_BPF_JEQ_K, 0, 3, UF_AUDIT_ARCH },
        { UF_BPF_LD_W_ABS, 0, 0, 0 },                                /* nr */
        { UF_BPF_JEQ_K, 0, 1, (uint32_t)SYS_io_uring_setup },
        { UF_BPF_RET_K, 0, 0, UF_SECCOMP_RET_ERRNO | (uint32_t)refused_setup_error },
        { UF_BPF_RET_K, 0, 0, UF_SECCOMP_RET_ALLOW },
    };
    for (int i = 0; i < 6; i++) filter[i] = f[i];
    (void)lc_kernel_prctl(UF_PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    if (lc_kernel_seccomp(UF_SECCOMP_SET_MODE_FILTER, 0, &program) != 0) return 10;
    if (lio_loop_create() != NULL) return 11;
    lc_result_ptr loop = lio_loop_create_ex();
    if (loop.error != refused_setup_error || loop.value != NULL) return 12;
    return 0;
}

static void test_lightio_loop_create_without_io_uring(void) {
    if (in_child(uf_install_allow_all, 3) != 0)
        TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    static const int32_t errors[2] = { LC_ERR_NOSYS, LC_ERR_PERM };
    for (size_t i = 0; i < 2; i++) {
        refused_setup_error = errors[i];
        TEST_ASSERT_EQ(in_child(loop_without_io_uring, 5), 0);   /* 11 or 12 name the check */
    }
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
    TEST_RUN(test_lightio_loop_fds);
    TEST_RUN(test_lightio_closed_eventfd_stops_the_loop);
    TEST_RUN(test_lightio_listener_error_kept_until_relisten);
    TEST_RUN(test_lightio_accepts_again_after_a_stop);
    TEST_RUN(test_lightio_port_binds_again_after_the_loop);
    TEST_RUN(test_lightio_one_listener_a_loop);
    TEST_RUN(test_lightio_handler_fp_mode_is_its_own);
    TEST_RUN(test_lightio_loop_create_with_every_key_taken);
    TEST_RUN(test_lightio_key_is_not_the_programs);
    TEST_RUN(test_lightio_loop_create_without_io_uring);

    return test_main();
}
