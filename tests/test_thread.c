/*
 * test_thread.c — tests for lightc threading and spinlock.
 */

#include "test.h"
#include <lightc/thread.h>
#include <lightc/heap.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#include <lightc/format.h>
#include <lightc/lifecycle.h>
#include <lightc/memory.h>
#include <lightc/string.h>
#include "../src/thread_internal.h"   /* lc_thread_live_count, lc_thread_fork_child */
#include <stdatomic.h>

/* ===== H1 regression: child allocates before main ever does ===== */

static _Atomic(int32_t) tls_child_alloc_ok;

static int32_t tls_child_first_alloc(void *arg) {
    (void)arg;
    /* The child's first heap allocation. Under the old racy bootstrap this set
     * a process-global "main TLS ready" flag as a side effect. */
    lc_result_ptr r = lc_heap_allocate(128);
    if (lc_ptr_is_ok(r)) {
        lc_heap_free(r.value);
        atomic_store(&tls_child_alloc_ok, 1);
    }
    return 0;
}

/*
 * Reproduces the H1 heap-TLS bootstrap race (x86_64). A child thread performs
 * the process's very first heap allocation, then — after it exits — the main
 * thread performs ITS first allocation. Under the old code the child's alloc
 * flipped the shared `main_thread_tls_ready` flag, so main's first `%fs:0`
 * read executed with FS base still 0 and segfaulted. With main's FS initialized
 * eagerly at startup, main's first read is always safe regardless of ordering.
 *
 * This only discriminates while the main thread has not yet allocated, so it
 * MUST be the first test run — nothing above it in main() may touch the heap.
 */
static void test_tls_child_allocates_before_main(void) {
    atomic_store(&tls_child_alloc_ok, 0);

    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, tls_child_first_alloc, NULL));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(atomic_load(&tls_child_alloc_ok), 1);

    /* Main thread's first-ever heap allocation — must not fault. */
    lc_result_ptr r = lc_heap_allocate(128);
    TEST_ASSERT_PTR_OK(r);
    uint8_t *b = (uint8_t *)r.value;
    b[0] = 0x5A;
    b[127] = 0xA5;
    TEST_ASSERT_EQ(b[0], (uint8_t)0x5A);
    TEST_ASSERT_EQ(b[127], (uint8_t)0xA5);
    lc_heap_free(r.value);
}

/* ===== lc_thread_create / lc_thread_join ===== */

static _Atomic(int32_t) shared_value;

static int32_t set_shared_value(void *arg) {
    int32_t val = (int32_t)(intptr_t)arg;
    atomic_store(&shared_value, val);
    return 0;
}

static void test_thread_create_join(void) {
    lc_thread t;
    atomic_store(&shared_value, 0);

    lc_result r = lc_thread_create(&t, set_shared_value, (void *)(intptr_t)42);
    TEST_ASSERT_OK(r);

    lc_thread_join(&t);

    TEST_ASSERT_EQ(atomic_load(&shared_value), 42);
}

/* ===== Multiple threads — atomic increment ===== */

#define NUM_THREADS     4
#define INCS_PER_THREAD 10000

static _Atomic(int32_t) atomic_counter;

static int32_t increment_counter(void *arg) {
    (void)arg;
    for (int i = 0; i < INCS_PER_THREAD; i++) {
        atomic_fetch_add(&atomic_counter, 1);
    }
    return 0;
}

static void test_multiple_threads_atomic(void) {
    lc_thread threads[NUM_THREADS];
    atomic_store(&atomic_counter, 0);

    for (int i = 0; i < NUM_THREADS; i++) {
        lc_result r = lc_thread_create(&threads[i], increment_counter, NULL);
        TEST_ASSERT_OK(r);
    }

    for (int i = 0; i < NUM_THREADS; i++) {
        lc_thread_join(&threads[i]);
    }

    TEST_ASSERT_EQ(atomic_load(&atomic_counter), NUM_THREADS * INCS_PER_THREAD);
}

/* ===== Spinlock — multiple threads contend ===== */

static lc_spinlock lock = LC_SPINLOCK_INIT;
static int32_t guarded_counter;

static int32_t spinlock_increment(void *arg) {
    (void)arg;
    for (int i = 0; i < INCS_PER_THREAD; i++) {
        lc_spinlock_acquire(&lock);
        guarded_counter++;
        lc_spinlock_release(&lock);
    }
    return 0;
}

static void test_spinlock_contention(void) {
    lc_thread threads[NUM_THREADS];
    guarded_counter = 0;
    lock.state = 0;

    for (int i = 0; i < NUM_THREADS; i++) {
        lc_result r = lc_thread_create(&threads[i], spinlock_increment, NULL);
        TEST_ASSERT_OK(r);
    }

    for (int i = 0; i < NUM_THREADS; i++) {
        lc_thread_join(&threads[i]);
    }

    TEST_ASSERT_EQ(guarded_counter, NUM_THREADS * INCS_PER_THREAD);
}

/* ===== lc_spinlock_try_acquire — lock held returns false ===== */

static lc_spinlock try_lock = LC_SPINLOCK_INIT;
static _Atomic(int32_t) try_result;

static int32_t try_acquire_thread(void *arg) {
    (void)arg;
    /* The main thread is holding the lock, so try_acquire should fail */
    bool got_it = lc_spinlock_try_acquire(&try_lock);
    atomic_store(&try_result, got_it ? 1 : 0);
    return 0;
}

static void test_spinlock_try_acquire(void) {
    try_lock.state = 0;
    atomic_store(&try_result, -1);

    /* Acquire the lock before spawning the thread */
    lc_spinlock_acquire(&try_lock);

    lc_thread t;
    lc_result r = lc_thread_create(&t, try_acquire_thread, NULL);
    TEST_ASSERT_OK(r);

    lc_thread_join(&t);

    /* The child should have failed to acquire */
    TEST_ASSERT_EQ(atomic_load(&try_result), 0);

    lc_spinlock_release(&try_lock);

    /* Now try_acquire should succeed since lock is free */
    TEST_ASSERT(lc_spinlock_try_acquire(&try_lock));
    lc_spinlock_release(&try_lock);
}

