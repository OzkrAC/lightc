/*
 * RT-exit-cross-thread — an lc_exit on another thread does not cut short
 * the exit handlers that one thread is running.
 *
 * lc_exit let the first caller run the handlers, and made any later call
 * exit_group at once, to keep the chain from running twice. So when a
 * second thread called lc_exit while the first ran the handlers, as a
 * worker that sees the shutdown and takes its own error path does, the
 * process ended with the second thread's code in the middle of the chain:
 * a handler that flushed or removed a file was cut off, and the rest never
 * ran. Now the thread that begins the exit owns it, and any other that
 * calls lc_exit blocks every signal and ends itself alone: the owner runs
 * the whole chain and ends the process with its own code.
 *
 * Each test forks a child per trial, for TRIALS trials, and stops at the
 * first that shows the defect. The handlers record what they did in a page
 * that the child shares with the test.
 *
 * test_exit_on_another_thread_lets_the_chain_finish: the main thread calls
 * lc_exit(OWNER_CODE). Its first handler wakes a worker, which calls
 * lc_exit(WORKER_CODE), and its second waits until the worker is about to,
 * then SLOW_MS more, and marks that it finished. The child must exit with
 * OWNER_CODE, the second handler finished, and the worker never past its
 * lc_exit.
 *
 * test_threads_exiting_at_once_run_the_chain_once: the main thread and a
 * worker call lc_exit, with OWNER_CODE and WORKER_CODE, from a common
 * start, and the first handler to run takes SLOW_MS. Each of the HANDLERS
 * handlers must run once, all on one thread, and the child must exit with
 * that thread's code.
 */

#include "test.h"
#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define TRIALS          5
#define SLOW_MS         20
#define WAIT_MS         2000    /* the longest wait of a child for its other thread */
#define REAP_MS         5000    /* a child still running then is killed */
#define OWNER_CODE      3
#define WORKER_CODE     5
#define CHILD_NO_THREAD 99
#define HANDLERS        4

typedef struct {
    _Atomic(int32_t) chain_started;     /* the first handler ran */
    _Atomic(int32_t) worker_exiting;    /* the worker is about to call lc_exit */
    _Atomic(int32_t) worker_returned;   /* its lc_exit returned, as it must not */
    _Atomic(int32_t) chain_finished;    /* the last handler finished */
    _Atomic(int32_t) main_tid;
    _Atomic(int32_t) worker_tid;
    _Atomic(int32_t) ran[HANDLERS];
    _Atomic(int32_t) ran_on[HANDLERS];  /* the thread each ran on */
} shared_record;

static shared_record *record;

static void clear_record(void) {
    atomic_store(&record->chain_started, 0);
    atomic_store(&record->worker_exiting, 0);
    atomic_store(&record->worker_returned, 0);
    atomic_store(&record->chain_finished, 0);
    atomic_store(&record->main_tid, 0);
    atomic_store(&record->worker_tid, 0);
    for (int i = 0; i < HANDLERS; i++) {
        atomic_store(&record->ran[i], 0);
        atomic_store(&record->ran_on[i], 0);
    }
}

static void map_record(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shared_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    record = page == MAP_FAILED ? NULL : page;
}

/* Wait, for at most WAIT_MS, until *flag is set. */
static bool wait_for(_Atomic(int32_t) *flag) {
    int64_t start = lc_time_start_timer();
    while (!atomic_load(flag)) {
        if (lc_time_elapsed_milliseconds(start) >= WAIT_MS) return false;
        lc_time_sleep_microseconds(100);
    }
    return true;
}

/* Wait for the child pid, for at most REAP_MS, and kill it then. Its wait
 * status, or -1 when it had to be killed. */
static int32_t reap(int32_t pid) {
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= REAP_MS) {
            (void)lc_kernel_send_signal(pid, SIGKILL);
            (void)lc_kernel_wait_for_child(pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(100);
    }
}

static void print_status(int32_t status) {
    if (status == -1) {
        _test_print_text("still running after 5 s, so killed");
    } else if ((status & 0x7f) != 0) {
        _test_print_text("killed by signal ");
        lc_print_signed(TEST_FD, status & 0x7f);
    } else {
        _test_print_text("exited with status ");
        lc_print_signed(TEST_FD, (status >> 8) & 0xff);
    }
}

