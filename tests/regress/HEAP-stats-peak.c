/*
 * HEAP-stats-peak — the peak of the heap's statistics is never below what
 * is active.
 *
 * Fixed by 3.7. lc_heap_reallocate's two branches that grow a block in
 * place, small and large, added the growth to active_bytes but did not
 * raise peak_active_bytes, as the allocation's stat_track_alloc does
 * (src/heap.c), so lc_heap_get_stats could give a peak below what is
 * active. Now both raise it as an allocation does (stat_track_grow).
 *
 * The program runs the guard of the id in tests/heap_policy.h with the
 * gate on: after lc_heap_reset_stats, a block of 17 bytes grown in place
 * to 32, and one of 5000 grown in place to 8000, and fails when
 * active_bytes is then above peak_active_bytes (3.7's bound). Before the
 * fix by 15 and 3000 bytes, with it by 0. Without LC_STATS, as in release
 * and tiny, the heap keeps no statistics and both read 0, so it passes
 * there; the growth in place is still checked.
 */

#define POLICY_GATE_STATS_PEAK 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_stats_peak);
    return test_main();
}
