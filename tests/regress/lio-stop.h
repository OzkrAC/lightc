/*
 * lio-stop.h — the cases of regress/lio-1 and regress/lio-5: an idle lightio
 * loop, stopped in one way or another, must return soon after the stop.
 *
 * stop_case(mode, source, place) runs one case in a child under a watchdog
 * and checks, from the parent, what the child saw:
 *
 *   mode    STOP_SINGLE runs lio_loop_run, and STOP_THREADED
 *           lio_loop_run_threaded(loop, STOP_WORKERS), each on a thread of
 *           its own, the runner.
 *   source  who stops the loop, and when: stop_source below.
 *   place   STOP_ON_PORT_0 listens on port 0, in this network namespace, so
 *           the kernel picks a port the loop does not know.
 *           STOP_IN_A_NETNS listens on a fixed port, STOP_NETNS_PORT and
 *           up, in a network namespace of the child's own, made by
 *           unshare(CLONE_NEWUSER | CLONE_NEWNET) as an unprivileged user
 *           can, as `unshare -rn` does, where the loopback is down. A test
 *           of one skips, saying why, where no such namespace can be made
 *           (stop_netns_why). Each try takes the next port, which it had
 *           to while a worker's accept, left in flight as its ring was
 *           destroyed, kept the closed listener's port until the kernel
 *           had cancelled it; the loop's teardown now cancels and reaps
 *           it first, and test_lightio checks that a port binds again at
 *           once.
 *
 * In both places the wake-up lio_loop_run_threaded used to make, a connect
 * to 127.0.0.1 at the port it was given, fails, and the child checks that
 * it does. The loop has a listener and no connection, so it is idle: with
 * nothing to complete, it waits until something wakes it.
 *
 * Each run must return within STOP_BOUND_NS of its stop, timed on the
 * monotonic clock from just before the stop to just after the run returns,
 * or, for a stop made before the run, from just before the run starts; and
 * it must have returned because of the stop: with lio_loop_error 0, for
 * lio_loop_run_threaded with a result of the STOP_WORKERS workers that
 * started, and, for a stop after the start, not before the stop. That time
 * is the stop's own, which only a stall of the machine stretches, so a run
 * that returned but late runs again, up to STOP_TRIES times. A run that
 * never returns is ended by the watchdog's SIGALRM, which fails the case.
 *
 * A program that includes this calls stop_init after test_init, which
 * probes for io_uring and for network namespaces, and begins each test with
 * STOP_REQUIRE(place): lightio needs io_uring, which qemu-user lacks, and
 * without it each test skips.
 */

#ifndef LIGHTC_TESTS_REGRESS_LIO_STOP_H
#define LIGHTC_TESTS_REGRESS_LIO_STOP_H

#include "test.h"
#include <lightio/lightio.h>
#include <lightc/async.h>
#include <lightc/format.h>
#include <lightc/signal.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define STOP_WORKERS      2
#define STOP_BOUND_NS     100000000   /* 100 ms */
#define STOP_TRIES        3
#define STOP_IDLE_MS      50          /* before a stop of an idle loop */
#define STOP_TRIALS       20          /* of STOP_AT_START */
#define STOP_WATCHDOG_S   3
#define STOP_NETNS_PORT   19960
#define STOP_ITIMER_REAL  0

typedef enum { STOP_SINGLE, STOP_THREADED } stop_mode;

typedef enum { STOP_ON_PORT_0, STOP_IN_A_NETNS } stop_place;

typedef enum {
    /* The idle loop, STOP_IDLE_MS after its start: */
    STOP_FROM_A_THREAD,         /* the main thread calls lio_loop_stop */
    STOP_IN_A_HANDLER_ON_RUNNER,/* a SIGUSR1 handler calls it, on the runner */
    STOP_IN_A_HANDLER_ELSEWHERE,/* the handler runs on the main thread */
    /* Before the run: */
    STOP_BEFORE_RUN,            /* lio_loop_stop, then the run */
    STOP_IN_A_HANDLER_BEFORE,   /* the handler, on the main thread, then the run */
    /* The main thread stops it right after it starts the runner, without
     * waiting, in each of STOP_TRIALS trials: */
    STOP_AT_START,
    /* STOP_BEFORE_RUN, then a second run on the same loop, which must wait
     * for a stop of its own, STOP_FROM_A_THREAD: the kept stop is used once */
    STOP_KEPT_ONCE,
} stop_source;

