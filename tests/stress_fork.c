/*
 * stress_fork — forks while threads allocate and log.
 *
 * Eight threads allocate, free and log without pause, while the main
 * thread makes CHILDREN children one after another, with lc_kernel_fork in
 * one test and with lc_kernel_clone without CLONE_VM in the other. Each
 * child allocates over 4 KiB, a large block and small ones, writes and
 * checks them, logs a line and exits, and must have exited within
 * CHILD_LIMIT_MS of the parent's return from the fork, as the review's
 * repro (fk.c) counted a child that had not as hung. A child still
 * running HANG_LIMIT_MS after that is hung: the parent kills it and
 * counts it, and stops after MAX_HUNG of them. Each test fails unless no
 * child hung, none was late, each exited 0, each ran the lc_atfork child
 * hook once, and each logged its line, whole, with its own thread id.
 *
 * The threads' blocks are of the small classes and of the large path, so
 * that heap_global_lock, for fresh pages and their return, and
 * large_cache_lock are held often, and every fourth round each thread
 * hands a block to the next one, which frees it: a remote free. Each round
 * logs a line, through lc_log or a formatted entry, to /dev/null, so the
 * log's path runs at every moment a fork can come. A child of a fork that
 * found a lock held by a thread it does not have would wait for ever at
 * its first need of it; the heap's fork hooks take the heap's three locks
 * around the clone, and the log holds none. Without the heap's hooks, 2
 * children of 1000 hung in the first test and 4 in the second.
 *
 * The test's lc_atfork hooks allocate and log too, the prepare hook in
 * the parent before the heap's hook takes the heap's locks, the parent
 * hook after it has released them, and the child hook in the child after
 * the heap's child hook. The child hook counts itself in a page that the
 * parent shares, and points the child's log at a pipe that only children
 * write, so the parent reads each child's line after the child has exited.
 *
 * In the faultinject build, LC_CHAOS seeds chaos points that yield or spin
 * with each heap lock held, so a fork waits longer for the locks, and a
 * hook that left one out would hang children more often: CI runs it so.
 * Each test then takes about 12 s on 4 CPUs, and over 50 s on 2: that is
 * why this is not a suite of ninja test, whose tests have 10 s each, but
 * a program of its own, which ninja stress runs.
 *
 * Under qemu-user the threads start before the first fork and no child
 * starts a thread, so qemu 8.2's hang of a child forked while a thread
 * starts one, at that child's own first thread start (see
 * regress/HEAP-fork-locks), does not apply.
 */

#include "test.h"
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/lifecycle.h>
#include <lightc/log.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define CHILDREN        1000
#define THREADS         8
#define CHILD_LIMIT_MS  200     /* from the fork's return to the child's exit */
#define HANG_LIMIT_MS   2000    /* a child still running then is hung */
#define MAX_HUNG        5       /* bounds the run when children hang */
/* Each test's limit: well above the 12 s a test takes with the chaos
 * points seeded on 4 CPUs, and two of them, with MAX_HUNG hung children's
 * waits, within tests/run.sh's 120 s. */
#define TEST_LIMIT_MS   50000

#define HELD            32      /* the blocks each thread holds */
#define CHILD_LARGE     65536   /* the child's large block */
#define CHILD_SMALLS    16      /* and its small ones */
#define CHILD_SMALL     256
#define CHILD_BYTES     (CHILD_LARGE + CHILD_SMALLS * CHILD_SMALL)
#define CLONE_STACK     (64 * 1024)

/* --- What each child reports, in a page the parent shares --- */

typedef struct {
    _Atomic(int32_t) child_hooks;   /* the lc_atfork child hook's runs */
    int32_t          hook_index;    /* the child index the hook saw */
    int64_t          exit_ns;       /* the child's monotonic clock as it exits */
} child_report;

static volatile child_report *report;
static int32_t child_index;          /* set before each fork: the child's copy says which it is */
static int32_t child_log_fd = -1;    /* the pipe's write end, for the children's lines */
static int32_t prepares, parents;    /* the hooks' runs, in the parent: only main forks */
static _Atomic(int32_t) hook_allocations_failed;

/* --- The threads --- */

static const size_t worker_sizes[] = { 24, 48, 100, 200, 700, 1500, 3000, 6000, 40000, 100000 };
#define WORKER_SIZES (sizeof worker_sizes / sizeof worker_sizes[0])

