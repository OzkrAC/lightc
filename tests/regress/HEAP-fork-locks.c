/*
 * HEAP-fork-locks — the child of a fork, made while other threads allocate
 * and free, can use the heap.
 *
 * The heap's three locks are spinlocks, and a fork copies only the thread
 * that makes it. So when another thread held one of them at that moment,
 * the child's copy of the lock stayed held by a thread the child does not
 * have, and the child's first call that needed it spun for ever: the first
 * allocation of a size class it had no page of, or of a large block, or the
 * first allocation of a thread it started. lc_kernel_fork, and
 * lc_kernel_clone without CLONE_VM, now take the three locks before the
 * clone and release them after it, in the parent and in the child.
 *
 * Churn threads keep the locks busy while the main thread makes CHILDREN
 * children: one takes a fresh page of a small class and gives it back each
 * round, which takes heap_global_lock twice and madvises under it; one
 * allocates and frees a large block, which takes large_cache_lock twice;
 * and THREAD_CHURNERS start threads that allocate and exit, each leaving a
 * block on an abandoned page that the churn thread then frees, which takes
 * heap_local_table_lock at the thread's first allocation and at its exit,
 * and heap_global_lock at its exit and at that free. Each child allocates a
 * block of a class nothing else uses and a large block, starts a thread
 * that allocates, and exits 0. A child still running CHILD_LIMIT_MS after
 * it was made is hung: the parent kills it and counts it, and after
 * MAX_HUNG of them stops. Each test fails unless every child exited 0.
 *
 * A thread holds heap_global_lock and large_cache_lock often enough that a
 * fork without the hooks hangs most children, but heap_local_table_lock
 * only for a few instructions of each thread's start and exit, so a fork
 * seldom comes while it is held. In the faultinject build, LC_CHAOS seeds
 * chaos points that yield or spin with each lock held, and then a fork
 * that left out that lock hangs children too: CI runs this program so as
 * well.
 *
 * Under qemu-user both tests skip, as ci/qemu-skips.txt counts, and the
 * native aarch64 jobs run them. qemu-user 8.2, CI's, hangs the child of a
 * fork made while another thread of the guest was starting a thread, at
 * the child's own first thread start, heap or no heap: in a program that
 * only started and joined threads beside its forks, 5 of 5 such children
 * hung under 8.2.2, and none of 40 when the other threads only spun, nor
 * of 40 either way under 11.1.3. This program makes such forks by design,
 * so there it cannot tell a held heap lock from the emulator's hang.
 * qemu-user makes CLONE_VFORK a fork, which tells it apart from a kernel,
 * as in test_heap.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK */

#define CHILDREN        200
#define CHILD_LIMIT_MS  2000    /* a child takes about 1 ms; generous for an emulator */
#define MAX_HUNG        10      /* bounds the run when children hang */
/* Each test's limit. With the chaos points seeded, the churn threads fight
 * for the CPUs: a test takes 0.2 s with 8 CPUs, up to 8 s with 4, as CI's
 * runners have, and up to 15 s with 3. Above that and MAX_HUNG hung
 * children's waits, and two of them within tests/run.sh's 120 s. */
#define TEST_LIMIT_MS   50000

#define SMALL_SIZE      48      /* the 64-byte class: 1024 blocks fill a page */
#define SMALL_HELD      1024
#define LARGE_SIZE      100000
#define CHILD_SIZE      700     /* the 768-byte class, which only the children use */
#define CHILD_STACK     (64 * 1024)
#define THREAD_CHURNERS 4       /* heap_local_table_lock is held briefly: several keep it busy */

static _Atomic(int32_t) churn_stop;
static _Atomic(uint64_t) churn_rounds;

/* Holds a full page of the small class, so that each round's allocation
 * takes a fresh page, under heap_global_lock, and its free gives that page
 * back, under the lock again, with an madvise. */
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
        if (lc_ptr_is_ok(r)) ((volatile uint8_t *)r.value)[0] = 1;
        lc_heap_free(r.value);
        atomic_fetch_add_explicit(&churn_rounds, 1, memory_order_relaxed);
    }
    return 0;
}

/* Allocates two blocks, frees one and hands the other back: its exit
 * abandons the page that holds it. */
static int32_t short_lived(void *arg) {
    void **out = arg;
    void *a = lc_heap_allocate(200).value;
    *out = lc_heap_allocate(200).value;
    lc_heap_free(a);
    return 0;
}