/* ===== Thread heap allocation ===== */

static _Atomic(int32_t) heap_alloc_ok;

static int32_t thread_heap_alloc(void *arg) {
    (void)arg;
    lc_result_ptr r = lc_heap_allocate(256);
    if (lc_ptr_is_ok(r)) {
        /* Write to verify it is usable memory */
        uint8_t *bytes = (uint8_t *)r.value;
        for (int i = 0; i < 256; i++) {
            bytes[i] = (uint8_t)i;
        }
        lc_heap_free(r.value);
        atomic_store(&heap_alloc_ok, 1);
    } else {
        atomic_store(&heap_alloc_ok, 0);
    }
    return 0;
}

static void test_thread_heap_allocation(void) {
    atomic_store(&heap_alloc_ok, 0);

    lc_thread t;
    lc_result r = lc_thread_create(&t, thread_heap_alloc, NULL);
    TEST_ASSERT_OK(r);

    lc_thread_join(&t);

    TEST_ASSERT_EQ(atomic_load(&heap_alloc_ok), 1);
}

/* ===== Cross-thread heap free ===== */

#define CROSS_HEAP_COUNT 16

static void *cross_ptrs[CROSS_HEAP_COUNT];
static _Atomic(int32_t) cross_free_done;

static int32_t thread_free_memory(void *arg) {
    (void)arg;
    for (int i = 0; i < CROSS_HEAP_COUNT; i++) {
        lc_heap_free(cross_ptrs[i]);
    }
    atomic_store(&cross_free_done, 1);
    return 0;
}

static void test_cross_thread_heap_free(void) {
    atomic_store(&cross_free_done, 0);

    /* Main thread allocates */
    for (int i = 0; i < CROSS_HEAP_COUNT; i++) {
        lc_result_ptr pr = lc_heap_allocate(64);
        TEST_ASSERT_PTR_OK(pr);
        cross_ptrs[i] = pr.value;
    }

    /* Child thread frees */
    lc_thread t;
    lc_result r = lc_thread_create(&t, thread_free_memory, NULL);
    TEST_ASSERT_OK(r);

    lc_thread_join(&t);

    TEST_ASSERT_EQ(atomic_load(&cross_free_done), 1);
}

/* ===== M4: lc_thread_join is idempotent ===== */

static int32_t noop_thread(void *arg) { (void)arg; return 0; }

/*
 * A second join must not unmap the stack again. We capture the stack range,
 * join once (which frees it), then force a new mapping onto the exact freed
 * range with MAP_FIXED and write a sentinel. A second join that still unmaps
 * would tear that mapping down, so reading the sentinel back would SIGSEGV;
 * with the idempotent join it survives.
 */
static void test_thread_join_idempotent(void) {
    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, noop_thread, NULL));

    void  *base = t.stack_base;
    size_t size = t.stack_size;
    TEST_ASSERT_NOT_NULL(base);

    lc_thread_join(&t);                     /* first join frees [base, base+size) */

    /* Deterministically reuse the freed range and stamp a sentinel into it. */
    void *reused = lc_kernel_map_memory(base, size, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    TEST_ASSERT(reused != MAP_FAILED);
    TEST_ASSERT_EQ((uintptr_t)reused, (uintptr_t)base);
    volatile uint32_t *sentinel = (volatile uint32_t *)reused;
    *sentinel = 0xC0DECAFEu;

    lc_thread_join(&t);                     /* second join — must NOT unmap `reused` */

    TEST_ASSERT_EQ(*sentinel, 0xC0DECAFEu); /* mapping intact => no double-unmap */

    lc_kernel_unmap_memory(reused, size);
}

/* ===== Thread exit against remote frees and adoption ===== */

/*
 * Producers allocate blocks of six size classes, free one in four of them
 * themselves, publish the rest in slots and exit; consumer threads free
 * what is published. Each round's producers start once the last round's
 * have exited, and its blocks go into one of two sets of slots, which is
 * drained before it is used again.
 *
 * In the first test the consumers free a block as soon as it is published,
 * so each producer's exit drains, reclaims and abandons pages that remote
 * frees are pushing into at that moment, and frees that come after its swap
 * of a page's remote list are orphan frees. In the second the consumers
 * free a round's blocks only once its producers have exited: those are all
 * orphan frees, which two consumers make at once, so that one of them often
 * finds the heap's lock taken and leaves its free for the holder. The
 * next round's producers adopt the abandoned pages meanwhile, four threads
 * at once, and each of them exits holding adopted pages that frees are
 * still coming into, while the exits of the others apply orphan frees.
 *
 * Each block holds its producer and index at its start and its end, so a
 * block handed out twice, or written by the heap while in use, shows; the
 * debug heap stops the program on a double free. In the faultinject build,
 * with LC_CHAOS set, the chaos points in the spinlock and the remote free
 * make the threads interleave in more ways.
 */
#define EXIT_RACE_ROUNDS    60
#define EXIT_RACE_PRODUCERS 4
#define EXIT_RACE_CONSUMERS 2
#define EXIT_RACE_BLOCKS    192
#define EXIT_RACE_SETS      2
#define EXIT_RACE_WAIT_MS   10000

static _Atomic(uint64_t *) exit_race_slots[EXIT_RACE_SETS][EXIT_RACE_PRODUCERS][EXIT_RACE_BLOCKS];
static _Atomic(int32_t) exit_race_open[EXIT_RACE_SETS];   /* the consumers may free the set's blocks */
static _Atomic(int32_t) exit_race_stop;
static _Atomic(int64_t) exit_race_freed;
static _Atomic(int32_t) exit_race_bad;

typedef struct {
    uint32_t set;
    uint32_t producer;
} exit_race_job;

static size_t exit_race_size(uint32_t i) {
    return 16 + (size_t)(i % 6) * 40;
}

