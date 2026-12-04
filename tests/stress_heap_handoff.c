/*
 * stress_heap_handoff — blocks handed from thread to thread, from the
 * review's e16_mt_stress, as a lifecycle program of ninja torture.
 *
 * Two producers allocate blocks of mixed sizes, from 1 byte to 100,000,
 * small classes and the large path both, and fill each with a tag of the
 * producer and the size. They free half themselves after checking the tag,
 * and hand the other half, through slots, to one of two consumers, which
 * checks the tag and frees the block: a remote free, into a page of the
 * producer's or, once the producer has exited, into an abandoned one. A
 * slot holds the block's address with the index of its size in the low
 * four bits, which a block's 16-byte alignment leaves free.
 *
 * test_handoff_passes runs PASSES passes of this in one process, each with
 * threads of its own, and checks, besides every tag and that every handed
 * block was freed:
 *
 *   - the blocks in use after each pass, from the heap's statistics where
 *     the library keeps them (LC_STATS), and the debug heap's count of
 *     pages in use, against the start: the exited threads' pages all came
 *     back;
 *   - the 3.1 guards of tests/heap_policy.h that apply, as lines of their
 *     format: VmRSS and the mappings after the last pass against after the
 *     first, so that a pass that leaves memory behind shows, within
 *     HEAP-thread-exit-leak's bounds of 1 MiB and 4 mappings and what the
 *     large cache may hold besides; and VmRSS after the first pass against
 *     the start (HEAP-large-retention's bound, 64 MiB), as the large
 *     blocks went through the large cache.
 *
 * The large cache keeps up to 16 freed large mappings (<lightc/heap.h>),
 * and the blocks of 5000, 20,000 and 100,000 bytes leave it holding other
 * mappings after each pass, up to 16 more lines of /proc/self/maps and
 * 16 resident mappings of up to 100 KiB, 1600 KiB, which the two bounds
 * from the first pass allow for. A thread whose exit left its heap local,
 * a mapping, or its stack behind would add at least 28 mappings over the
 * seven passes after the first, and one that left its pages, 64 KiB for
 * each of its size classes, megabytes of VmRSS.
 *
 * Under qemu-user VmRSS is the emulator's, and its guards say so and are
 * left out; the rest runs. The test takes about a second in release, 8 to
 * 10 s in debug, on 4 CPUs or 2, and 30 s under qemu-user, so it has a
 * limit of its own.
 */

#include "test.h"
#include "torture.h"
#include "heap_policy.h"
#include <lightc/heap.h>
#include <lightc/string.h>
#include <lightc/thread.h>
#include <stdatomic.h>

#define PRODUCERS   2
#define CONSUMERS   2
#define SLOTS       256
#define ROUNDS      20000           /* blocks each producer allocates in a pass */
#define PASSES      8
#define TEST_LIMIT_MS 120000        /* well above the eight passes on 2 CPUs, and under qemu-user */

#define RSS_SLACK_KB  1024          /* HEAP-thread-exit-leak's bounds, from the first pass to the last */
#define MAPS_SLACK    4
#define CACHE_MAPS    16            /* what the large cache may hold besides: its mappings */
#define CACHE_KB      (16 * 100)    /* and their resident size, 16 of up to 100 KiB */
#define SPIKE_KB      (64 * 1024)   /* HEAP-large-retention's bound, from the start */

static const size_t sizes[] = { 1, 8, 24, 40, 100, 300, 1000, 3000, 4080, 5000, 20000, 100000 };
#define SIZE_COUNT (sizeof sizes / sizeof sizes[0])

static _Atomic(uintptr_t) slots[PRODUCERS][CONSUMERS][SLOTS];
static _Atomic(int32_t)  producers_done;
static _Atomic(uint64_t) bad, handed, consumed, failed_allocations;

static uint8_t tag_of(uint32_t producer, uint32_t size_index) {
    return (uint8_t)(0x40 + producer * 16 + size_index);
}

/* Whether every byte of the block holds the tag: all of a block of up to
 * 4 KiB, and of a larger one its first and last 64 bytes and one in 251. */
