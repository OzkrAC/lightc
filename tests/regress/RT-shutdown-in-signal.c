/*
 * RT-shutdown-in-signal — a shutdown signal runs the exit handlers in
 * normal context, on a thread of their own, and never inside a signal
 * handler on the thread that the signal interrupted.
 *
 * lc_lifecycle_enable_shutdown_signals installed a handler for SIGTERM and
 * SIGINT that called lc_exit(0): the whole exit chain ran inside the
 * signal handler, on whatever thread the signal interrupted, in the middle
 * of whatever that thread was doing. An exit handler that took a lock the
 * interrupted code held, a mutex of the program's or one of the heap's
 * spinlocks, waited for ever, and the process hung until a SIGKILL. Now
 * the setup blocks the signals and starts a watcher thread, which takes
 * the signal and runs the chain on its own stack: a handler there waits
 * for a lock as any thread does, while the code the signal came in the
 * middle of goes on and releases it. The process then ends by the signal.
 *
 * Each test forks children that set the signals up, and a page that they
 * share with the test holds what their handlers did. A child the test
 * cannot reap within REAP_MS of its signal is hung: the test kills it,
 * and stops there. Each test prints how many SIGTERMs it sent, how many
 * children hung and how many ended wrong.
 *
 * test_handler_waits_for_a_mutex_the_interrupted_thread_holds: the child
 * takes a mutex, sends itself SIGTERM and holds the mutex HOLD_MS longer,
 * then releases it and sleeps. Its exit handler takes the same mutex. It
 * must end by SIGTERM, with the handler run on a thread other than its
 * main one. Where the handler ran inside the signal handler, on the
 * thread that held the mutex, it hung every time.
 *
 * test_sigterms_mid_heap_lock: CHILDREN children each allocate and free
 * blocks of the heap's large-block cache in a loop, and the parent sends
 * each a SIGTERM 1 to 5 ms after it is ready. Each one's exit handler
 * frees a large block it allocated at its start, and allocates and frees
 * another. Each must end by SIGTERM, within REAP_MS, with its handler run
 * on a thread other than its main one. Where the handler ran inside the
 * signal handler, a signal that came while the loop held the cache's lock
 * left the handler spinning on it for ever.
 *
 * test_sigterms_mid_log: the same with a loop that logs, and a handler
 * that logs a line.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/lifecycle.h>
#include <lightc/log.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define CHILDREN        40
#define READY_MS        3000    /* the longest a child takes to be ready */
#define REAP_MS         2000    /* a child still running this long after its signal is hung */
#define HOLD_MS         50      /* how long the mutex is held after the signal */
#define WAIT_MS         3000    /* the longest a child waits to be ended */
#define CHILD_NOT_ENDED 99
#define LARGE           100000  /* bytes: a block of the large-block cache */

typedef struct {
    _Atomic(int32_t) ready;         /* the child has set the signals up */
    _Atomic(int32_t) handled;       /* its exit handler ran to its end */
    _Atomic(int32_t) main_tid;      /* its main thread */
    _Atomic(int32_t) handler_tid;   /* the thread its handler ran on */
} shared_record;

static shared_record *record;

static void map_record(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shared_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    record = page == MAP_FAILED ? NULL : page;
}

static void clear_record(void) {
    atomic_store(&record->ready, 0);
    atomic_store(&record->handled, 0);
    atomic_store(&record->main_tid, 0);
    atomic_store(&record->handler_tid, 0);
}

/* Note, in a handler, that it ran, and where. */
static void note_handled(void) {
    atomic_store(&record->handler_tid, lc_kernel_get_thread_id());
    atomic_store(&record->handled, 1);
}

/* Set the signals up and say so. The result is not checked: before the
 * fix the call returned nothing, and a setup that fails shows in how the
 * child ends. */
static void set_up(lc_atexit_func handler) {
    atomic_store(&record->main_tid, lc_kernel_get_thread_id());
    (void)lc_atexit(handler);
    (void)lc_lifecycle_enable_shutdown_signals();
    atomic_store(&record->ready, 1);
}

/* Wait for child pid until it ends, for at most ms: its wait status, or -1
 * when it is still running, killed then. */
static int32_t reap_within(int32_t pid, int64_t ms) {
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= ms) {
            (void)lc_kernel_send_signal(pid, SIGKILL);
            (void)lc_kernel_wait_for_child(pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(50);
    }
}

/* Wait, for at most READY_MS, until the child has set the signals up. */
static bool wait_ready(void) {
    int64_t start = lc_time_start_timer();
    while (!atomic_load(&record->ready)) {
        if (lc_time_elapsed_milliseconds(start) >= READY_MS) return false;
        lc_time_sleep_microseconds(50);
    }
    return true;
}

static void print_status(int32_t status) {
    if (status == -1) {
        _test_print_text("hung: still running 2 s after its SIGTERM, so killed");
    } else if ((status & 0x7f) != 0) {
        _test_print_text("killed by signal ");
        lc_print_signed(TEST_FD, status & 0x7f);
    } else {
        _test_print_text("exited with status ");
        lc_print_signed(TEST_FD, (status >> 8) & 0xff);
    }
}

