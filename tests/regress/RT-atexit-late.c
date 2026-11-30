/*
 * RT-atexit-late — a handler registered once lc_exit has begun runs, or
 * its registration fails.
 *
 * lc_exit read the handler count once, as it began, and ran the slots below
 * it. An lc_atexit made after that, by a handler or by another thread,
 * returned success and took the next slot, which nothing ran: the cleanup
 * it registered was silently lost. Now lc_exit pops handlers until none is
 * left, so one that a handler registers runs next, before the handlers
 * registered before it. One that another thread registers once the exit
 * has begun is refused with LC_ERR_BUSY, as popping beside a registration
 * on another thread could run a handler twice or lose one.
 *
 * Each test forks a child that registers its handlers and calls lc_exit(0),
 * and the handlers record what ran in a page that the child shares with
 * the test.
 *
 * test_handler_registered_in_a_handler_runs_next: the child registers
 * `first`, then `second`, which registers `late`. They must run in the
 * order second, late, first, and lc_atexit must have returned success for
 * late.
 *
 * test_registration_from_another_thread_during_exit_is_refused: a handler
 * wakes a worker, which calls lc_atexit, and waits for its result. The
 * worker must get LC_ERR_BUSY, and its handler must not run.
 */

#include "test.h"
#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define WAIT_MS         2000    /* the longest wait of a child for its other thread */
#define REAP_MS         5000    /* a child still running then is killed */
#define CHILD_NO_THREAD 99
#define MAX_RUNS        8
#define NO_RESULT       (-1)

enum { FIRST = 1, SECOND, LATE, WORKERS };

typedef struct {
    _Atomic(int32_t) runs;              /* how many handlers ran */
    _Atomic(int32_t) order[MAX_RUNS];   /* which, in the order they ran */
    _Atomic(int32_t) late_error;        /* what lc_atexit returned for the late one */
    _Atomic(int32_t) exiting;           /* the chain is running */
} shared_record;

static shared_record *record;

static void map_record(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shared_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    record = page == MAP_FAILED ? NULL : page;
    if (record == NULL) return;
    atomic_store(&record->late_error, NO_RESULT);
}

static void note_run(int32_t which) {
    int32_t n = atomic_fetch_add(&record->runs, 1);
    if (n < MAX_RUNS) atomic_store(&record->order[n], which);
}

/* Wait, for at most WAIT_MS, until *word is no longer `value`. */
static void wait_while(_Atomic(int32_t) *word, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load(word) == value && lc_time_elapsed_milliseconds(start) < WAIT_MS)
        lc_time_sleep_microseconds(100);
}

/* Fork a child that runs body, which ends it, and wait for it for at most
 * REAP_MS. Its wait status, or -1 when it had to be killed. */
static int32_t run_child(void (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid < 0) return -2;
    if (pid == 0) body();
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= REAP_MS) {
            (void)lc_kernel_send_signal((int32_t)pid, SIGKILL);
            (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(100);
    }
}

static void print_order(void) {
    _test_print_text("  handlers ran:");
    int32_t runs = atomic_load(&record->runs);
    for (int32_t i = 0; i < runs && i < MAX_RUNS; i++) {
        static const char *const names[] = { "?", "first", "second", "late", "the worker's" };
        int32_t which = atomic_load(&record->order[i]);
        _test_print_text(" ");
        _test_print_text(names[which >= FIRST && which <= WORKERS ? which : 0]);
    }
    lc_print_newline(TEST_FD);
}

/* ===== A handler registers another ===== */

static void late(void)  { note_run(LATE); }
static void first(void) { note_run(FIRST); }

static void second(void) {
    note_run(SECOND);
    atomic_store(&record->late_error, lc_atexit(late).error);
}

static void register_in_a_handler(void) {
    (void)lc_atexit(first);
    (void)lc_atexit(second);
    lc_exit(0);
}

static void test_handler_registered_in_a_handler_runs_next(void) {
    map_record();
    TEST_REQUIRE(record != NULL);
    int32_t status = run_child(register_in_a_handler);
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT_EQ(atomic_load(&record->late_error), 0);
    TEST_ASSERT_EQ(atomic_load(&record->runs), 3);
    TEST_ASSERT_EQ(atomic_load(&record->order[0]), SECOND);
    TEST_ASSERT_EQ(atomic_load(&record->order[1]), LATE);
    TEST_ASSERT_EQ(atomic_load(&record->order[2]), FIRST);
    if (atomic_load(&record->runs) != 3 || atomic_load(&record->order[1]) != LATE) print_order();
}

/* ===== Another thread registers during the exit ===== */

static void workers_handler(void) { note_run(WORKERS); }

static int32_t register_during_exit(void *arg) {
    (void)arg;
    wait_while(&record->exiting, 0);
    atomic_store(&record->late_error, lc_atexit(workers_handler).error);
    return 0;
}

/* The owner's handler: let the worker register while the chain runs. */
static void let_the_worker_register(void) {
    note_run(FIRST);
    atomic_store(&record->exiting, 1);
    wait_while(&record->late_error, NO_RESULT);
}

static void exit_beside_a_registering_worker(void) {
    (void)lc_atexit(let_the_worker_register);
    lc_thread worker;
    if (lc_thread_create(&worker, register_during_exit, NULL).error)
        lc_kernel_exit(CHILD_NO_THREAD);
    lc_exit(0);
}

static void test_registration_from_another_thread_during_exit_is_refused(void) {
    map_record();
    TEST_REQUIRE(record != NULL);
    int32_t status = run_child(exit_beside_a_registering_worker);
    TEST_REQUIRE(status != (CHILD_NO_THREAD << 8));
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT_EQ(atomic_load(&record->late_error), LC_ERR_BUSY);
    TEST_ASSERT_EQ(atomic_load(&record->runs), 1);     /* not the worker's handler */
    if (atomic_load(&record->runs) != 1) print_order();
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_handler_registered_in_a_handler_runs_next);
    TEST_RUN(test_registration_from_another_thread_during_exit_is_refused);
    return test_main();
}