static uint64_t exit_race_tag(uint32_t set, uint32_t producer, uint32_t i) {
    return 0x5A00000000000000ull | ((uint64_t)set << 40) | ((uint64_t)producer << 20) | i;
}

static int32_t exit_race_producer(void *arg) {
    exit_race_job *job = arg;
    for (uint32_t i = 0; i < EXIT_RACE_BLOCKS; i++) {
        size_t size = exit_race_size(i);
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) {
            atomic_fetch_add(&exit_race_bad, 1);
            continue;
        }
        uint64_t *block = r.value;
        uint64_t tag = exit_race_tag(job->set, job->producer, i);
        block[0] = tag;
        ((uint8_t *)block)[size - 1] = (uint8_t)tag;
        if (i % 4 == 3) {
            lc_heap_free(block);
            continue;
        }
        atomic_store_explicit(&exit_race_slots[job->set][job->producer][i], block,
                              memory_order_release);
    }
    return 0;
}

/* Frees every published block of the open sets, checking it; returns how
 * many it freed. */
static int64_t exit_race_sweep(uint32_t start) {
    int64_t freed = 0;
    for (uint32_t n = 0; n < EXIT_RACE_SETS * EXIT_RACE_PRODUCERS; n++) {
        uint32_t s = ((n + start) / EXIT_RACE_PRODUCERS) % EXIT_RACE_SETS;
        uint32_t p = (n + start) % EXIT_RACE_PRODUCERS;
        if (atomic_load_explicit(&exit_race_open[s], memory_order_acquire) == 0) continue;
        for (uint32_t i = 0; i < EXIT_RACE_BLOCKS; i++) {
            _Atomic(uint64_t *) *slot = &exit_race_slots[s][p][i];
            if (atomic_load_explicit(slot, memory_order_relaxed) == NULL) continue;
            uint64_t *block = atomic_exchange_explicit(slot, NULL, memory_order_acquire);
            if (block == NULL) continue;
            uint64_t tag = exit_race_tag(s, p, i);
            if (block[0] != tag || ((uint8_t *)block)[exit_race_size(i) - 1] != (uint8_t)tag)
                atomic_fetch_add(&exit_race_bad, 1);
            lc_heap_free(block);
            freed++;
        }
    }
    atomic_fetch_add(&exit_race_freed, freed);
    return freed;
}

static int32_t exit_race_consumer(void *arg) {
    uint32_t start = (uint32_t)(uintptr_t)arg;
    while (atomic_load_explicit(&exit_race_stop, memory_order_acquire) == 0) {
        if (exit_race_sweep(start) == 0) (void)lc_syscall0(SYS_sched_yield);
    }
    return 0;
}

/* Whether every slot of `set` is empty, waiting for the consumers at most
 * EXIT_RACE_WAIT_MS. */
static bool exit_race_drained(uint32_t set) {
    for (int64_t start = lc_time_start_timer();
         lc_time_elapsed_milliseconds(start) < EXIT_RACE_WAIT_MS;
         (void)lc_syscall0(SYS_sched_yield)) {
        bool empty = true;
        for (uint32_t p = 0; p < EXIT_RACE_PRODUCERS && empty; p++)
            for (uint32_t i = 0; i < EXIT_RACE_BLOCKS && empty; i++)
                if (atomic_load_explicit(&exit_race_slots[set][p][i], memory_order_relaxed) != NULL)
                    empty = false;
        if (empty) return true;
    }
    return false;
}

/*
 * After the rounds every block is freed, so every page they used must be
 * back in its segment. A thread then allocates, in each of the six classes,
 * as many blocks as fill a page, and they must all be in one page: a page
 * that kept a block whose free was lost would be on an abandoned list with
 * room, this thread would adopt it, and a page's worth would not fit in it.
 * Pages are 64 KiB, and the classes of exit_race_size are 32, 80, 112, 160,
 * 192 and 256 bytes.
 */
static const uint32_t exit_race_page_blocks[6] = {
    65536 / 32, 65536 / 80, 65536 / 112, 65536 / 160, 65536 / 192, 65536 / 256,
};
static void *exit_race_check_blocks[65536 / 32];

static int32_t exit_race_checker(void *arg) {
    int32_t *spilled = arg;
    for (uint32_t c = 0; c < 6; c++) {
        size_t size = exit_race_size(c);
        uint32_t count = exit_race_page_blocks[c];
        for (uint32_t i = 0; i < count; i++) {
            lc_result_ptr r = lc_heap_allocate(size);
            exit_race_check_blocks[i] = lc_ptr_is_ok(r) ? r.value : NULL;
            if (exit_race_check_blocks[i] == NULL ||
                (uintptr_t)exit_race_check_blocks[i] >> 16 != (uintptr_t)exit_race_check_blocks[0] >> 16)
                (*spilled)++;
        }
        for (uint32_t i = 0; i < count; i++) lc_heap_free(exit_race_check_blocks[i]);
    }
    return 0;
}

/* Runs the rounds; with `gated`, a round's blocks are freed only once its
 * producers have exited. */