static bool tagged(const uint8_t *p, size_t size, uint8_t tag) {
    if (size <= 4096) {
        for (size_t k = 0; k < size; k++)
            if (p[k] != tag) return false;
        return true;
    }
    for (size_t k = 0; k < 64; k++)
        if (p[k] != tag || p[size - 1 - k] != tag) return false;
    for (size_t k = 64; k < size; k += 251)
        if (p[k] != tag) return false;
    return true;
}

static int32_t producer(void *arg) {
    uint32_t id = (uint32_t)(uintptr_t)arg;
    uint64_t seed = 0x9E3779B97F4A7C15ull * (id + 1) + (uint64_t)lc_time_now_ns(LC_CLOCK_MONOTONIC);
    for (int round = 0; round < ROUNDS; round++) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        uint32_t index = (uint32_t)(seed % SIZE_COUNT);
        size_t size = sizes[index];
        lc_result_ptr r = lc_heap_allocate(size);
        if (lc_ptr_is_err(r)) {
            atomic_fetch_add(&failed_allocations, 1);
            continue;
        }
        uint8_t *p = r.value;
        uint8_t tag = tag_of(id, index);
        lc_bytes_fill(p, tag, size);
        if ((uintptr_t)p & 15) atomic_fetch_add(&bad, 1);
        if (seed & 0x100) {
            if (!tagged(p, size, tag)) atomic_fetch_add(&bad, 1);
            lc_heap_free(p);
            continue;
        }
        uint32_t to = (uint32_t)(seed >> 9) % CONSUMERS;
        uint32_t k = (uint32_t)(seed >> 20) % SLOTS;
        for (uint32_t tries = 0;; tries++) {
            uintptr_t empty = 0;
            if (atomic_compare_exchange_weak(&slots[id][to][k], &empty, (uintptr_t)p | index)) break;
            k = (k + 1) % SLOTS;
            if (tries % SLOTS == SLOTS - 1) (void)lc_syscall0(SYS_sched_yield);
        }
        atomic_fetch_add(&handed, 1);
    }
    atomic_fetch_add(&producers_done, 1);
    return 0;
}

static int32_t consumer(void *arg) {
    uint32_t id = (uint32_t)(uintptr_t)arg;
    for (;;) {
        bool got = false;
        for (uint32_t from = 0; from < PRODUCERS; from++) {
            for (uint32_t k = 0; k < SLOTS; k++) {
                uintptr_t v = atomic_exchange(&slots[from][id][k], 0);
                if (v == 0) continue;
                got = true;
                uint32_t index = (uint32_t)(v & 15);
                uint8_t *p = (uint8_t *)(v & ~(uintptr_t)15);
                if (index >= SIZE_COUNT || !tagged(p, sizes[index], tag_of(from, index)))
                    atomic_fetch_add(&bad, 1);
                lc_heap_free(p);
                atomic_fetch_add(&consumed, 1);
            }
        }
        if (got) continue;
        if (atomic_load(&producers_done) == PRODUCERS) {
            bool any = false;
            for (uint32_t from = 0; from < PRODUCERS; from++)
                for (uint32_t k = 0; k < SLOTS; k++)
                    if (atomic_load(&slots[from][id][k]) != 0) any = true;
            if (!any) return 0;
        }
        (void)lc_syscall0(SYS_sched_yield);
    }
}

/* One pass: the four threads, from start to join. */
static bool one_pass(void) {
    atomic_store(&producers_done, 0);
    lc_thread p[PRODUCERS], c[CONSUMERS];
    for (uint32_t i = 0; i < CONSUMERS; i++)
        if (lc_is_err(lc_thread_create(&c[i], consumer, (void *)(uintptr_t)i))) return false;
    for (uint32_t i = 0; i < PRODUCERS; i++)
        if (lc_is_err(lc_thread_create(&p[i], producer, (void *)(uintptr_t)i))) return false;
    for (uint32_t i = 0; i < PRODUCERS; i++) lc_thread_join(&p[i]);
    for (uint32_t i = 0; i < CONSUMERS; i++) lc_thread_join(&c[i]);
    return true;
}

/* The debug heap's count of pages in use, where the library has it. */
[[gnu::weak]] extern _Atomic(int64_t) lc_heap_debug_pages_in_use;