/* What the child saw, in a page it shares with the parent. */
typedef struct {
    int32_t step;            /* the step of the child's setup that failed, or 0 */
    int32_t error;           /* that step's errno */
    int32_t trials;          /* the runs checked */
    int32_t on_time;         /* of them, those that returned within the bound */
    int32_t tries;           /* the runs made, with the late ones' tries again */
    int64_t slowest_ns;      /* of each run's quickest try, the slowest */
    int32_t returned_early;  /* runs that returned before their stop */
    int32_t loop_error;      /* a lio_loop_error but 0, or 0 */
    int32_t run_error;       /* a lio_loop_run_threaded .error but 0, or 0 */
    int32_t wrong_count;     /* lio_loop_run_threaded results not STOP_WORKERS */
    int64_t last_count;      /* the last such result */
    int32_t wrong_thread;    /* handlers that ran on another thread than meant */
    int32_t old_wake_works;  /* connects to 127.0.0.1 at the loop's port that worked */
    int32_t old_wake_error;  /* why the last one failed */
} stop_outcome;

/* The setup steps whose failure the child reports */
enum {
    STOP_STEP_UNSHARE = 10,
    STOP_STEP_CREATE,
    STOP_STEP_SERVE,
    STOP_STEP_THREAD,
    STOP_STEP_HANDLER,
};

static bool stop_have_io_uring;
static stop_outcome *stop_shared;
static const char *stop_netns_why;   /* NULL where a namespace can be made */

/* The case the child runs, set before the fork */
static stop_mode   stop_the_mode;
static stop_source stop_the_source;
static stop_place  stop_the_place;

/* The child's loop, and what its runner and its handler saw */
static lio_loop *stop_loop;
static lc_result stop_run_result;
static _Atomic(int32_t) stop_returned;
static _Atomic(int64_t) stop_run_start_ns;
static _Atomic(int64_t) stop_run_return_ns;
static _Atomic(int32_t) stop_handler_tid;

static void stop_say(const char *text) {
    lc_print_string(TEST_FD, text, lc_string_length(text));
}

static void stop_serve_nothing(lio_stream *stream) {
    (void)stream;
}

/* The handler: gettid and lio_loop_stop are async-signal-safe. */
static void stop_in_handler(int signo) {
    (void)signo;
    atomic_store(&stop_handler_tid, lc_kernel_get_thread_id());
    lio_loop_stop(stop_loop);
}

static int32_t stop_runner(void *arg) {
    (void)arg;
    atomic_store(&stop_run_start_ns, lc_time_now_monotonic());
    if (stop_the_mode == STOP_SINGLE) lio_loop_run(stop_loop);
    else stop_run_result = lio_loop_run_threaded(stop_loop, STOP_WORKERS);
    atomic_store(&stop_run_return_ns, lc_time_now_monotonic());
    atomic_store(&stop_returned, 1);
    return 0;
}

/* Starts the runner on stop_loop. Its tid, or 0 when it cannot start. */
static int32_t stop_start_runner(lc_thread *runner) {
    atomic_store(&stop_returned, 0);
    atomic_store(&stop_handler_tid, 0);
    stop_run_result = lc_ok(0);
    lc_result started = lc_thread_create(runner, stop_runner, NULL);
    return lc_is_ok(started) ? (int32_t)started.value : 0;
}