static void exit_race_run(bool gated) {
    atomic_store(&exit_race_stop, 0);
    atomic_store(&exit_race_freed, 0);
    atomic_store(&exit_race_bad, 0);
    for (uint32_t s = 0; s < EXIT_RACE_SETS; s++) atomic_store(&exit_race_open[s], gated ? 0 : 1);
    lc_heap_stats before;
    lc_heap_get_stats(&before);

    lc_thread consumers[EXIT_RACE_CONSUMERS];
    int consuming = 0;
    for (int c = 0; c < EXIT_RACE_CONSUMERS; c++) {
        lc_result r = lc_thread_create(&consumers[c], exit_race_consumer,
                                       (void *)(uintptr_t)(c * 3));
        TEST_ASSERT_OK(r);
        if (lc_is_ok(r)) consuming++;
    }

    int64_t published = 0;
    bool drained = true;
    for (uint32_t round = 0; round < EXIT_RACE_ROUNDS && consuming > 0 && drained; round++) {
        uint32_t set = round % EXIT_RACE_SETS;
        drained = exit_race_drained(set);
        if (!drained) break;
        if (gated) atomic_store_explicit(&exit_race_open[set], 0, memory_order_release);
        exit_race_job jobs[EXIT_RACE_PRODUCERS];
        lc_thread producers[EXIT_RACE_PRODUCERS];
        int started = 0;
        for (uint32_t p = 0; p < EXIT_RACE_PRODUCERS; p++) {
            jobs[p] = (exit_race_job){ .set = set, .producer = p };
            lc_result r = lc_thread_create(&producers[started], exit_race_producer, &jobs[p]);
            TEST_ASSERT_OK(r);
            if (lc_is_ok(r)) started++;
        }
        for (int p = 0; p < started; p++) lc_thread_join(&producers[p]);
        published += (int64_t)started * (EXIT_RACE_BLOCKS - EXIT_RACE_BLOCKS / 4);
        atomic_store_explicit(&exit_race_open[set], 1, memory_order_release);
    }
    TEST_ASSERT(drained);

    atomic_store_explicit(&exit_race_stop, 1, memory_order_release);
    for (int c = 0; c < consuming; c++) lc_thread_join(&consumers[c]);
    for (uint32_t s = 0; s < EXIT_RACE_SETS; s++) atomic_store(&exit_race_open[s], 1);
    (void)exit_race_sweep(0);   /* what the consumers left when they stopped */
    int32_t spilled = 0;
    lc_thread checker;
    TEST_ASSERT_OK(lc_thread_create(&checker, exit_race_checker, &spilled));
    lc_thread_join(&checker);
    TEST_ASSERT_EQ(spilled, 0);

    TEST_ASSERT_EQ(consuming, EXIT_RACE_CONSUMERS);
    TEST_ASSERT_EQ(atomic_load(&exit_race_bad), 0);
    TEST_ASSERT_EQ(atomic_load(&exit_race_freed), published);
#if LC_STATS
    lc_heap_stats after;
    lc_heap_get_stats(&after);
    TEST_ASSERT_EQ(after.active_allocations, before.active_allocations);
#endif
}

static void test_thread_exit_races_remote_frees(void) {
    exit_race_run(false);
}

static void test_thread_adoption_races_remote_frees(void) {
    exit_race_run(true);
}

/* ===== Thread results, TLS destructors and the live count ===== */

/*
 * lc_thread_join_result gives what the thread's function returned, which
 * the thread keeps in the start block at the top of its stack mapping
 * before it exits; lc_tls_key_create_with_destructor's destructors run as
 * the thread ends, before it gives its heap state back; and the live count
 * of src/thread_internal.h, by which the library tells whether other
 * threads run, holds each thread of lc_thread_create from before its clone
 * until its exit path, with every signal blocked, has given its heap state
 * back. Each test runs in a process of its own, forked from the suite's
 * main thread, so it starts with a count of 0 and the keys it creates its
 * own.
 */

static int32_t return_arg(void *arg) {
    return (int32_t)(intptr_t)arg;
}

static void test_join_result_gives_the_return_value(void) {
    static const int32_t values[] = { 42, 0, -7, INT32_MAX, INT32_MIN };
    for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
        lc_thread t;
        TEST_REQUIRE_OK(lc_thread_create(&t, return_arg, (void *)(intptr_t)values[i]));
        lc_result r = lc_thread_join_result(&t);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)values[i]);
    }

    /* lc_thread_create_with_stack keeps it at the top of its own mapping,
     * which the caller's stack size leaves room for: at the least size, at
     * one that is no whole number of pages, and at one that is. */
    const size_t sizes[] = { LC_THREAD_MIN_STACK_SIZE, 20001, 64 * 1024 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        lc_thread t;
        TEST_REQUIRE_OK(lc_thread_create_with_stack(&t, return_arg, (void *)(intptr_t)(100 + i),
                                                    sizes[i]));
        TEST_ASSERT(t.stack_size >= sizes[i] + lc_runtime_page_size());
        lc_result r = lc_thread_join_result(&t);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)(100 + i));
    }
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/* Only the first join of a thread gets its result; a handle whose create
 * failed has none. Each join after the first returns at once. */
static void test_join_result_of_a_handle_with_no_thread(void) {
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, return_arg, (void *)(intptr_t)42));
    lc_result r = lc_thread_join_result(&t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 42);
    r = lc_thread_join_result(&t);
    TEST_ASSERT_EQ(r.error, LC_ERR_SRCH);
    lc_thread_join(&t);

    TEST_REQUIRE_OK(lc_thread_create(&t, return_arg, (void *)(intptr_t)43));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(lc_thread_join_result(&t).error, LC_ERR_SRCH);

    lc_thread failed;
    TEST_REQUIRE_ERR(lc_thread_create_with_stack(&failed, return_arg, NULL, 0));
    TEST_ASSERT_EQ(lc_thread_join_result(&failed).error, LC_ERR_SRCH);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/* Waits, as a join does, until the kernel has cleared t's alive. */
static void wait_until_exited(lc_thread *t) {
    while (atomic_load_explicit(&t->alive, memory_order_acquire) != 0)
        (void)lc_kernel_futex_wait((int32_t *)&t->alive, t->tid);
}

static int32_t end_with_sys_exit(void *arg) {
    (void)arg;
    (void)lc_syscall1(SYS_exit, 5);
    return 6;
}

/* A thread that ends itself with SYS_exit returns nothing and skips its
 * exit path: it stays counted after it has exited, until a join takes it
 * off, which then gives LC_ERR_NODATA. */
static void test_join_result_of_a_thread_that_ended_itself(void) {
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, end_with_sys_exit, NULL));
    wait_until_exited(&t);
    TEST_ASSERT_EQ(lc_thread_live_count(), 1u);
    TEST_ASSERT_EQ(lc_thread_join_result(&t).error, LC_ERR_NODATA);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);

    TEST_REQUIRE_OK(lc_thread_create(&t, end_with_sys_exit, NULL));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

#define DTOR_THREADS 8

