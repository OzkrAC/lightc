/*
 * RT-atexit-publish — each handler that lc_atexit takes runs once at
 * lc_exit, and lc_exit never calls an empty slot.
 *
 * lc_atexit took no lock: it did handlers[handler_count++] = func. Two
 * threads that registered at once could read the same count, take the same
 * slot and both report success, so that one handler was lost, or count a
 * slot that neither then filled. And it published the new count before it
 * stored the handler: an lc_exit that read the count in between, from a
 * shutdown signal's handler on the same thread or from another thread,
 * called the empty slot, a NULL function, and the process died of SIGSEGV
 * with its handlers half run. lc_atexit now takes a slot with a
 * compare-and-swap and stores the handler with a release store, with every
 * signal blocked in between, and lc_exit waits for a slot whose store has
 * not come yet.
 *
 * Each test forks a child per trial, for TRIALS trials or TRIAL_MS
 * milliseconds, whichever ends first, and stops at the first trial that
 * shows the defect. A handler counts its runs in a page that the child
 * shares with the test. Each registering thread of the child registers
 * handlers of its own, its i-th registration handler i of its row, so that
 * a run counts for one registration.
 *
 * test_threads_registering_at_once_all_run: two threads of the child
 * register from a common start until the table is full. The child joins
 * them and calls lc_exit(0). It must exit 0 having run each handler that
 * lc_atexit took once, and none other, and the two must have taken
 * LC_MAX_ATEXIT_HANDLERS between them.
 *
 * test_shutdown_signal_during_registration_runs_every_handler: the child
 * enables the shutdown signals and registers handlers one after another,
 * after a delay that varies from trial to trial, while another thread
 * sends the process one SIGTERM, so that the exit it begins on the
 * shutdown watcher lands at any point of the registrations. The child
 * must end by SIGTERM, as lc_exit_by_signal ends it, having run each
 * handler that lc_atexit took once, and none that it had not yet asked
 * for. (Until item 2.11 the signal's handler ran lc_exit(0) on the
 * registering thread itself, and the sender sent SIGTERM to that thread
 * over and over; now one more SIGTERM during the exit would end it at
 * once, by design.) One registration of the child comes before the
 * signal, so that the pages lc_atexit writes are the child's own when it
 * comes, with no copy-on-write fault left to delay a registration.
 */

#include "test.h"
#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define TRIALS          2000
#define TRIAL_MS        2000
#define WAIT_MS         2000    /* the longest wait of a child for a signal or a thread */
#define REAP_MS         5000    /* a child still running then is killed */
#define MAX_DELAY       1000    /* iterations of the delay loop before the registrations */
#define CHILD_NO_THREAD 99
#define CHILD_NO_SIGNAL 98
#define CHILD_NO_SHUTDOWN 97
#define THREADS         2

_Static_assert(LC_MAX_ATEXIT_HANDLERS == 32, "one handler per slot below");

typedef struct {
    _Atomic(int32_t) ran[THREADS][LC_MAX_ATEXIT_HANDLERS];
    _Atomic(int32_t) asked[THREADS];    /* registrations the thread started */
    _Atomic(int32_t) taken[THREADS];    /* those lc_atexit returned success for */
    _Atomic(int32_t) error[THREADS];    /* the error that stopped the thread */
} shared_counts;

static shared_counts *counts;

#define HANDLER(t, i)                                                       \
    static void handler_##t##_##i(void) {                                   \
        atomic_fetch_add_explicit(&counts->ran[t][i], 1, memory_order_relaxed); \
    }
#define HANDLER_NAME(t, i) handler_##t##_##i,
#define EACH_SLOT(m, t)                                                     \
    m(t, 0)  m(t, 1)  m(t, 2)  m(t, 3)  m(t, 4)  m(t, 5)  m(t, 6)  m(t, 7)  \
    m(t, 8)  m(t, 9)  m(t, 10) m(t, 11) m(t, 12) m(t, 13) m(t, 14) m(t, 15) \
    m(t, 16) m(t, 17) m(t, 18) m(t, 19) m(t, 20) m(t, 21) m(t, 22) m(t, 23) \
    m(t, 24) m(t, 25) m(t, 26) m(t, 27) m(t, 28) m(t, 29) m(t, 30) m(t, 31)

