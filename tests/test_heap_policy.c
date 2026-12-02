/*
 * test_heap_policy.c — the heap policy guards of tests/heap_policy.h.
 *
 * It runs every guard: one or more for each heap defect of Phase 3, which
 * measure the symptom of the defect's repro and print it on a line of
 * "guard ID CASE: ..." with the bound that the item that fixes the id must
 * meet. While an id is open its guards report and pass, whatever they
 * measure, so ninja test prints every value in each CI job, on x86_64 and
 * native arm64 alike, without failing on them; the item that fixes an id
 * turns its gate on in tests/heap_policy.h, and from then on its guards
 * fail outside their bounds. tests/heap_policy.h says how they measure,
 * and what the values depend on.
 *
 * Each guard runs in a process of its own, as each test of a suite does,
 * so none sees the heap another left: the large-block guards above all,
 * which leave hundreds of MiB in the cache while their defects are there.
 * Under qemu-user the fault and VmRSS guards cannot measure, say so, and
 * pass without their work.
 */

#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */

    /* HEAP-reclaim-thrash: minor faults per alloc/free pair (3.4). */
    TEST_RUN(test_reclaim_thrash_one_full_page);
    TEST_RUN(test_reclaim_thrash_live_counts);
    TEST_RUN(test_reclaim_thrash_batch);
    TEST_RUN(test_reclaim_thrash_threads);

    /* HEAP-fifo-walk: pages visited per allocation (3.5). FIFO_LIMIT_MS
     * says why these take a limit of their own. */
    TEST_RUN_TIMEOUT(test_fifo_walk_lifo, FIFO_LIMIT_MS);
    TEST_RUN_TIMEOUT(test_fifo_walk_fifo, FIFO_LIMIT_MS);
    TEST_RUN_TIMEOUT(test_fifo_walk_random, FIFO_LIMIT_MS);

    /* HEAP-fifo-walk: FIFO's time a pair, over a long window (3.5),
     * which gates nothing. */
    TEST_RUN_TIMEOUT(test_fifo_walk_time, FIFO_LIMIT_MS);

    /* HEAP-large-bestfit: the mapping a small large block gets (3.6). */
    TEST_RUN(test_large_bestfit);

    /* HEAP-large-retention: VmRSS after a doubling and a spike (3.6). */
    TEST_RUN(test_large_retention_doubling);
    TEST_RUN(test_large_retention_spike);

    /* HEAP-large-shrink: VmRSS after a large shrink (3.7). */
    TEST_RUN(test_large_shrink);

    /* HEAP-stats-peak: the peak after growth in place (3.7). */
    TEST_RUN(test_stats_peak);

    return test_main();
}