static int64_t pages_in_use(void) {
    return &lc_heap_debug_pages_in_use != NULL
        ? atomic_load_explicit(&lc_heap_debug_pages_in_use, memory_order_relaxed) : 0;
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

static void test_handoff_passes(void) {
    policy_footprint start, first, last;
    TEST_REQUIRE(policy_measure(&start));
    int64_t pages = pages_in_use();
    uint64_t blocks = blocks_in_use();
    int64_t maps_first = 0;
    int64_t begun = lc_time_start_timer();
    for (int pass = 1; pass <= PASSES; pass++) {
        TEST_REQUIRE(one_pass());
        TEST_ASSERT_EQ(pages_in_use(), pages);
        if (LC_STATS) TEST_ASSERT_EQ(blocks_in_use(), blocks);
        if (pass == 1) {
            TEST_REQUIRE(policy_measure(&first));
            maps_first = mapping_count();
        }
    }
    int64_t ms = lc_time_elapsed_milliseconds(begun);
    TEST_REQUIRE(policy_measure(&last));
    int64_t maps_last = mapping_count();

    _test_print_text("  ");
    lc_print_signed(TEST_FD, PASSES);
    _test_print_text(" passes in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms: ");
    lc_print_unsigned(TEST_FD, atomic_load(&handed));
    _test_print_text(" blocks handed, ");
    lc_print_unsigned(TEST_FD, atomic_load(&consumed));
    _test_print_text(" freed by a consumer, ");
    lc_print_unsigned(TEST_FD, atomic_load(&bad));
    _test_print_text(" with a wrong tag or alignment; VmRSS ");
    lc_print_signed(TEST_FD, start.rss_kb);
    _test_print_text(" kB at the start, ");
    lc_print_signed(TEST_FD, first.rss_kb);
    _test_print_text(" after the first pass, ");
    lc_print_signed(TEST_FD, last.rss_kb);
    _test_print_text(" after the last; mappings ");
    lc_print_signed(TEST_FD, maps_first);
    _test_print_text(" and ");
    lc_print_signed(TEST_FD, maps_last);
    lc_print_newline(TEST_FD);

    TEST_ASSERT_EQ(atomic_load(&bad), (uint64_t)0);
    TEST_ASSERT_EQ(atomic_load(&failed_allocations), (uint64_t)0);
    TEST_ASSERT_EQ(atomic_load(&consumed), atomic_load(&handed));
    TEST_ASSERT(atomic_load(&handed) > (uint64_t)PASSES * PRODUCERS * ROUNDS / 4);

    policy_begin("HEAP-thread-exit-leak", "handoff-maps");
    lc_print_signed(TEST_FD, maps_last - maps_first);
    _test_print_text(" mappings from the first pass to the last");
    POLICY_VERDICT(1, maps_first > 0 && maps_last - maps_first <= MAPS_SLACK + CACHE_MAPS,
                   "<= 4, and 16 of the large cache", "2.6");
    if (!policy_rss_is_the_programs(&last)) {
        policy_not_measured("HEAP-thread-exit-leak", "handoff-rss", POLICY_NO_RSS);
        policy_not_measured("HEAP-large-retention", "handoff-spike", POLICY_NO_RSS);
        return;
    }
    policy_begin("HEAP-thread-exit-leak", "handoff-rss");
    lc_print_signed(TEST_FD, last.rss_kb - first.rss_kb);
    _test_print_text(" kB of VmRSS from the first pass to the last");
    POLICY_VERDICT(1, last.rss_kb - first.rss_kb <= RSS_SLACK_KB + CACHE_KB,
                   "<= 1024 kB, and 1600 kB of the large cache", "2.6");
    policy_begin("HEAP-large-retention", "handoff-spike");
    lc_print_signed(TEST_FD, first.rss_kb - start.rss_kb);
    _test_print_text(" kB of VmRSS after the first pass, above the start");
    POLICY_VERDICT(1, first.rss_kb - start.rss_kb < SPIKE_KB, "< 65536 kB, 64 MiB", "3.6");
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TORTURE_PASSES(torture_seconds(0)) {
        TEST_RUN_TIMEOUT(test_handoff_passes, TEST_LIMIT_MS);
    }
    return test_main();
}