static _Atomic(void *) mailbox[THREADS];   /* thread i hands blocks to thread i + 1 */
static _Atomic(int32_t) workers_stop;
static _Atomic(int32_t) workers_running;
static _Atomic(uint64_t) worker_rounds;
static _Atomic(uint64_t) worker_failures;

static int32_t worker(void *arg) {
    int32_t me = (int32_t)(intptr_t)arg;
    void *held[HELD] = { 0 };
    uint64_t rng = 0x9e3779b97f4a7c15ull * (uint64_t)(me + 1);
    uint64_t rounds = 0, failures = 0;
    while (atomic_load_explicit(&workers_stop, memory_order_relaxed) == 0) {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        uint32_t pick = (uint32_t)(rng >> 33);
        size_t size = worker_sizes[pick % WORKER_SIZES];
        uint32_t slot = (pick >> 8) % HELD;

        lc_heap_free(held[slot]);
        lc_result_ptr r = lc_heap_allocate(size);
        held[slot] = NULL;
        if (lc_ptr_is_ok(r)) {
            ((volatile uint8_t *)r.value)[0] = (uint8_t)me;
            ((volatile uint8_t *)r.value)[size - 1] = (uint8_t)me;
            held[slot] = r.value;
        } else {
            failures++;
        }

        /* Hand this block to the next thread, and free the one the thread
         * before handed this one. */
        if ((pick & 0x30000) == 0 && held[slot] != NULL) {
            void *mine = atomic_exchange(&mailbox[me], held[slot]);
            held[slot] = NULL;
            lc_heap_free(mine);   /* the next thread had not taken it */
            lc_heap_free(atomic_exchange(&mailbox[(me + THREADS - 1) % THREADS], NULL));
        }

        if (pick & 0x40000) {
            lc_log(LC_LOG_INFO, "stress_fork worker round");
        } else {
            lc_log_entry entry;
            lc_log_begin(&entry, LC_LOG_DEBUG);
            lc_format_add_text(&entry.fmt, "stress_fork worker ");
            lc_format_add_signed(&entry.fmt, me);
            lc_format_add_text(&entry.fmt, " round ");
            lc_format_add_unsigned(&entry.fmt, rounds);
            lc_format_add_text(&entry.fmt, " size ");
            lc_format_add_unsigned(&entry.fmt, size);
            lc_log_commit(&entry);
        }
        if (rounds++ == 0) atomic_fetch_add(&workers_running, 1);
    }
    for (int i = 0; i < HELD; i++) lc_heap_free(held[i]);
    atomic_fetch_add(&worker_rounds, rounds);
    atomic_fetch_add(&worker_failures, failures);
    return 0;
}

/* --- The hooks --- */

static void hook_allocate(size_t size) {
    lc_result_ptr r = lc_heap_allocate(size);
    if (lc_ptr_is_ok(r)) ((volatile uint8_t *)r.value)[size - 1] = 1;
    else atomic_fetch_add(&hook_allocations_failed, 1);
    lc_heap_free(r.value);
}

static void on_prepare(void) {
    prepares++;
    hook_allocate(64);
    lc_log(LC_LOG_DEBUG, "stress_fork prepare hook");
}

static void on_parent(void) {
    parents++;
    hook_allocate(64);
    lc_log(LC_LOG_DEBUG, "stress_fork parent hook");
}

static void on_child(void) {
    atomic_fetch_add(&report->child_hooks, 1);
    report->hook_index = child_index;
    hook_allocate(64);
    lc_log_set_output(child_log_fd);
}

/* --- The children --- */

/* What each child does: 0 when its blocks held what it wrote. */
static int child_main(void *arg) {
    int32_t index = (int32_t)(intptr_t)arg;
    int status = 0;
    lc_result_ptr large = lc_heap_allocate(CHILD_LARGE);
    lc_result_ptr small[CHILD_SMALLS];
    for (int i = 0; i < CHILD_SMALLS; i++) small[i] = lc_heap_allocate(CHILD_SMALL);
    if (lc_ptr_is_ok(large)) lc_bytes_fill(large.value, 0x5a, CHILD_LARGE);
    else status = 1;
    for (int i = 0; i < CHILD_SMALLS; i++) {
        if (lc_ptr_is_ok(small[i])) lc_bytes_fill(small[i].value, (uint8_t)i, CHILD_SMALL);
        else status = 1;
    }
    if (status == 0) {
        const uint8_t *l = large.value;
        if (l[0] != 0x5a || l[CHILD_LARGE / 2] != 0x5a || l[CHILD_LARGE - 1] != 0x5a) status = 1;
        for (int i = 0; i < CHILD_SMALLS; i++) {
            const uint8_t *s = small[i].value;
            if (s[0] != (uint8_t)i || s[CHILD_SMALL - 1] != (uint8_t)i) status = 1;
        }
    }

    lc_log_entry entry;
    lc_log_begin(&entry, LC_LOG_INFO);
    lc_format_add_text(&entry.fmt, "stress_fork child ");
    lc_format_add_signed(&entry.fmt, index);
    lc_format_add_text(&entry.fmt, ": ");
    lc_format_add_unsigned(&entry.fmt, CHILD_BYTES);
    lc_format_add_text(&entry.fmt, " bytes");
    lc_log_commit(&entry);

    lc_heap_free(large.value);
    for (int i = 0; i < CHILD_SMALLS; i++) lc_heap_free(small[i].value);
    report->exit_ns = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    return status;
}

