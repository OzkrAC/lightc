/*
 * HEAP-fifo-walk — an allocation does not walk every full page of its
 * size class.
 *
 * Pending until 3.5 fixes it. An allocation walks its thread's list of
 * pages of the class from the head, draining each page's remote frees,
 * until it finds one with a free block (lc_heap_allocate, src/heap.c);
 * a page that fills stays on the list, and a fresh page goes at the head.
 * When blocks are freed oldest first, as a queue or a sliding window
 * frees them, the free block is on the oldest page, at the tail, so each
 * allocation walks every full page before it: O(pages) a pair, 200 times
 * slower at 1M live blocks than at 1k (e3_fifo).
 *
 * The program runs the guards of the id in tests/heap_policy.h with the
 * gate on: each counts the pages the heap's list walks visit, with the
 * debug heap's lc_heap_debug_pages_visited, over 6000 free/allocate pairs
 * at 1k, 100k and 1M live blocks of 48 B and 200k of 200 B, and fails
 * above 2 pages visited per allocation at 1M live (3.5's bound).
 *
 *   test_fifo_walk_fifo    the oldest block freed: before the fix 901.69
 *       pages per allocation at 1M live, 89.87 at 100k.
 *   test_fifo_walk_random  a block of a fixed xorshift sequence: before
 *       the fix 418.23 at 1M live.
 *
 * They print the time of a pair too, and FIFO's at 100k and 1M against
 * 1k, which 3.5 bounds at 2x; no test gates on a time. The counter is only
 * in a library built with LC_HEAP_DEBUG, which is on without NDEBUG: in
 * release and tiny the tests print the times and that the pages were not
 * counted, and pass, as the native arm64 release job fails on a skip. The
 * debug, ubsan and faultinject builds check them, and fail when the
 * library has no counter, as one from before 3.1.
 */

#define POLICY_GATE_FIFO_WALK 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    /* FIFO_LIMIT_MS says why these take a limit of their own. */
    TEST_RUN_TIMEOUT(test_fifo_walk_fifo, FIFO_LIMIT_MS);
    TEST_RUN_TIMEOUT(test_fifo_walk_random, FIFO_LIMIT_MS);
    return test_main();
}