static lc_tls_key dtor_key;
static _Atomic(int32_t) dtor_calls;
static _Atomic(int32_t) dtor_seen[DTOR_THREADS];
static _Atomic(int32_t) dtor_slot_was_null;

static void count_value(void *value) {
    atomic_fetch_add(&dtor_calls, 1);
    atomic_fetch_add((_Atomic(int32_t) *)value, 1);
    if (lc_tls_get(dtor_key) == NULL) atomic_fetch_add(&dtor_slot_was_null, 1);
}

/* Thread i sets the key when i % 4 is 0 or 1, and sets it back to NULL
 * when it is 1; when it is 2 it touches no key, and when it is 3 it sets a
 * key without a destructor. */
static lc_tls_key plain_key;

static int32_t dtor_worker(void *arg) {
    int32_t i = (int32_t)(intptr_t)arg;
    if (i % 4 <= 1) lc_tls_set(dtor_key, (void *)&dtor_seen[i]);
    if (i % 4 == 1) lc_tls_set(dtor_key, NULL);
    if (i % 4 == 3) lc_tls_set(plain_key, (void *)&dtor_seen[i]);
    return 0;
}

static void test_tls_destructor_runs_once_per_thread_that_set_its_key(void) {
    TEST_REQUIRE(lc_tls_key_create(&plain_key));
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&dtor_key, count_value));
    lc_thread threads[DTOR_THREADS];
    for (int32_t i = 0; i < DTOR_THREADS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], dtor_worker, (void *)(intptr_t)i));
    for (int32_t i = 0; i < DTOR_THREADS; i++) lc_thread_join(&threads[i]);

    TEST_ASSERT_EQ(atomic_load(&dtor_calls), DTOR_THREADS / 4);
    for (int32_t i = 0; i < DTOR_THREADS; i++)
        TEST_ASSERT_EQ(atomic_load(&dtor_seen[i]), i % 4 == 0 ? 1 : 0);
    TEST_ASSERT_EQ(atomic_load(&dtor_slot_was_null), DTOR_THREADS / 4);

    /* The main thread's value is its own, and no thread's exit touched it. */
    lc_tls_set(dtor_key, (void *)&dtor_seen[1]);
    TEST_ASSERT(lc_tls_get(dtor_key) == (void *)&dtor_seen[1]);
    TEST_ASSERT_EQ(atomic_load(&dtor_seen[1]), 0);
}

/* The order of the calls, by key: 'a', 'b', 'c' and 'r', in the order the
 * keys were created. */
static lc_tls_key order_keys[4];
static char order_log[32];
static _Atomic(uint32_t) order_length;

static void log_call(char which) {
    uint32_t n = atomic_fetch_add(&order_length, 1);
    if (n < sizeof order_log) order_log[n] = which;
}

static void destroy_a(void *value) { (void)value; log_call('a'); }
static void destroy_b(void *value) { (void)value; log_call('b'); }
/* c sets a again, which this pass has passed: a gets the next. */
static void destroy_c(void *value) {
    (void)value;
    log_call('c');
    lc_tls_set(order_keys[0], (void *)1);
}
/* r sets itself again each time, so it runs once per pass. */
static void destroy_r(void *value) {
    (void)value;
    log_call('r');
    lc_tls_set(order_keys[3], (void *)1);
}

static int32_t set_order_keys(void *arg) {
    bool with_r = arg != NULL;
    for (int k = with_r ? 3 : 2; k >= 0; k--) lc_tls_set(order_keys[k], (void *)1);
    return 0;
}

static void test_tls_destructors_run_in_key_order_and_passes(void) {
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&order_keys[0], destroy_a));
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&order_keys[1], destroy_b));
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&order_keys[2], destroy_c));
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&order_keys[3], destroy_r));

    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, set_order_keys, NULL));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(atomic_load(&order_length), 4u);
    TEST_ASSERT_STR_EQ(order_log, 4, "abca", 4);

    /* r sets itself again each time, so the passes stop only at
     * LC_TLS_DESTRUCTOR_ITERATIONS, 4: a runs again in the second, after
     * c set it in the first, and r in each. */
    atomic_store(&order_length, 0);
    TEST_REQUIRE_OK(lc_thread_create(&t, set_order_keys, (void *)1));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(LC_TLS_DESTRUCTOR_ITERATIONS, 4);
    TEST_ASSERT_EQ(atomic_load(&order_length), 8u);
    TEST_ASSERT_STR_EQ(order_log, 8, "abcrarrr", 8);
}

/* A destructor frees the block its thread allocated, and allocates and
 * frees another: it runs while the thread still has its heap state. */
static lc_tls_key alloc_key;
static _Atomic(int32_t) alloc_freed;

static void free_value(void *value) {
    lc_result_ptr r = lc_heap_allocate(3000);
    if (lc_ptr_is_ok(r)) {
        lc_bytes_fill(r.value, 0x5a, 3000);
        lc_heap_free(r.value);
    }
    uint32_t *block = value;
    if (block[0] == 0xfeedu && lc_ptr_is_ok(r)) atomic_fetch_add(&alloc_freed, 1);
    lc_heap_free(block);
}

static int32_t allocate_into_key(void *arg) {
    (void)arg;
    lc_result_ptr r = lc_heap_allocate(64);
    if (lc_ptr_is_err(r)) return 1;
    *(uint32_t *)r.value = 0xfeedu;
    lc_tls_set(alloc_key, r.value);
    return 0;
}

static void test_tls_destructor_may_allocate_and_free(void) {
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&alloc_key, free_value));
    lc_heap_stats before;
    lc_heap_get_stats(&before);
    for (int i = 0; i < 20; i++) {
        lc_thread t;
        TEST_REQUIRE_OK(lc_thread_create(&t, allocate_into_key, NULL));
        lc_result r = lc_thread_join_result(&t);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, 0);
    }
    TEST_ASSERT_EQ(atomic_load(&alloc_freed), 20);
#if LC_STATS
    lc_heap_stats after;
    lc_heap_get_stats(&after);
    TEST_ASSERT_EQ(after.active_allocations, before.active_allocations);