static void print_trials(int32_t trials, int32_t failed) {
    _test_print_text("  ");
    lc_print_signed(TEST_FD, trials);
    _test_print_text(" trials, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" showing the defect\n");
}

/* ===== lc_exit on another thread while the handlers run ===== */

/* Runs first: wake the worker. */
static void wake_worker(void) {
    atomic_store(&record->chain_started, 1);
}

/* Runs second: what the worker's lc_exit would cut off. */
static void slow_flush(void) {
    (void)wait_for(&record->worker_exiting);
    lc_time_sleep_milliseconds(SLOW_MS);
    atomic_store(&record->chain_finished, 1);
}

static int32_t exit_when_the_chain_starts(void *arg) {
    (void)arg;
    if (wait_for(&record->chain_started)) {
        atomic_store(&record->worker_exiting, 1);
        lc_exit(WORKER_CODE);
    }
    atomic_store(&record->worker_returned, 1);
    return 0;
}

static void exit_beside_an_exiting_worker(void) {
    (void)lc_atexit(slow_flush);    /* runs second */
    (void)lc_atexit(wake_worker);   /* runs first */
    lc_thread worker;
    if (lc_thread_create(&worker, exit_when_the_chain_starts, NULL).error)
        lc_kernel_exit(CHILD_NO_THREAD);
    lc_exit(OWNER_CODE);
}

static void test_exit_on_another_thread_lets_the_chain_finish(void) {
    map_record();
    TEST_REQUIRE(record != NULL);
    int32_t trials = 0, failed = 0;
    while (trials < TRIALS && failed == 0) {
        clear_record();
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) exit_beside_an_exiting_worker();
        int32_t status = reap((int32_t)pid);
        TEST_REQUIRE(status != (CHILD_NO_THREAD << 8));
        trials++;
        bool right = status == (OWNER_CODE << 8) && atomic_load(&record->chain_finished) &&
                     atomic_load(&record->worker_exiting) && !atomic_load(&record->worker_returned);
        if (!right) {
            failed++;
            _test_print_text("  the child ");
            print_status(status);
            _test_print_text(atomic_load(&record->chain_finished)
                                 ? ", with its handlers finished"
                                 : ", with its second handler cut off");
            if (!atomic_load(&record->worker_exiting))
                _test_print_text(", and its worker never called lc_exit");
            if (atomic_load(&record->worker_returned))
                _test_print_text(", and its worker came back from lc_exit");
            lc_print_newline(TEST_FD);
        }
    }
    print_trials(trials, failed);
    TEST_ASSERT_EQ(failed, 0);
}

/* ===== Two threads call lc_exit at once ===== */

static _Atomic(int32_t) go;     /* set in the child only */

static void note_run(int i) {
    if (atomic_fetch_add(&record->ran[i], 1) == 0)
        atomic_store(&record->ran_on[i], lc_kernel_get_thread_id());
}

/* The handlers run from the last registered, HANDLERS - 1, to 0. */
static void handler_0(void) { note_run(0); }
static void handler_1(void) { note_run(1); }
static void handler_2(void) { note_run(2); }
static void handler_3(void) { note_run(3); lc_time_sleep_milliseconds(SLOW_MS); }

static int32_t exit_at_go(void *arg) {
    (void)arg;
    atomic_store(&record->worker_tid, lc_kernel_get_thread_id());
    while (!atomic_load_explicit(&go, memory_order_acquire)) {}
    lc_exit(WORKER_CODE);
}

static void exit_beside_a_worker_at_once(void) {
    lc_atexit_func handler[HANDLERS] = { handler_0, handler_1, handler_2, handler_3 };
    for (int i = 0; i < HANDLERS; i++)
        (void)lc_atexit(handler[i]);
    atomic_store(&record->main_tid, lc_kernel_get_thread_id());
    lc_thread worker;
    if (lc_thread_create(&worker, exit_at_go, NULL).error)
        lc_kernel_exit(CHILD_NO_THREAD);
    if (!wait_for(&record->worker_tid))
        lc_kernel_exit(CHILD_NO_THREAD);
    atomic_store_explicit(&go, 1, memory_order_release);
    lc_exit(OWNER_CODE);
}

static void test_threads_exiting_at_once_run_the_chain_once(void) {
    map_record();
    TEST_REQUIRE(record != NULL);
    int32_t trials = 0, failed = 0;
    while (trials < TRIALS && failed == 0) {
        clear_record();
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) exit_beside_a_worker_at_once();
        int32_t status = reap((int32_t)pid);
        TEST_REQUIRE(status != (CHILD_NO_THREAD << 8));
        trials++;

        int32_t owner = atomic_load(&record->ran_on[HANDLERS - 1]);
        bool right = owner != 0;
        for (int i = 0; i < HANDLERS; i++)
            if (atomic_load(&record->ran[i]) != 1 || atomic_load(&record->ran_on[i]) != owner)
                right = false;
        int32_t code = owner == atomic_load(&record->main_tid) ? OWNER_CODE : WORKER_CODE;
        if (status != (code << 8)) right = false;
        if (!right) {
            failed++;
            _test_print_text("  the child ");
            print_status(status);
            _test_print_text("; runs of handlers 3 to 0:");
            for (int i = HANDLERS - 1; i >= 0; i--) {
                _test_print_text(" ");
                lc_print_signed(TEST_FD, atomic_load(&record->ran[i]));
            }
            _test_print_text(owner == atomic_load(&record->main_tid) ? ", the first on the main thread"
                             : owner != 0 ? ", the first on the worker" : "");
            lc_print_newline(TEST_FD);
        }
    }
    print_trials(trials, failed);
    TEST_ASSERT_EQ(failed, 0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_exit_on_another_thread_lets_the_chain_finish);
    TEST_RUN(test_threads_exiting_at_once_run_the_chain_once);
    return test_main();
}