/* The line child `index`, of pid `pid`, logs. Returns its length. */
static size_t expected_line(char *buf, size_t size, int32_t pid, int32_t index) {
    lc_format f = lc_format_start(buf, size);
    lc_format_add_text(&f, "[INFO  tid:");
    lc_format_add_unsigned(&f, (uint64_t)(uint32_t)pid);
    lc_format_add_text(&f, "] stress_fork child ");
    lc_format_add_signed(&f, index);
    lc_format_add_text(&f, ": ");
    lc_format_add_unsigned(&f, CHILD_BYTES);
    lc_format_add_text(&f, " bytes\n");
    lc_format_finish(&f);
    return lc_format_length(&f);
}

/* Waits for child `pid` for up to HANG_LIMIT_MS, and kills it after that.
 * Returns 0 when it exited 0, 1 when it ended otherwise, and 2 when it
 * hung. */
static int reap(int32_t pid) {
    int64_t start = lc_time_start_timer();
    int32_t status = 0;
    for (;;) {
        lc_sysret got = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (got == pid) return status == 0 ? 0 : 1;
        if (got < 0 && got != -LC_ERR_INTR) return 1;
        if (lc_time_elapsed_milliseconds(start) > HANG_LIMIT_MS) break;
        lc_time_sleep_microseconds(100);
    }
    (void)lc_kernel_send_signal(pid, SIGKILL);
    while (lc_kernel_wait_for_child(pid, &status, 0) == -LC_ERR_INTR) {}
    return 2;
}