/* Checks what the run that the runner just finished said of its return. */
static void stop_check_return(void) {
    int32_t loop_error = lio_loop_error(stop_loop);
    if (loop_error != 0) stop_shared->loop_error = loop_error;
    if (stop_the_mode == STOP_THREADED) {
        if (stop_run_result.error != 0) stop_shared->run_error = stop_run_result.error;
        if (stop_run_result.value != STOP_WORKERS) {
            stop_shared->wrong_count++;
            stop_shared->last_count = stop_run_result.value;
        }
    }
}

/* A run of the idle loop, on the runner: stopped as source says once the
 * loop has had STOP_IDLE_MS to start waiting, or at once for STOP_AT_START.
 * The time from the stop to the return, or -1 for a step that failed. */
static int64_t stop_idle_run(stop_source source, int32_t main_tid) {
    lc_thread runner;
    int32_t runner_tid = stop_start_runner(&runner);
    if (runner_tid == 0) return -1;
    if (source != STOP_AT_START) {
        lc_time_sleep_milliseconds(STOP_IDLE_MS);
        if (atomic_load(&stop_returned)) stop_shared->returned_early++;
    }
    int64_t stop_ns = lc_time_now_monotonic();
    int32_t handler_tid = 0;
    switch (source) {
    case STOP_IN_A_HANDLER_ON_RUNNER:
        (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), runner_tid, LC_SIGUSR1);
        handler_tid = runner_tid;
        break;
    case STOP_IN_A_HANDLER_ELSEWHERE:
        (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), main_tid, LC_SIGUSR1);
        handler_tid = main_tid;
        break;
    default:
        lio_loop_stop(stop_loop);
        break;
    }
    lc_thread_join(&runner);   /* with the defect, for ever: the watchdog ends it */
    if (handler_tid != 0 && atomic_load(&stop_handler_tid) != handler_tid) stop_shared->wrong_thread++;
    stop_check_return();
    return atomic_load(&stop_run_return_ns) - stop_ns;
}

/* A run on the runner of a loop stopped before it. The time from the run's
 * start to its return, or -1 for a step that failed. */
static int64_t stop_run_after_stop(void) {
    lc_thread runner;
    if (stop_start_runner(&runner) == 0) return -1;
    lc_thread_join(&runner);
    stop_check_return();
    return atomic_load(&stop_run_return_ns) - atomic_load(&stop_run_start_ns);
}

/* One try of the case, on a loop of its own: the time the slowest of its
 * runs took to return, or -1 with the failed step in stop_shared. */
static int64_t stop_try(int32_t main_tid) {
    lc_result_ptr made = lio_loop_create_ex();
    if (lc_ptr_is_err(made)) {
        stop_shared->step = STOP_STEP_CREATE;
        stop_shared->error = made.error;
        return -1;
    }
    stop_loop = made.value;
    uint16_t port = 0;
    if (stop_the_place == STOP_IN_A_NETNS) port = (uint16_t)(STOP_NETNS_PORT + stop_shared->tries);
    lc_result served = lio_tcp_serve(stop_loop, port, stop_serve_nothing);
    if (lc_is_err(served)) {
        stop_shared->step = STOP_STEP_SERVE;
        stop_shared->error = served.error;
        return -1;
    }

    /* The old wake-up, which must fail here */
    lc_result old_wake = lc_socket_connect_to(127, 0, 0, 1, port);
    if (lc_is_ok(old_wake)) {
        stop_shared->old_wake_works++;
        lc_socket_close((int32_t)old_wake.value);
    } else {
        stop_shared->old_wake_error = old_wake.error;
    }

    int64_t took = -1;
    switch (stop_the_source) {
    case STOP_BEFORE_RUN:
        lio_loop_stop(stop_loop);
        took = stop_run_after_stop();
        break;
    case STOP_IN_A_HANDLER_BEFORE:
        atomic_store(&stop_handler_tid, 0);
        (void)lc_kernel_send_thread_signal(lc_kernel_get_process_id(), main_tid, LC_SIGUSR1);
        if (atomic_load(&stop_handler_tid) != main_tid) stop_shared->wrong_thread++;
        took = stop_run_after_stop();
        break;
    case STOP_KEPT_ONCE: {
        lio_loop_stop(stop_loop);
        int64_t first = stop_run_after_stop();
        int64_t second = first < 0 ? -1 : stop_idle_run(STOP_FROM_A_THREAD, main_tid);
        took = second < 0 ? -1 : (first > second ? first : second);
        break;
    }
    default:
        took = stop_idle_run(stop_the_source, main_tid);
        break;
    }
    if (took < 0 && stop_shared->step == 0) stop_shared->step = STOP_STEP_THREAD;
    lio_loop_destroy(stop_loop);
    stop_loop = NULL;
    return took;
}

