/*
 * HEAP-large-bestfit — a large request does not take a cached mapping far
 * larger than it needs.
 *
 * Pending until 3.6 fixes it. The cache of freed large mappings hands a
 * request the smallest one that is at least as large, however much larger
 * (lc_heap_allocate's large path, src/heap.c). After a 256 MiB block is
 * freed, a 5000-byte request takes its mapping, and the next 256 MiB
 * request maps a second one: 512 MiB resident for 256 MiB live, until the
 * 5000 bytes are freed (v1_cache_clean).
 *
 * The program runs the guard of the id in tests/heap_policy.h with the
 * gate on. It tells by its address which mapping a 5000-byte request, of
 * 2 pages, gets from a cache that holds a 5-page mapping, then from one
 * that holds a 256 MiB mapping, and fails when that is over 2x its pages
 * (3.6's bound): before the fix 5 pages, 2.50x, and 65537, 32768.50x. It
 * also fails when VmRSS with 256 MiB and 5000 B live is more than 320 MiB
 * above the start: before the fix 524,300 kB.
 *
 * Under qemu-user VmRSS is not the program's, and the VmRSS check says so
 * and is left out; the mappings are told apart there too.
 */

#define POLICY_GATE_LARGE_BESTFIT 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_large_bestfit);
    return test_main();
}