/* Whether a child ended as it must: by SIGTERM, its handler run to its
 * end, not on its main thread. Prints what went wrong, unless quiet. */
static bool ended_right(int32_t child, int32_t status, bool quiet) {
    bool by_sigterm = status != -1 && (status & 0x7f) == LC_SIGTERM;
    bool handled = atomic_load(&record->handled) == 1;
    bool elsewhere = atomic_load(&record->handler_tid) != atomic_load(&record->main_tid);
    if (by_sigterm && handled && elsewhere) return true;
    if (quiet) return false;
    _test_print_text("  child ");
    lc_print_signed(TEST_FD, child);
    _test_print_text(": ");
    print_status(status);
    if (!handled) _test_print_text(", its exit handler did not finish");
    else if (!elsewhere) _test_print_text(", its exit handler ran on the interrupted thread");
    lc_print_newline(TEST_FD);
    return false;
}

/* ===== A mutex that the interrupted thread holds ===== */

static lc_mutex state_lock = LC_MUTEX_INIT;

static void save_state(void) {
    lc_mutex_lock(&state_lock);
    note_handled();
    lc_mutex_unlock(&state_lock);
}

static void hold_the_lock_through_the_signal(void) {
    set_up(save_state);
    lc_mutex_lock(&state_lock);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);
    lc_time_sleep_milliseconds(HOLD_MS);
    lc_mutex_unlock(&state_lock);
    lc_time_sleep_milliseconds(WAIT_MS);
    lc_kernel_exit(CHILD_NOT_ENDED);
}

static void test_handler_waits_for_a_mutex_the_interrupted_thread_holds(void) {
    map_record();
    TEST_REQUIRE(record != NULL);
    clear_record();
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) hold_the_lock_through_the_signal();
    int32_t status = reap_within((int32_t)pid, HOLD_MS + REAP_MS);
    TEST_ASSERT(ended_right(0, status, false));
}

/* ===== SIGTERMs in the middle of the children's work ===== */

/* Fork CHILDREN children that run work, and end each with a SIGTERM 1 to
 * 5 ms after it is ready. Stops at the first that hangs, and prints the
 * first three that end wrong. */
static void signal_children(void (*work)(void)) {
    map_record();
    TEST_REQUIRE(record != NULL);
    int32_t failed = 0, hung = 0, sent = 0;
    for (int32_t child = 0; child < CHILDREN && hung == 0; child++) {
        clear_record();
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) work();
        if (!wait_ready()) {
            (void)reap_within((int32_t)pid, 0);
            _test_print_text("  a child was not ready within 3 s\n");
            failed++;
            break;
        }
        lc_time_sleep_milliseconds(1 + child % 5);
        (void)lc_kernel_send_signal((int32_t)pid, LC_SIGTERM);
        sent++;
        int32_t status = reap_within((int32_t)pid, REAP_MS);
        if (status == -1) hung++;
        if (!ended_right(child, status, failed >= 3 && status != -1)) failed++;
    }
    _test_print_text("  ");
    lc_print_signed(TEST_FD, sent);
    _test_print_text(" SIGTERMs, ");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" ended wrong\n");
    TEST_ASSERT_EQ(hung, 0);
    TEST_ASSERT_EQ(failed, 0);
}

static void *large_block;

static void free_large_blocks(void) {
    lc_heap_free(large_block);
    lc_result_ptr another = lc_heap_allocate(LARGE);
    if (lc_ptr_is_ok(another)) ((volatile uint8_t *)another.value)[LARGE - 1] = 1;
    lc_heap_free(another.value);
    note_handled();
}

static void allocate_for_ever(void) {
    large_block = lc_heap_allocate(LARGE).value;
    set_up(free_large_blocks);
    int64_t start = lc_time_start_timer();
    while (lc_time_elapsed_milliseconds(start) < WAIT_MS) {
        for (int i = 0; i < 64; i++) {
            void *p = lc_heap_allocate(2 * LARGE).value;
            lc_heap_free(p);
        }
    }
    lc_kernel_exit(CHILD_NOT_ENDED);
}

static void test_sigterms_mid_heap_lock(void) {
    signal_children(allocate_for_ever);
}

static void log_shutdown(void) {
    lc_log(LC_LOG_INFO, "shutting down cleanly");
    note_handled();
}

static void log_for_ever(void) {
    lc_sysret fd = lc_kernel_open_file("/dev/null", O_WRONLY, 0);
    if (fd >= 0) lc_log_set_output((int32_t)fd);
    set_up(log_shutdown);
    int64_t start = lc_time_start_timer();
    while (lc_time_elapsed_milliseconds(start) < WAIT_MS) {
        for (int i = 0; i < 64; i++)
            lc_log(LC_LOG_INFO, "processing request");
    }
    lc_kernel_exit(CHILD_NOT_ENDED);
}

static void test_sigterms_mid_log(void) {
    signal_children(log_for_ever);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_handler_waits_for_a_mutex_the_interrupted_thread_holds);
    TEST_RUN(test_sigterms_mid_heap_lock);
    TEST_RUN(test_sigterms_mid_log);
    return test_main();
}