/* The child: each run, tried again while it returned but late. */
static int32_t stop_child(void) {
    if (stop_the_place == STOP_IN_A_NETNS) {
        lc_sysret u = lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWNET);
        if (u < 0) {
            stop_shared->step = STOP_STEP_UNSHARE;
            stop_shared->error = (int32_t)-u;
            return STOP_STEP_UNSHARE;
        }
    }
    if (lc_is_err(lc_signal_handle(LC_SIGUSR1, stop_in_handler))) {
        stop_shared->step = STOP_STEP_HANDLER;
        return STOP_STEP_HANDLER;
    }
    int32_t main_tid = lc_kernel_get_thread_id();
    int32_t trials = stop_the_source == STOP_AT_START ? STOP_TRIALS : 1;
    for (int32_t trial = 0; trial < trials; trial++) {
        int64_t quickest = -1;
        for (int32_t attempt = 0; attempt < STOP_TRIES; attempt++) {
            int64_t took = stop_try(main_tid);
            if (took < 0) return stop_shared->step;
            stop_shared->tries++;
            if (quickest < 0 || took < quickest) quickest = took;
            if (took < STOP_BOUND_NS) break;
        }
        stop_shared->trials++;
        if (quickest < STOP_BOUND_NS) stop_shared->on_time++;
        if (quickest > stop_shared->slowest_ns) stop_shared->slowest_ns = quickest;
    }
    return 0;
}

static const char *stop_mode_name(stop_mode mode) {
    return mode == STOP_SINGLE ? "lio_loop_run" : "lio_loop_run_threaded";
}

static const char *stop_source_name(stop_source source) {
    switch (source) {
    case STOP_FROM_A_THREAD:          return "stopped by another thread";
    case STOP_IN_A_HANDLER_ON_RUNNER: return "stopped by a handler on its thread";
    case STOP_IN_A_HANDLER_ELSEWHERE: return "stopped by a handler on another thread";
    case STOP_BEFORE_RUN:             return "stopped before the run";
    case STOP_IN_A_HANDLER_BEFORE:    return "stopped by a handler before the run";
    case STOP_AT_START:               return "stopped as its thread starts";
    case STOP_KEPT_ONCE:              return "stopped before the run, then run again";
    }
    return "?";
}

static void stop_say_case(int32_t status) {
    stop_say("  ");
    stop_say(stop_mode_name(stop_the_mode));
    stop_say(", ");
    stop_say(stop_source_name(stop_the_source));
    stop_say(stop_the_place == STOP_ON_PORT_0 ? ", on port 0: " : ", in a network namespace: ");
    if ((status & 0x7f) != 0) {
        stop_say("no result, the child died of signal ");
        lc_print_signed(TEST_FD, status & 0x7f);
        if ((status & 0x7f) == LC_SIGALRM) stop_say(", the watchdog's: a run never returned");
    } else if (stop_shared->step != 0) {
        stop_say("setup step ");
        lc_print_signed(TEST_FD, stop_shared->step);
        stop_say(" failed: ");
        stop_say(lc_error_name(stop_shared->error));
    } else {
        lc_print_signed(TEST_FD, stop_shared->on_time);
        stop_say(" of ");
        lc_print_signed(TEST_FD, stop_shared->trials);
        stop_say(" returned within 100 ms, the slowest after ");
        lc_print_signed(TEST_FD, stop_shared->slowest_ns / 1000);
        stop_say(" us, in ");
        lc_print_signed(TEST_FD, stop_shared->tries);
        stop_say(stop_shared->tries == 1 ? " try" : " tries");
    }
    lc_print_newline(TEST_FD);
}

