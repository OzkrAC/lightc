/*
 * stress_fork_locks — forks while other threads hold the heap's locks,
 * from the review's e14_fork_lock, as a lifecycle program of ninja
 * torture.
 *
 * Churn threads keep the heap's locks busy: one takes a fresh page of
 * a small class and gives it back each round, under heap_global_lock; one
 * allocates and frees a large block, under large_cache_lock; and one starts
 * threads that allocate and exit holding a block, which it frees after the
 * join, so heap_global_lock is taken at each thread's exit too. (The heap
 * had a third lock, heap_local_table_lock, for its table of thread ids,
 * which each thread's first allocation and exit took; it went with the
 * table, as each thread's heap state is in its control block now.) Meanwhile the main thread makes CHILDREN
 * children one after another, with lc_kernel_fork in one test and with
 * lc_kernel_clone without CLONE_VM in the other. Each child allocates a
 * block of a class that only the children use and a large block, starts a
 * thread that allocates, and exits 0. A child still running CHILD_LIMIT_MS
 * after it was made is hung, as one would be that found a heap lock held by
 * a thread it does not have: the parent kills it and counts it.
 *
 * Each test prints, in the 3.1 format of tests/heap_policy.h, the guard of
 * HEAP-fork-locks: the hung children, which must be none. It fails, too,
 * when a child exits otherwise than 0.
 *
 * qemu-user 8.2, CI's, hangs the child of a fork made while another thread
 * of the process is starting a thread, at the child's own first thread
 * start (tests/regress/HEAP-fork-locks.c says more), which is not the
 * heap's doing. So where a vfork does not hold its parent, as under
 * qemu-user, the thread churner is left out and the children start no
 * thread, and the tests say so; the other two churners still hold the
 * heap's two locks at the forks.
 */

#include "test.h"
#include "torture.h"
#include "heap_policy.h"
#include <lightc/heap.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK */

#define CHILDREN        1000
#define CHILD_LIMIT_MS  2000    /* a child takes about a millisecond */
#define MAX_HUNG        10      /* bounds a test whose children hang */
#define TEST_LIMIT_MS   60000   /* above MAX_HUNG hung children's waits, and qemu-user */
#define SMALL_SIZE      48      /* the 64-byte class: 1024 blocks fill a page */
#define SMALL_HELD      1024
#define LARGE_SIZE      100000
#define CHILD_SIZE      700     /* the 768-byte class, which only the children use */
#define CLONE_STACK     (64 * 1024)

static _Atomic(int32_t) churn_stop;
static _Atomic(uint64_t) churn_rounds;
static bool emulated;           /* a vfork does not hold its parent: qemu-user */

static int32_t churn_small(void *arg) {
    (void)arg;
    static void *held[SMALL_HELD];
    for (int i = 0; i < SMALL_HELD; i++) held[i] = lc_heap_allocate(SMALL_SIZE).value;
    while (atomic_load_explicit(&churn_stop, memory_order_relaxed) == 0) {
        lc_heap_free(lc_heap_allocate(SMALL_SIZE).value);
        atomic_fetch_add_explicit(&churn_rounds, 1, memory_order_relaxed);
    }
    for (int i = 0; i < SMALL_HELD; i++) lc_heap_free(held[i]);
    return 0;
}

static int32_t churn_large(void *arg) {
    (void)arg;
    while (atomic_load_explicit(&churn_stop, memory_order_relaxed) == 0) {
        lc_result_ptr r = lc_heap_allocate(LARGE_SIZE);
        if (lc_ptr_is_ok(r)) ((volatile uint8_t *)r.value)[LARGE_SIZE - 1] = 1;
        lc_heap_free(r.value);
        atomic_fetch_add_explicit(&churn_rounds, 1, memory_order_relaxed);
    }
    return 0;
}

static int32_t leave_a_block(void *arg) {
    void **left = arg;
    void *a = lc_heap_allocate(200).value;
    *left = lc_heap_allocate(200).value;
    lc_heap_free(a);
    return 0;
}

static int32_t churn_threads(void *arg) {
    (void)arg;
    while (atomic_load_explicit(&churn_stop, memory_order_relaxed) == 0) {
        void *left = NULL;
        lc_thread t;
        if (lc_is_err(lc_thread_create(&t, leave_a_block, &left))) continue;
        lc_thread_join(&t);
        lc_heap_free(left);   /* into the page the thread abandoned */
        atomic_fetch_add_explicit(&churn_rounds, 1, memory_order_relaxed);
    }
    return 0;
}

static int32_t child_thread(void *arg) {
    _Atomic(int32_t) *allocated = arg;
    lc_result_ptr r = lc_heap_allocate(40);
    lc_heap_free(r.value);
    atomic_store_explicit(allocated, lc_ptr_is_ok(r) ? 1 : 0, memory_order_release);
    return 0;
}