#endif
}

/* No destructor runs for a thread that ends itself with SYS_exit, or for
 * the main thread, whose lc_exit ends the process. */
static lc_tls_key skip_key;
static _Atomic(int32_t) skip_calls;

static void count_skip(void *value) {
    (void)value;
    atomic_fetch_add(&skip_calls, 1);
    lc_kernel_exit(3);   /* at the main thread's exit: not the status expected */
}

static int32_t set_then_sys_exit(void *arg) {
    lc_tls_set(skip_key, arg);
    (void)lc_syscall1(SYS_exit, 0);
    return 0;
}

static void test_tls_destructor_skips_main_and_sys_exit(void) {
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&skip_key, count_skip));
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, set_then_sys_exit, (void *)1));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(atomic_load(&skip_calls), 0);

    lc_tls_set(skip_key, (void *)1);
    TEST_EXPECT_EXIT(0);
    lc_exit(0);
}

/* The keys a destructor key takes are the keys lc_tls_key_create gives. */
static void test_tls_key_create_with_destructor_runs_out_of_keys(void) {
    lc_tls_key key;
    int made = 0;
    while (made <= LC_TLS_MAX_KEYS &&
           lc_tls_key_create_with_destructor(&key, made % 2 ? count_value : NULL))
        made++;
    TEST_ASSERT_EQ(made, LC_TLS_MAX_KEYS);
    TEST_ASSERT(!lc_tls_key_create(&key));
}

#define LIVE_PAIRS   100
#define LIVE_THREADS 8

static _Atomic(uint32_t) live_seen;
static lc_barrier live_barrier;

static int32_t read_live_count(void *arg) {
    (void)arg;
    atomic_store(&live_seen, lc_thread_live_count());
    return 0;
}

static int32_t meet_at_barrier(void *arg) {
    (void)arg;
    lc_barrier_wait(&live_barrier);   /* all started */
    lc_barrier_wait(&live_barrier);   /* the main thread has read the count */
    return 0;
}

static void test_live_count_is_0_after_create_join_pairs(void) {
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    uint32_t wrong = 0;
    for (int i = 0; i < LIVE_PAIRS; i++) {
        atomic_store(&live_seen, 0);
        lc_thread t;
        TEST_REQUIRE_OK(lc_thread_create(&t, read_live_count, NULL));
        lc_thread_join(&t);
        if (atomic_load(&live_seen) != 1) wrong++;
    }
    TEST_ASSERT_EQ(wrong, 0u);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);

    lc_barrier_init(&live_barrier, LIVE_THREADS + 1);
    lc_thread threads[LIVE_THREADS];
    for (int i = 0; i < LIVE_THREADS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], meet_at_barrier, NULL));
    lc_barrier_wait(&live_barrier);
    TEST_ASSERT_EQ(lc_thread_live_count(), (uint32_t)LIVE_THREADS);
    lc_barrier_wait(&live_barrier);
    for (int i = 0; i < LIVE_THREADS; i++) lc_thread_join(&threads[i]);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

#define LIVE_RLIMIT_NPROC 6
#define LIVE_NOBODY       65534

/* A create whose clone fails takes its thread off the count again: with
 * an RLIMIT_NPROC of 0, which binds a process that is not root, clone
 * fails with EAGAIN. */
static void test_live_count_after_a_failed_create(void) {
    if (lc_kernel_getuid() == 0)
        TEST_REQUIRE(lc_kernel_setgid(LIVE_NOBODY) == 0 && lc_kernel_setuid(LIVE_NOBODY) == 0);
    uint64_t limit[2] = { 0, 0 };   /* struct rlimit: no new thread or process */
    TEST_REQUIRE(lc_syscall4(SYS_prlimit64, 0, LIVE_RLIMIT_NPROC, (int64_t)limit, 0) == 0);
    lc_thread t;
    lc_result r = lc_thread_create(&t, return_arg, NULL);
    TEST_ASSERT_EQ(r.error, LC_ERR_AGAIN);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    lc_thread_join(&t);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/*
 * The exit path blocks every signal before it gives the heap state back,
 * and takes the thread off the count only after that: the heap's fork
 * hook holds the heap's locks while a thread that allocated returns, so
 * the thread waits in lc_heap_thread_exit for heap_global_lock. Meanwhile
 * /proc shows the signals blocked in it, and the count still holds it.
 *
 * The signals checked are 1 to 31 but SIGKILL and SIGSTOP, which the kernel
 * never blocks, and SIGABRT, SIGBUS and SIGSEGV: under qemu-user, /proc
 * shows the mask of the emulator's host thread, which follows the guest's
 * but keeps those three, and 32 to 34, for the emulator's own use.
 */
extern void lc_heap_fork_prepare(void);
extern void lc_heap_fork_parent(void);

#define SIGNAL_BIT(n)  (1ull << ((n) - 1))
#define SIGNAL_KILL    9
#define SIGNAL_STOP    19
static const uint64_t exit_blocked =
    0x7fffffffull & ~(SIGNAL_BIT(SIGNAL_KILL) | SIGNAL_BIT(SIGNAL_STOP) | SIGNAL_BIT(LC_SIGABRT) |
                      SIGNAL_BIT(LC_SIGBUS) | SIGNAL_BIT(LC_SIGSEGV));

static _Atomic(int32_t) exiting_ready;
static _Atomic(int32_t) exiting_go;

static int32_t allocate_then_return(void *arg) {
    (void)arg;
    lc_result_ptr r = lc_heap_allocate(100);
    if (lc_ptr_is_ok(r)) lc_heap_free(r.value);
    atomic_store(&exiting_ready, 1);
    (void)lc_kernel_futex_wake((int32_t *)&exiting_ready, 1);
    while (atomic_load(&exiting_go) == 0) (void)lc_kernel_futex_wait((int32_t *)&exiting_go, 0);
    return 0;
}

/* The SigBlk mask of thread tid, from /proc/self/task/<tid>/status, or
 * false. Reads into the stack, as the caller holds the heap's locks. */
static bool read_blocked(int32_t tid, uint64_t *mask) {
    char path[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/task/");
    lc_format_add_signed(&f, tid);
    lc_format_add_text(&f, "/status");
    lc_format_finish(&f);
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    char text[4096];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text - 1);
    lc_kernel_close_file((int32_t)fd);
    if (n <= 0) return false;
    for (lc_sysret i = 0; i + 8 < n; i++) {
        if ((i == 0 || text[i - 1] == '\n') && lc_bytes_compare(text + i, "SigBlk:\t", 8) == 0) {
            uint64_t value = 0;
            for (i += 8; i < n && text[i] != '\n'; i++) {
                char c = text[i];
                value = value * 16 + (uint64_t)(c >= 'a' ? c - 'a' + 10 : c - '0');
            }
            *mask = value;
            return true;
        }
    }
    return false;
}

static void test_exit_path_blocks_signals_before_the_count_drops(void) {
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, allocate_then_return, NULL));
    while (atomic_load(&exiting_ready) == 0)
        (void)lc_kernel_futex_wait((int32_t *)&exiting_ready, 0);

    lc_heap_fork_prepare();
    atomic_store(&exiting_go, 1);
    (void)lc_kernel_futex_wake((int32_t *)&exiting_go, 1);
    uint64_t mask = 0;
    bool read = false;
    for (int64_t start = lc_time_start_timer(); lc_time_elapsed_milliseconds(start) < 5000;) {
        read = read_blocked(t.tid, &mask);
        if (read && (mask & exit_blocked) == exit_blocked) break;
        lc_timespec ms = { 0, 1000000 };
        (void)lc_kernel_sleep(&ms);
    }
    uint32_t live = lc_thread_live_count();
    lc_heap_fork_parent();

    TEST_ASSERT(read);
    TEST_ASSERT_EQ(mask & exit_blocked, exit_blocked);
    TEST_ASSERT_EQ(live, 1u);
    lc_thread_join(&t);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/*
 * lc_thread_fork_child sets the count to 0 and starts a new generation, as
 * in a fork's child, where only the forking thread lives. It is called here
 * while threads of the old generation live, which the child would not have:
 * neither the one that returns nor the one that ends itself with SYS_exit
 * takes the count below 0, at its exit or at its join, and a thread of the
 * new generation is counted as before.
 */
