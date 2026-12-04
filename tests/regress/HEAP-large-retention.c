/*
 * HEAP-large-retention — freed large blocks do not stay resident for the
 * life of the process.
 *
 * Fixed by 3.6. lc_heap_free put a freed large mapping in the cache, up
 * to 16 of any size, resident, and when the cache was full evicted the
 * smallest (src/heap.c). A buffer grown by doubling left each of its old
 * mappings there, and a spike left its own: the memory never went back to
 * the kernel. Now the free of a mapping over 32 MiB unmaps it, and a free
 * that would take the cache past 16 entries or 64 MiB evicts its oldest
 * entries until the freed mapping fits.
 *
 * The program runs the guards of the id in tests/heap_policy.h with the
 * gate on, each in a process of its own. Each measures VmRSS after its
 * buffer is freed, with nothing live, and fails at 64 MiB or more above
 * the start (3.6's bound).
 *
 *   test_large_retention_doubling  v1_cache_clean's doubling from 8 KiB to
 *       512 MiB, touched at each size: before the fix 1,048,624 kB above;
 *       with it about 32,800 kB, the twelve old mappings of 8 KiB to
 *       16 MiB that the cache keeps.
 *   test_large_retention_spike     a 256 MiB block, touched and freed:
 *       before the fix 262,148 kB above, with it 0 to 4 kB.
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