EACH_SLOT(HANDLER, 0)
EACH_SLOT(HANDLER, 1)

static const lc_atexit_func handler_of[THREADS][LC_MAX_ATEXIT_HANDLERS] = {
    { EACH_SLOT(HANDLER_NAME, 0) },
    { EACH_SLOT(HANDLER_NAME, 1) },
};

static inline void cpu_relax(void) {
#if defined(__x86_64__)
    __asm__ volatile("pause");
#elif defined(__aarch64__)
    __asm__ volatile("yield");
#endif
}

/* Set in the child, which starts with both 0, as the test's process has
 * no thread that sets them. */
static _Atomic(int32_t) ready;
static _Atomic(int32_t) go;

/* Register handler_of[t][from] to [to - 1], counting them in the shared
 * page, until lc_atexit refuses one. */
static void register_range(int t, int from, int to) {
    for (int i = from; i < to; i++) {
        atomic_store_explicit(&counts->asked[t], i + 1, memory_order_relaxed);
        lc_result r = lc_atexit(handler_of[t][i]);
        if (r.error != 0) {
            atomic_store_explicit(&counts->error[t], r.error, memory_order_relaxed);
            break;
        }
        atomic_store_explicit(&counts->taken[t], i + 1, memory_order_relaxed);
    }
}

static void clear_counts(void) {
    for (int t = 0; t < THREADS; t++) {
        for (int i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++)
            atomic_store(&counts->ran[t][i], 0);
        atomic_store(&counts->asked[t], 0);
        atomic_store(&counts->taken[t], 0);
        atomic_store(&counts->error[t], 0);
    }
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
        lc_time_sleep_microseconds(20);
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

static void print_trials(int32_t trials, int64_t ms, int32_t failed) {
    _test_print_text("  ");
    lc_print_signed(TEST_FD, trials);
    _test_print_text(" trials in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" showing the defect\n");
}

static void map_counts(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shared_counts), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    counts = page == MAP_FAILED ? NULL : page;
}

/* Run trial(seed's next value) in a child per trial, and judge each by
 * ran_right(its wait status), until TRIALS or TRIAL_MS or a failure. */
static void run_trials(void (*trial)(uint32_t), bool (*ran_right)(int32_t)) {
    map_counts();
    TEST_REQUIRE(counts != NULL);
    uint32_t seed = 12345;
    int32_t trials = 0, failed = 0;
    int64_t start = lc_time_start_timer();
    while (trials < TRIALS && lc_time_elapsed_milliseconds(start) < TRIAL_MS && failed == 0) {
        seed = seed * 1103515245u + 12345u;
        clear_counts();
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) trial(seed >> 8);
        int32_t status = reap((int32_t)pid);
        TEST_REQUIRE(status != (CHILD_NO_THREAD << 8));
        trials++;
        if (!ran_right(status)) failed++;
    }
    print_trials(trials, lc_time_elapsed_milliseconds(start), failed);
    TEST_ASSERT_EQ(failed, 0);
}

/* ===== Two threads register at once ===== */

static int32_t registrar(void *arg) {
    int t = (int)(intptr_t)arg;
    atomic_fetch_add(&ready, 1);
    while (!atomic_load_explicit(&go, memory_order_acquire))
        cpu_relax();
    register_range(t, 0, LC_MAX_ATEXIT_HANDLERS);
    return 0;
}

static void two_registrars(uint32_t random) {
    (void)random;
    lc_thread thread[THREADS];
    for (int t = 0; t < THREADS; t++)
        if (lc_thread_create(&thread[t], registrar, (void *)(intptr_t)t).error)
            lc_kernel_exit(CHILD_NO_THREAD);
    while (atomic_load(&ready) < THREADS)
        cpu_relax();
    atomic_store_explicit(&go, 1, memory_order_release);
    for (int t = 0; t < THREADS; t++)
        lc_thread_join(&thread[t]);
    lc_exit(0);
}