static _Atomic(int32_t) old_go;

static int32_t wait_for_go(void *arg) {
    while (atomic_load(&old_go) == 0) (void)lc_kernel_futex_wait((int32_t *)&old_go, 0);
    if (arg != NULL) (void)lc_syscall1(SYS_exit, 0);
    return 0;
}

static void test_fork_child_hook_starts_a_new_count(void) {
    lc_thread returns, ends_itself;
    TEST_REQUIRE_OK(lc_thread_create(&returns, wait_for_go, NULL));
    TEST_REQUIRE_OK(lc_thread_create(&ends_itself, wait_for_go, (void *)1));
    TEST_ASSERT_EQ(lc_thread_live_count(), 2u);

    lc_thread_fork_child();
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    atomic_store(&old_go, 1);
    (void)lc_kernel_futex_wake((int32_t *)&old_go, 2);
    wait_until_exited(&returns);
    wait_until_exited(&ends_itself);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    lc_thread_join(&returns);
    TEST_ASSERT_EQ(lc_thread_join_result(&ends_itself).error, LC_ERR_NODATA);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);

    atomic_store(&live_seen, 0);
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, read_live_count, NULL));
    lc_thread_join(&t);
    TEST_ASSERT_EQ(atomic_load(&live_seen), 1u);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/*
 * In the child of lc_kernel_fork, and of lc_kernel_clone without CLONE_VM,
 * where only the forking thread lives, the count is 0, as src/process.c's
 * child hook calls lc_thread_fork_child, and the child's own threads are
 * counted from there.
 */
static int child_counts(void *arg) {
    (void)arg;
    if (lc_thread_live_count() != 0) return 1;
    atomic_store(&live_seen, 0);
    lc_thread t;
    if (lc_is_err(lc_thread_create(&t, read_live_count, NULL))) return 2;
    lc_thread_join(&t);
    if (atomic_load(&live_seen) != 1) return 3;
    return lc_thread_live_count() == 0 ? 0 : 4;
}

static _Atomic(int32_t) fork_thread_up;

/* Say that the thread runs, then wait for the go: the parent forks only
 * once the thread has started, as qemu-user 8.2 hangs a child forked while
 * another thread is starting. */
static int32_t up_then_wait_for_go(void *arg) {
    atomic_store(&fork_thread_up, 1);
    return wait_for_go(arg);
}

static void test_live_count_in_a_fork_child(void) {
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, up_then_wait_for_go, NULL));
    TEST_ASSERT_EQ(lc_thread_live_count(), 1u);
    while (atomic_load(&fork_thread_up) == 0) (void)lc_syscall0(SYS_sched_yield);

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(child_counts(NULL));
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);

    size_t size = 64 * 1024;
    uint8_t *stack = lc_kernel_map_memory(NULL, size, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(stack != MAP_FAILED);
    pid = lc_kernel_clone(SIGCHLD, stack + size, child_counts, NULL);
    TEST_REQUIRE(pid > 0);
    status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);
    (void)lc_kernel_unmap_memory(stack, size);

    TEST_ASSERT_EQ(lc_thread_live_count(), 1u);
    atomic_store(&old_go, 1);
    (void)lc_kernel_futex_wake((int32_t *)&old_go, 1);
    lc_thread_join(&t);
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
}

/* ===== main ===== */

/* ===== The least stack, and the alternate signal stack beside it =====
 *
 * Each thread's mapping holds, from its lowest address, a guard page, the
 * thread's alternate signal stack, a guard page, the stack and the start
 * block. A page is told readable or not by a one-byte write from it to a
 * pipe, which fails with EFAULT at a guard instead of faulting.
 */

#include "../src/signal_internal.h"   /* lc_signal_stack_size */