/* Reads what is in the pipe, up to size bytes: what the last child logged. */
static size_t drain(int32_t fd, char *buf, size_t size) {
    size_t got = 0;
    while (got < size) {
        lc_sysret n = lc_kernel_read_bytes(fd, buf + got, size - got);
        if (n == -LC_ERR_INTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    return got;
}

/* Prints a duration in milliseconds, with one decimal. */
static void print_ms(int64_t ns) {
    lc_print_signed(TEST_FD, ns / 1000000);
    _test_print_text(".");
    lc_print_signed(TEST_FD, (ns / 100000) % 10);
}

typedef enum { BY_FORK, BY_CLONE } how_made;

static uint8_t clone_stack[CLONE_STACK];   /* each child has its own copy */

static void make_children(how_made how) {
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(page != MAP_FAILED);
    report = page;
    lc_sysret null_fd = lc_kernel_open_file("/dev/null", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(null_fd >= 0);
    int32_t pipe_fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe_fds, O_CLOEXEC | O_NONBLOCK), 0);
    child_log_fd = pipe_fds[1];
    lc_log_set_output((int32_t)null_fd);
    lc_log_set_level(LC_LOG_DEBUG);
    TEST_REQUIRE_OK(lc_atfork(on_prepare, on_parent, on_child));

    lc_thread threads[THREADS];
    for (int i = 0; i < THREADS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], worker, (void *)(intptr_t)i));
    /* Every thread has started, allocated and logged before the first
     * fork: no fork comes while a thread starts. */
    while (atomic_load(&workers_running) < THREADS) lc_time_sleep_microseconds(100);

    int made = 0, hung = 0, failed = 0, late = 0, wrong_hooks = 0, wrong_lines = 0;
    int64_t slowest_ns = 0, slowest_from_call_ns = 0;
    char line[256], want[128];
    int64_t start = lc_time_start_timer();
    for (int32_t i = 0; i < CHILDREN && hung < MAX_HUNG; i++) {
        child_index = i;
        atomic_store(&report->child_hooks, 0);
        report->hook_index = -1;
        report->exit_ns = 0;
        int64_t called_ns = lc_time_now_ns(LC_CLOCK_MONOTONIC);
        lc_sysret pid;
        if (how == BY_FORK) {
            pid = lc_kernel_fork();
            if (pid == 0) lc_kernel_exit(child_main((void *)(intptr_t)i));
        } else {
            pid = lc_kernel_clone(SIGCHLD, clone_stack + CLONE_STACK, child_main, (void *)(intptr_t)i);
        }
        int64_t returned_ns = lc_time_now_ns(LC_CLOCK_MONOTONIC);
        if (pid < 0) {
            failed++;
            continue;
        }
        made++;
        int result = reap((int32_t)pid);
        size_t got = drain(pipe_fds[0], line, sizeof line);
        if (result == 2) {
            hung++;
            continue;
        }
        if (result == 1 || report->exit_ns == 0) {
            failed++;
            continue;
        }
        /* A child that exited before its parent returned took 0 ms. */
        int64_t life_ns = report->exit_ns > returned_ns ? report->exit_ns - returned_ns : 0;
        if (life_ns > slowest_ns) slowest_ns = life_ns;
        if (report->exit_ns - called_ns > slowest_from_call_ns) slowest_from_call_ns = report->exit_ns - called_ns;
        if (life_ns > (int64_t)CHILD_LIMIT_MS * 1000000) late++;
        if (atomic_load(&report->child_hooks) != 1 || report->hook_index != i) wrong_hooks++;
        size_t n = expected_line(want, sizeof want, (int32_t)pid, i);
        if (got != n || lc_bytes_compare(line, want, n) != 0) {
            if (wrong_lines++ == 0) {
                _test_print_text("  child ");
                lc_print_signed(TEST_FD, i);
                _test_print_text(" logged: ");
                lc_print_string(TEST_FD, line, got);
                if (got == 0 || line[got - 1] != '\n') lc_print_newline(TEST_FD);
            }
        }
    }
    int64_t elapsed = lc_time_elapsed_milliseconds(start);

    atomic_store(&workers_stop, 1);
    for (int i = 0; i < THREADS; i++) lc_thread_join(&threads[i]);
    for (int i = 0; i < THREADS; i++) lc_heap_free(atomic_exchange(&mailbox[i], NULL));

    _test_print_text("  ");
    lc_print_signed(TEST_FD, made);
    _test_print_text(how == BY_FORK ? " children of lc_kernel_fork" : " children of lc_kernel_clone");
    _test_print_text(" in ");
    lc_print_signed(TEST_FD, elapsed);
    _test_print_text(" ms, beside ");
    lc_print_unsigned(TEST_FD, atomic_load(&worker_rounds));
    _test_print_text(" rounds of the threads; the slowest exited ");
    print_ms(slowest_ns);
    _test_print_text(" ms after the fork returned, and ");
    print_ms(slowest_from_call_ns);
    _test_print_text(" ms after it was called\n  ");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, late);
    _test_print_text(" late, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" failed, ");
    lc_print_signed(TEST_FD, wrong_hooks);
    _test_print_text(" with a wrong child hook count, ");
    lc_print_signed(TEST_FD, wrong_lines);
    _test_print_text(" with a wrong log line\n");
    if (hung >= MAX_HUNG) _test_print_text("  stopped after that many hung children\n");

    TEST_ASSERT_EQ(hung, 0);
    TEST_ASSERT_EQ(late, 0);
    TEST_ASSERT_EQ(failed, 0);
    TEST_ASSERT_EQ(made, CHILDREN);
    TEST_ASSERT_EQ(wrong_hooks, 0);
    TEST_ASSERT_EQ(wrong_lines, 0);
    TEST_ASSERT_EQ(prepares, CHILDREN);
    TEST_ASSERT_EQ(parents, CHILDREN);
    TEST_ASSERT_EQ(atomic_load(&hook_allocations_failed), 0);
    TEST_ASSERT_EQ(atomic_load(&worker_failures), 0);
}

static void test_forks_beside_threads(void) {
    make_children(BY_FORK);
}

/* lc_kernel_clone without CLONE_VM runs the same hooks, the child's on the
 * child's stack before its function. */
static void test_clones_beside_threads(void) {
    make_children(BY_CLONE);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN_TIMEOUT(test_forks_beside_threads, TEST_LIMIT_MS);
    TEST_RUN_TIMEOUT(test_clones_beside_threads, TEST_LIMIT_MS);
    return test_main();
}