/* Runs the case in a child, and checks it. */
static void stop_case(stop_mode mode, stop_source source, stop_place place) {
    stop_the_mode = mode;
    stop_the_source = source;
    stop_the_place = place;
    lc_bytes_fill(stop_shared, 0, sizeof *stop_shared);
    int64_t seconds = source == STOP_AT_START ? 2 * STOP_WATCHDOG_S : STOP_WATCHDOG_S;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, seconds, 0 };   /* struct itimerval: once */
        (void)lc_syscall3(SYS_setitimer, STOP_ITIMER_REAL, (int64_t)watchdog, 0);
        lc_kernel_exit(stop_child());
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    stop_say_case(status);

    TEST_ASSERT_EQ(status & 0x7f, 0);          /* 14, SIGALRM: a run never returned */
    TEST_ASSERT_EQ((status >> 8) & 0xff, 0);   /* a step of the setup failed: */
    TEST_ASSERT_EQ(stop_shared->step, 0);      /* this one */
    if (status != 0 || stop_shared->step != 0) return;
    int32_t trials = source == STOP_AT_START ? STOP_TRIALS : 1;
    TEST_ASSERT_EQ(stop_shared->trials, trials);
    TEST_ASSERT_EQ(stop_shared->on_time, trials);
    TEST_ASSERT_EQ(stop_shared->returned_early, 0);
    TEST_ASSERT_EQ(stop_shared->loop_error, 0);
    TEST_ASSERT_EQ(stop_shared->run_error, 0);
    TEST_ASSERT_EQ(stop_shared->wrong_count, 0);
    if (stop_shared->wrong_count != 0) TEST_ASSERT_EQ(stop_shared->last_count, (int64_t)STOP_WORKERS);
    TEST_ASSERT_EQ(stop_shared->wrong_thread, 0);
    TEST_ASSERT_EQ(stop_shared->old_wake_works, 0);   /* the case would not show the defect */
}

/* Whether a network namespace can be made: in a child, as unshare with
 * CLONE_NEWUSER needs a process of one thread. */
static void stop_probe_netns(void) {
    static char why[96];
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_sysret u = lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWNET);
        lc_kernel_exit(u < 0 ? (int32_t)-u : 0);
    }
    int32_t status = -1;
    if (pid > 0) (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    if (status == 0) return;
    lc_format f = lc_format_start(why, sizeof why);
    lc_format_add_text(&f, "unshare(CLONE_NEWUSER | CLONE_NEWNET) fails here: ");
    lc_format_add_text(&f, pid > 0 && (status & 0x7f) == 0 ? lc_error_name((status >> 8) & 0xff) : "no child");
    lc_format_finish(&f);
    stop_netns_why = why;
}

#define STOP_NO_IO_URING "io_uring not available"

/* Skips the test without io_uring, or in a namespace that cannot be made. */
#define STOP_REQUIRE(place)                                                  \
    do {                                                                     \
        if (!stop_have_io_uring) TEST_SKIP(STOP_NO_IO_URING);                \
        if ((place) == STOP_IN_A_NETNS && stop_netns_why) TEST_SKIP(stop_netns_why); \
    } while (0)

/* Probes for io_uring and namespaces, and maps the shared page. False when
 * it cannot be mapped. */
static bool stop_init(void) {
    lc_result_ptr ring = lc_async_ring_create(4);
    stop_have_io_uring = lc_ptr_is_ok(ring);
    if (stop_have_io_uring) lc_async_ring_destroy(ring.value);
    stop_shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (stop_shared == MAP_FAILED) return false;
    if (stop_have_io_uring) stop_probe_netns();
    return true;
}

#endif /* LIGHTC_TESTS_REGRESS_LIO_STOP_H */