/* Every taken handler ran once, no other ran, and the table was filled. */
static bool registrars_ran_right(int32_t status) {
    bool right = status == 0;
    int32_t taken_total = 0;
    for (int t = 0; t < THREADS; t++) {
        int32_t taken = atomic_load(&counts->taken[t]);
        taken_total += taken;
        for (int i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++)
            if (atomic_load(&counts->ran[t][i]) != (i < taken ? 1 : 0)) right = false;
    }
    if (taken_total != LC_MAX_ATEXIT_HANDLERS) right = false;
    if (right) return true;

    _test_print_text("  the child ");
    print_status(status);
    for (int t = 0; t < THREADS; t++) {
        int32_t ran = 0;
        for (int i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++) ran += atomic_load(&counts->ran[t][i]);
        _test_print_text(t == 0 ? "; thread 0 took " : ", thread 1 took ");
        lc_print_signed(TEST_FD, atomic_load(&counts->taken[t]));
        _test_print_text(" and ran ");
        lc_print_signed(TEST_FD, ran);
    }
    lc_print_newline(TEST_FD);
    return false;
}

static void test_threads_registering_at_once_all_run(void) {
    run_trials(two_registrars, registrars_ran_right);
}

/* ===== A shutdown signal during the registrations ===== */

static int32_t send_sigterm(void *arg) {
    (void)arg;
    int32_t pid = lc_kernel_get_process_id();
    atomic_store(&ready, 1);
    while (!atomic_load_explicit(&go, memory_order_acquire))
        cpu_relax();
    (void)lc_kernel_send_signal(pid, LC_SIGTERM);
    return 0;
}

static void register_under_sigterms(uint32_t random) {
    if (lc_is_err(lc_lifecycle_enable_shutdown_signals()))
        lc_kernel_exit(CHILD_NO_SHUTDOWN);
    lc_thread sender;
    if (lc_thread_create(&sender, send_sigterm, NULL).error)
        lc_kernel_exit(CHILD_NO_THREAD);
    while (!atomic_load(&ready))
        cpu_relax();
    register_range(0, 0, 1);
    atomic_store_explicit(&go, 1, memory_order_release);
    uint32_t delay = random % MAX_DELAY;
    for (volatile uint32_t i = 0; i < delay; i++) {}
    register_range(0, 1, LC_MAX_ATEXIT_HANDLERS);
    lc_time_sleep_milliseconds(WAIT_MS);    /* the SIGTERM ends it, through lc_exit_by_signal */
    lc_kernel_exit(CHILD_NO_SIGNAL);
}

/* The child ended by SIGTERM, each taken handler ran once, and none ran
 * that the child had not asked for. The one it asked for when the exit
 * began may have run or not, as the exit may have begun before or after
 * its slot was taken. */
static bool signal_ran_right(int32_t status) {
    int32_t asked = atomic_load(&counts->asked[0]);
    int32_t taken = atomic_load(&counts->taken[0]);
    int32_t wrong = -1;
    for (int i = 0; i < LC_MAX_ATEXIT_HANDLERS && wrong < 0; i++) {
        int32_t ran = atomic_load(&counts->ran[0][i]);
        if (i < taken ? ran != 1 : i < asked ? ran > 1 : ran != 0) wrong = i;
    }
    if (status >= 0 && (status & 0x7f) == LC_SIGTERM && wrong < 0) return true;

    _test_print_text("  the child ");
    print_status(status);
    _test_print_text(", the signal at registration ");
    lc_print_signed(TEST_FD, asked);
    if (wrong >= 0) {
        _test_print_text(", and handler ");
        lc_print_signed(TEST_FD, wrong);
        _test_print_text(" ran ");
        lc_print_signed(TEST_FD, atomic_load(&counts->ran[0][wrong]));
        _test_print_text(" times");
    }
    lc_print_newline(TEST_FD);
    return false;
}

static void test_shutdown_signal_during_registration_runs_every_handler(void) {
    run_trials(register_under_sigterms, signal_ran_right);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_threads_registering_at_once_all_run);
    TEST_RUN(test_shutdown_signal_during_registration_runs_every_handler);
    return test_main();
}