/* The child: 0 when every allocation worked. A hang here is the defect. */
static int child_work(void *arg) {
    (void)arg;
    lc_result_ptr a = lc_heap_allocate(CHILD_SIZE);   /* heap_global_lock, for a page */
    lc_result_ptr b = lc_heap_allocate(LARGE_SIZE);   /* large_cache_lock */
    int status = lc_ptr_is_ok(a) && lc_ptr_is_ok(b) ? 0 : 1;
    if (!emulated) {
        _Atomic(int32_t) allocated = 0;
        lc_thread t;
        if (lc_is_ok(lc_thread_create(&t, child_thread, &allocated))) {
            lc_thread_join(&t);
            if (atomic_load_explicit(&allocated, memory_order_acquire) != 1) status = 1;
        } else {
            status = 1;
        }
    }
    lc_heap_free(a.value);
    lc_heap_free(b.value);
    return status;
}

/* 0 when child `pid` exited 0, 1 when it ended otherwise, and 2 when it was
 * still running at CHILD_LIMIT_MS, when it is killed. */
static int reap(int32_t pid) {
    int64_t start = lc_time_start_timer();
    int32_t status = 0;
    for (;;) {
        lc_sysret got = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (got == pid) return status == 0 ? 0 : 1;
        if (got < 0 && got != -LC_ERR_INTR) return 1;
        if (lc_time_elapsed_milliseconds(start) > CHILD_LIMIT_MS) break;
        lc_time_sleep_microseconds(200);
    }
    (void)lc_kernel_send_signal(pid, SIGKILL);
    while (lc_kernel_wait_for_child(pid, &status, 0) == -LC_ERR_INTR) {}
    return 2;
}

static int32_t vfork_probe(void *arg) {
    *(volatile int32_t *)arg = 1;
    return 0;
}

/* Whether a vfork child shares the memory while its parent waits: not
 * under qemu-user, which makes CLONE_VFORK a fork. */
static bool vfork_holds_parent(void) {
    static uint8_t stack[4096];
    volatile int32_t wrote = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    vfork_probe, (void *)&wrote);
    if (pid < 0) return false;
    int32_t status = 0;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status == 0 && wrote == 1;
}

typedef enum { BY_FORK, BY_CLONE } how_made;

static uint8_t clone_stack[CLONE_STACK];   /* each child has its own copy */

static void make_children(how_made how) {
    emulated = !vfork_holds_parent();
    if (emulated)
        _test_print_text("  a vfork does not hold its parent, as under qemu-user: no thread "
                         "churner, and the children start no thread\n");
    lc_thread churn[3];
    int churners = emulated ? 2 : 3;
    TEST_REQUIRE_OK(lc_thread_create(&churn[0], churn_small, NULL));
    TEST_REQUIRE_OK(lc_thread_create(&churn[1], churn_large, NULL));
    if (!emulated) TEST_REQUIRE_OK(lc_thread_create(&churn[2], churn_threads, NULL));
    while (atomic_load_explicit(&churn_rounds, memory_order_relaxed) < 100)
        lc_time_sleep_microseconds(100);

    int made = 0, hung = 0, failed = 0;
    int64_t start = lc_time_start_timer();
    for (int i = 0; i < CHILDREN && hung < MAX_HUNG; i++) {
        lc_sysret pid;
        if (how == BY_FORK) {
            pid = lc_kernel_fork();
            if (pid == 0) lc_kernel_exit(child_work(NULL));
        } else {
            pid = lc_kernel_clone(SIGCHLD, clone_stack + sizeof clone_stack, child_work, NULL);
        }
        if (pid < 0) {
            failed++;
            continue;
        }
        made++;
        int result = reap((int32_t)pid);
        if (result == 2) hung++;
        else if (result == 1) failed++;
    }
    int64_t ms = lc_time_elapsed_milliseconds(start);
    atomic_store(&churn_stop, 1);
    for (int i = 0; i < churners; i++) lc_thread_join(&churn[i]);

    _test_print_text("  ");
    lc_print_signed(TEST_FD, made);
    _test_print_text(how == BY_FORK ? " children of lc_kernel_fork" : " children of lc_kernel_clone");
    _test_print_text(" in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms, beside ");
    lc_print_unsigned(TEST_FD, atomic_load(&churn_rounds));
    _test_print_text(" rounds of churn; ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" failed\n");
    policy_begin("HEAP-fork-locks", how == BY_FORK ? "fork-hung" : "clone-hung");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" children hung");
    POLICY_VERDICT(1, hung == 0, "= 0", "2.7");
    TEST_ASSERT_EQ(failed, 0);
    TEST_ASSERT_EQ(made, CHILDREN);
}

static void test_forks_beside_heap_locks(void) {
    make_children(BY_FORK);
}

static void test_clones_beside_heap_locks(void) {
    make_children(BY_CLONE);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TORTURE_PASSES(torture_seconds(0)) {
        TEST_RUN_TIMEOUT(test_forks_beside_heap_locks, TEST_LIMIT_MS);
        TEST_RUN_TIMEOUT(test_clones_beside_heap_locks, TEST_LIMIT_MS);
    }
    return test_main();
}
