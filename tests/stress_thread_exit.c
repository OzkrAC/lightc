/*
 * stress_thread_exit — threads that allocate and exit, by the thousand,
 * from the review's e4_thread_leak, as a lifecycle program of ninja
 * torture.
 *
 * Two cyclers each start a worker, join it and start the next, CYCLES
 * times, so that two workers start, allocate and exit at once, beside the
 * two cyclers. Workers take turns in three kinds:
 *
 *   - clean: allocates 64 blocks of each of five small classes and a large
 *     block, fills them, frees them all, and returns;
 *   - result: also leaves two blocks, a small one and a large one, that
 *     the cycler frees after the join, so the small one's free goes into a
 *     page of a thread that has exited;
 *   - destructor: sets a TLS key whose destructor frees a block the worker
 *     allocated, which runs at the worker's exit, before its heap state is
 *     given back.
 *
 * test_thread_cycles runs a first round of cycles, which sets the heap up,
 * then the rest, and checks, after each round's threads are joined, that
 * no thread of lc_thread_create is counted live (lc_thread_live_count),
 * that every block allocated was freed where the library keeps statistics
 * (LC_STATS), and every destructor ran; and, as the guards of
 * HEAP-thread-exit-leak in the 3.1 format of tests/heap_policy.h, that the
 * mappings and VmRSS after the last round are within 4 mappings and 1 MiB
 * of after the first, so that an exit that leaves anything behind shows.
 *
 * Under qemu-user VmRSS is the emulator's: that guard says so and is left
 * out, and the mapping guard, which counts the guest's own mappings, runs.
 */

#include "test.h"
#include "torture.h"
#include "heap_policy.h"
#include "../src/thread_internal.h"   /* lc_thread_live_count */
#include <lightc/heap.h>
#include <lightc/string.h>
#include <lightc/thread.h>
#include <stdatomic.h>

#define CYCLERS       2
#define WARM_CYCLES   200     /* each cycler's in the first round */
#define CYCLES        1000    /* each cycler's in the second */
#define TEST_LIMIT_MS 60000   /* well above the test on 2 CPUs, and under qemu-user */
#define RSS_SLACK_KB  1024    /* HEAP-thread-exit-leak's bounds */
#define MAPS_SLACK    4
#define LARGE_SIZE    100000

static const size_t small_sizes[] = { 24, 100, 300, 1000, 3000 };
#define SMALL_KINDS (sizeof small_sizes / sizeof small_sizes[0])

enum { CLEAN, RESULT, DESTRUCTOR, KINDS };

typedef struct {
    uint32_t kind;
    void *small;      /* RESULT: what the cycler frees after the join */
    void *large;
} job;

static lc_tls_key destructor_key;
static _Atomic(uint64_t) destructors_run, destructors_set, bad, failed;

static void free_at_exit(void *block) {
    if (((uint8_t *)block)[0] != 0x5d) atomic_fetch_add(&bad, 1);
    lc_heap_free(block);
    atomic_fetch_add(&destructors_run, 1);
}

static void *allocate_filled(size_t size, uint8_t fill) {
    lc_result_ptr r = lc_heap_allocate(size);
    if (lc_ptr_is_err(r)) {
        atomic_fetch_add(&failed, 1);
        return NULL;
    }
    lc_bytes_fill(r.value, fill, size);
    return r.value;
}

static int32_t worker(void *arg) {
    job *j = arg;
    for (uint32_t s = 0; s < SMALL_KINDS; s++) {
        void *v[64];
        for (int i = 0; i < 64; i++) v[i] = allocate_filled(small_sizes[s], (uint8_t)(i + 1));
        for (int i = 0; i < 64; i++) {
            const uint8_t *p = v[i];
            if (p != NULL && (p[0] != (uint8_t)(i + 1) || p[small_sizes[s] - 1] != (uint8_t)(i + 1)))
                atomic_fetch_add(&bad, 1);
            lc_heap_free(v[i]);
        }
    }
    void *large = allocate_filled(LARGE_SIZE, 0x3c);
    if (j->kind == RESULT) {
        j->small = allocate_filled(200, 0x7e);
        j->large = large;
        return 0;
    }
    lc_heap_free(large);
    if (j->kind == DESTRUCTOR) {
        void *block = allocate_filled(48, 0x5d);
        if (block != NULL) {
            lc_tls_set(destructor_key, block);
            atomic_fetch_add(&destructors_set, 1);
        }
    }
    return 0;
}

