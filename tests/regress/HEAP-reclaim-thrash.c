/*
 * HEAP-reclaim-thrash — an alloc/free loop does not fault in a page at
 * each pair.
 *
 * The owner's free that emptied a page gave the page back to its segment
 * at once, with MADV_DONTNEED under heap_global_lock, unless it was the
 * only page of its size class (maybe_reclaim_page, src/heap.c). So with
 * any other page of the class beside it, one full page held was enough,
 * every alloc/free pair of the class took a fresh page, faulted it in,
 * emptied it and gave it back: a fault, a madvise and two rounds of the
 * global lock a pair, and with threads doing it at once, each pair waited
 * for the others' madvise. 3.2 kept the head page of each class, which
 * fixed e2's case but not the batch loop's, whose emptied page is not the
 * head. 3.4 fixed the rest: a page that empties where it is not the head
 * joins its class's reserve, at most two pages, and goes back to its
 * segment only after LC_HEAP_PURGE_OPS allocations and frees of its owner
 * (4096) have not taken it back; and no mmap, munmap or madvise of the
 * heap is made under one of its locks.
 *
 * The program runs the four guards of the id in tests/heap_policy.h with
 * the gate on: each counts the minor faults of /proc/self/stat over its
 * pairs, and fails at 0.01 a pair or more (3.4's bound).
 *
 *   test_reclaim_thrash_one_full_page  e2_thrash: a full page of 48 B
 *       blocks held, 20,000 pairs of 48 B. Before the fix 1.0000 a pair.
 *   test_reclaim_thrash_live_counts    v5_thrash_trigger: 0 to 4096
 *       blocks held; each whole number of pages, 1024 to 4096, makes it
 *       1.0000 a pair before the fix.
 *   test_reclaim_thrash_batch          the two-page batch loop of
 *       examples/bench_heap.c: 256 blocks of 256 B, a page and 52 blocks,
 *       freed in order. Before 3.2 0.0625 a pair, a whole 64 KiB page
 *       a batch; 0.0156 to 0.0195 after 3.2, and 0 after 3.4.
 *   test_reclaim_thrash_threads        e13_mt's thrash mode: as many
 *       threads as CPUs, up to 8, each with a full page held. Before the
 *       fix 1.0000 a pair; it also prints how much longer a pair takes
 *       than with one thread, which 3.4 bounds at 2x but no test gates.
 *
 * Under qemu-user the fault counts of /proc/self/stat are the emulator's,
 * all 0, so each test skips.
 */

#define POLICY_GATE_RECLAIM_THRASH 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN(test_reclaim_thrash_one_full_page);
    TEST_RUN(test_reclaim_thrash_live_counts);
    TEST_RUN(test_reclaim_thrash_batch);
    TEST_RUN(test_reclaim_thrash_threads);
    return test_main();
}