static int32_t churn_threads(void *arg) {
    (void)arg;
    while (atomic_load_explicit(&churn_stop, memory_order_relaxed) == 0) {
        void *left = NULL;
        lc_thread t;
        if (lc_is_err(lc_thread_create(&t, short_lived, &left))) continue;
        lc_thread_join(&t);
        lc_heap_free(left);   /* a free into an abandoned page */
        atomic_fetch_add_explicit(&churn_rounds, 1, memory_order_relaxed);
    }
    return 0;
}

static int32_t child_thread(void *arg) {
    _Atomic(int32_t) *allocated = arg;
    lc_result_ptr r = lc_heap_allocate(40);
    lc_heap_free(r.value);
    atomic_store_explicit(allocated, lc_ptr_is_ok(r), memory_order_release);
    return 0;
}

/* What each child does: 0 when every allocation worked. A hang here is
 * the defect. */
static int child_work(void *arg) {
    (void)arg;
    lc_result_ptr a = lc_heap_allocate(CHILD_SIZE);   /* heap_global_lock, for a page */
    lc_result_ptr b = lc_heap_allocate(LARGE_SIZE);   /* large_cache_lock */
    int status = lc_ptr_is_ok(a) && lc_ptr_is_ok(b) ? 0 : 1;
    _Atomic(int32_t) allocated = 0;
    lc_thread t;
    if (lc_is_ok(lc_thread_create(&t, child_thread, &allocated))) {   /* heap_local_table_lock */
        lc_thread_join(&t);
        if (atomic_load_explicit(&allocated, memory_order_acquire) != 1) status = 1;
    } else {
        status = 1;
    }
    lc_heap_free(a.value);
    lc_heap_free(b.value);
    return status;
}

typedef enum { BY_FORK, BY_CLONE } how_made;

static uint8_t clone_stack[CHILD_STACK];   /* each child has its own copy */

/* Waits for child `pid` for up to CHILD_LIMIT_MS, and kills it after
 * that. Returns 0 when it exited 0, 1 when it ended otherwise, and 2 when
 * it hung. */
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

/* Whether a vfork is one here: a child that shares the memory while its
 * parent waits. Under qemu-user, which makes CLONE_VFORK a fork, the child
 * writes its own copy. */
static bool vfork_shares_memory(void) {
    static uint8_t stack[4096];
    volatile int32_t wrote = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    vfork_probe, (void *)&wrote);
    if (pid < 0) return false;
    int32_t status = 0;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status == 0 && wrote == 1;
}

static void make_children(how_made how) {
    if (!vfork_shares_memory())
        TEST_SKIP("CLONE_VFORK does not hold the parent: under qemu-user, whose 8.2 hangs "
                  "a child forked while a thread starts, at its own first thread start");
    atomic_store(&churn_stop, 0);
    atomic_store(&churn_rounds, 0);
    lc_thread churn[2 + THREAD_CHURNERS];
    TEST_REQUIRE_OK(lc_thread_create(&churn[0], churn_small, NULL));
    TEST_REQUIRE_OK(lc_thread_create(&churn[1], churn_large, NULL));
    for (int i = 0; i < THREAD_CHURNERS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&churn[2 + i], churn_threads, NULL));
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
    int64_t elapsed = lc_time_elapsed_milliseconds(start);

    atomic_store(&churn_stop, 1);
    for (int i = 0; i < 2 + THREAD_CHURNERS; i++) lc_thread_join(&churn[i]);

    _test_print_text("  ");
    lc_print_signed(TEST_FD, made);
    _test_print_text(how == BY_FORK ? " children of lc_kernel_fork" : " children of lc_kernel_clone");
    _test_print_text(" in ");
    lc_print_signed(TEST_FD, elapsed);
    _test_print_text(" ms, beside ");
    lc_print_unsigned(TEST_FD, atomic_load(&churn_rounds));
    _test_print_text(" rounds of churn: ");
    lc_print_signed(TEST_FD, hung);
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" failed\n");
    if (hung >= MAX_HUNG) _test_print_text("  stopped after that many hung children\n");
    TEST_ASSERT_EQ(hung, 0);
    TEST_ASSERT_EQ(failed, 0);
    TEST_ASSERT_EQ(made, CHILDREN);
}

static void test_forked_children_never_hang(void) {
    make_children(BY_FORK);
}

/* lc_kernel_clone without CLONE_VM runs the same hooks, the child's from
 * clone.S on the child's stack before its function. */
static void test_cloned_children_never_hang(void) {
    make_children(BY_CLONE);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN_TIMEOUT(test_forked_children_never_hang, TEST_LIMIT_MS);
    TEST_RUN_TIMEOUT(test_cloned_children_never_hang, TEST_LIMIT_MS);
    return test_main();
}