static int32_t cycler(void *arg) {
    uint32_t cycles = (uint32_t)(uintptr_t)arg;
    for (uint32_t k = 0; k < cycles; k++) {
        job j = { .kind = k % KINDS };
        lc_thread t;
        if (lc_is_err(lc_thread_create(&t, worker, &j))) {
            atomic_fetch_add(&failed, 1);
            continue;
        }
        lc_thread_join(&t);
        if (j.kind == RESULT) {
            const uint8_t *s = j.small, *l = j.large;
            if (s != NULL && (s[0] != 0x7e || s[199] != 0x7e)) atomic_fetch_add(&bad, 1);
            if (l != NULL && (l[0] != 0x3c || l[LARGE_SIZE - 1] != 0x3c)) atomic_fetch_add(&bad, 1);
            lc_heap_free(j.small);   /* into a page of a thread that has exited */
            lc_heap_free(j.large);
        }
    }
    return 0;
}

/* One round: CYCLERS cyclers of `cycles` cycles each, started and joined. */
static bool cycle_round(uint32_t cycles) {
    lc_thread c[CYCLERS];
    uint32_t made = 0;
    while (made < CYCLERS && lc_is_ok(lc_thread_create(&c[made], cycler, (void *)(uintptr_t)cycles)))
        made++;
    for (uint32_t i = 0; i < made; i++) lc_thread_join(&c[i]);
    return made == CYCLERS;
}

static uint64_t blocks_in_use(void) {
    lc_heap_stats stats;
    lc_heap_get_stats(&stats);
    return stats.active_allocations;
}

/* The lines of /proc/self/maps, or -1. */
static int64_t mapping_count(void) {
    if (policy_read_proc("/proc/self/maps") < 0) return -1;
    int64_t lines = 0;
    for (const char *c = policy_proc_text; *c != '\0'; c++)
        if (*c == '\n') lines++;
    return lines;
}

static void test_thread_cycles(void) {
    TEST_REQUIRE(lc_tls_key_create_with_destructor(&destructor_key, free_at_exit));
    uint64_t blocks = blocks_in_use();
    int64_t begun = lc_time_start_timer();

    TEST_REQUIRE(cycle_round(WARM_CYCLES));
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    if (LC_STATS) TEST_ASSERT_EQ(blocks_in_use(), blocks);
    policy_footprint first, last;
    TEST_REQUIRE(policy_measure(&first));
    int64_t maps_first = mapping_count();

    TEST_REQUIRE(cycle_round(CYCLES));
    TEST_ASSERT_EQ(lc_thread_live_count(), 0u);
    if (LC_STATS) TEST_ASSERT_EQ(blocks_in_use(), blocks);
    TEST_REQUIRE(policy_measure(&last));
    int64_t maps_last = mapping_count();
    int64_t ms = lc_time_elapsed_milliseconds(begun);

    _test_print_text("  ");
    lc_print_signed(TEST_FD, CYCLERS * (WARM_CYCLES + CYCLES));
    _test_print_text(" workers started, allocated and joined in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms, two at a time; ");
    lc_print_unsigned(TEST_FD, atomic_load(&destructors_run));
    _test_print_text(" destructors run of ");
    lc_print_unsigned(TEST_FD, atomic_load(&destructors_set));
    _test_print_text("; VmRSS ");
    lc_print_signed(TEST_FD, first.rss_kb);
    _test_print_text(" kB after the first round, ");
    lc_print_signed(TEST_FD, last.rss_kb);
    _test_print_text(" after the last; mappings ");
    lc_print_signed(TEST_FD, maps_first);
    _test_print_text(" and ");
    lc_print_signed(TEST_FD, maps_last);
    lc_print_newline(TEST_FD);

    TEST_ASSERT_EQ(atomic_load(&bad), (uint64_t)0);
    TEST_ASSERT_EQ(atomic_load(&failed), (uint64_t)0);
    TEST_ASSERT_EQ(atomic_load(&destructors_run), atomic_load(&destructors_set));
    TEST_ASSERT(atomic_load(&destructors_set) > 0);

    policy_begin("HEAP-thread-exit-leak", "cycles-maps");
    lc_print_signed(TEST_FD, maps_last - maps_first);
    _test_print_text(" mappings from the first round to the last");
    POLICY_VERDICT(1, maps_first > 0 && maps_last - maps_first <= MAPS_SLACK, "<= 4", "2.6");
    if (!policy_rss_is_the_programs(&last)) {
        policy_not_measured("HEAP-thread-exit-leak", "cycles-rss", POLICY_NO_RSS);
        return;
    }
    policy_begin("HEAP-thread-exit-leak", "cycles-rss");
    lc_print_signed(TEST_FD, last.rss_kb - first.rss_kb);
    _test_print_text(" kB of VmRSS from the first round to the last");
    POLICY_VERDICT(1, last.rss_kb - first.rss_kb <= RSS_SLACK_KB, "<= 1024 kB", "2.6");
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TORTURE_PASSES(torture_seconds(0)) {
        TEST_RUN_TIMEOUT(test_thread_cycles, TEST_LIMIT_MS);
    }
    return test_main();
}
