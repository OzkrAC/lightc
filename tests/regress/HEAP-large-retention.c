/*
 * HEAP-large-retention — freed large blocks do not stay resident for the
 * life of the process.
 *
 * Pending until 3.6 fixes it. lc_heap_free puts a freed large mapping in
 * the cache, up to 16 of any size, resident, and when the cache is full
 * evicts the smallest (src/heap.c). A buffer grown by doubling leaves
 * each of its old mappings there, and a spike leaves its own: the memory
 * never goes back to the kernel.
 *
 * The program runs the guards of the id in tests/heap_policy.h with the
 * gate on, each in a process of its own. Each measures VmRSS after its
 * buffer is freed, with nothing live, and fails at 64 MiB or more above
 * the start (3.6's bound).
 *
 *   test_large_retention_doubling  v1_cache_clean's doubling from 8 KiB to
 *       512 MiB, touched at each size: before the fix 1,048,624 kB above.
 *   test_large_retention_spike     a 256 MiB block, touched and freed:
 *       before the fix 262,148 kB above.
 *
 * Under qemu-user VmRSS is not the program's, so both tests skip.
 */

#define POLICY_GATE_LARGE_RETENTION 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_large_retention_doubling);
    TEST_RUN(test_large_retention_spike);
    return test_main();
}