/* The least stack is the larger of LC_THREAD_MIN_STACK_SIZE and twice
 * this machine's AT_MINSIGSTKSZ, or LC_THREAD_MIN_STACK_SIZE without it. */
static void test_least_stack_is_twice_the_signal_frame(void) {
    lc_result frame = lc_auxv_get(LC_AT_MINSIGSTKSZ);
    size_t least = LC_THREAD_MIN_STACK_SIZE;
    if (frame.error == 0 && 2 * (size_t)frame.value > least) least = 2 * (size_t)frame.value;
    TEST_ASSERT_EQ(lc_thread_min_stack_size(), least);
    TEST_ASSERT(lc_thread_min_stack_size() >= LC_THREAD_MIN_STACK_SIZE);
}

static lc_signal_stack own_signal_stack;
static lc_sysret own_signal_stack_read;

static int32_t read_own_signal_stack(void *arg) {
    (void)arg;
    own_signal_stack_read = lc_kernel_set_signal_stack(NULL, &own_signal_stack);
    return 0;
}

static bool page_readable(const int32_t fds[2], uintptr_t at) {
    if (lc_kernel_write_bytes(fds[1], (const void *)at, 1) != 1) return false;
    char byte;
    (void)lc_kernel_read_bytes(fds[0], &byte, 1);
    return true;
}

/* A thread of each create, at the least size, one that is no whole number
 * of pages, and the default, has its own alternate stack of
 * lc_signal_stack_size() bytes one page above the mapping's base, between
 * two guard pages, and above them a stack of at least the size asked, or
 * the least stack: neither the alternate stack nor its guard comes out of
 * the stack. */
static void test_thread_mapping_holds_its_signal_stack_and_guards(void) {
    int32_t fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(fds, O_CLOEXEC), 0);
    size_t page = lc_runtime_page_size();
    const size_t sizes[] = { 0, LC_THREAD_MIN_STACK_SIZE, 20001, 64 * 1024 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        own_signal_stack = (lc_signal_stack){ 0 };
        own_signal_stack_read = -1;
        lc_thread t;
        if (sizes[i] == 0)
            TEST_REQUIRE_OK(lc_thread_create(&t, read_own_signal_stack, NULL));
        else
            TEST_REQUIRE_OK(lc_thread_create_with_stack(&t, read_own_signal_stack, NULL, sizes[i]));
        uintptr_t base = (uintptr_t)t.stack_base, top = base + t.stack_size;
        while (atomic_load(&t.alive) != 0) lc_time_sleep_milliseconds(1);

        TEST_ASSERT_EQ(own_signal_stack_read, 0);
        TEST_ASSERT_EQ(own_signal_stack.flags, 0);
        TEST_ASSERT_EQ(own_signal_stack.size, lc_signal_stack_size());
        uintptr_t signal_low = (uintptr_t)own_signal_stack.base;
        uintptr_t signal_high = signal_low + own_signal_stack.size;
        TEST_ASSERT_EQ(signal_low, base + page);
        TEST_ASSERT(!page_readable(fds, base));
        TEST_ASSERT(page_readable(fds, signal_low));
        TEST_ASSERT(page_readable(fds, signal_high - page));
        TEST_ASSERT(!page_readable(fds, signal_high));
        TEST_ASSERT(page_readable(fds, signal_high + page));

        size_t asked = sizes[i] == 0 ? LC_DEFAULT_STACK_SIZE : sizes[i];
        size_t least = asked > lc_thread_min_stack_size() ? asked : lc_thread_min_stack_size();
        /* The stack, less the start block of at most 64 bytes at the top. */
        TEST_ASSERT(top - (signal_high + page) - 64 >= least);
        lc_thread_join(&t);
    }
    (void)lc_kernel_close_file(fds[0]);
    (void)lc_kernel_close_file(fds[1]);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */

    /* H1 regression — MUST be first: no main-thread heap allocation may
     * precede it, or the bootstrap race it targets cannot be observed. */
    TEST_RUN(test_tls_child_allocates_before_main);

    /* thread create/join */
    TEST_RUN(test_thread_create_join);
    TEST_RUN(test_thread_join_idempotent);

    /* multiple threads — atomic counter */
    TEST_RUN(test_multiple_threads_atomic);

    /* spinlock contention */
    TEST_RUN(test_spinlock_contention);

    /* spinlock try_acquire */
    TEST_RUN(test_spinlock_try_acquire);

    /* cross-thread heap free */
    TEST_RUN(test_cross_thread_heap_free);

    /* thread heap allocation */
    TEST_RUN(test_thread_heap_allocation);

    /* thread exit against remote frees and adoption */
    TEST_RUN(test_thread_exit_races_remote_frees);
    TEST_RUN(test_thread_adoption_races_remote_frees);

    /* thread results, TLS destructors and the live count */
    TEST_RUN(test_join_result_gives_the_return_value);
    TEST_RUN(test_join_result_of_a_handle_with_no_thread);
    TEST_RUN(test_join_result_of_a_thread_that_ended_itself);
    TEST_RUN(test_tls_destructor_runs_once_per_thread_that_set_its_key);
    TEST_RUN(test_tls_destructors_run_in_key_order_and_passes);
    TEST_RUN(test_tls_destructor_may_allocate_and_free);
    TEST_RUN(test_tls_destructor_skips_main_and_sys_exit);
    TEST_RUN(test_tls_key_create_with_destructor_runs_out_of_keys);
    TEST_RUN(test_live_count_is_0_after_create_join_pairs);
    TEST_RUN(test_live_count_after_a_failed_create);
    TEST_RUN(test_exit_path_blocks_signals_before_the_count_drops);
    TEST_RUN(test_fork_child_hook_starts_a_new_count);
    TEST_RUN(test_live_count_in_a_fork_child);

    /* the least stack, and the alternate signal stack beside it */
    TEST_RUN(test_least_stack_is_twice_the_signal_frame);
    TEST_RUN(test_thread_mapping_holds_its_signal_stack_and_guards);

    return test_main();
}
