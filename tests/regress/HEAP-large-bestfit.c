/*
 * HEAP-large-bestfit — a large request does not take a cached mapping far
 * larger than it needs.
 *
 * Fixed by 3.6. The cache of freed large mappings handed a request the
 * smallest one that was at least as large, however much larger
 * (lc_heap_allocate's large path, src/heap.c). After a 256 MiB block was
 * freed, a 5000-byte request took its mapping, and the next 256 MiB
 * request mapped a second one: 512 MiB resident for 256 MiB live, until
 * the 5000 bytes were freed (v1_cache_clean). Now a request takes a
 * cached mapping only when it has at most twice the pages the request
 * needs, and the free of a mapping over 32 MiB unmaps it.
 *
 * The program runs the guard of the id in tests/heap_policy.h with the
 * gate on. It tells by its address which mapping a 5000-byte request, of
 * 2 pages, gets from a cache that holds a 5-page mapping, then from one
 * that holds a 256 MiB mapping, and fails when that is over 2x its pages
 * (3.6's bound): before the fix 5 pages, 2.50x, and 65537, 32768.50x;
 * with it 2 pages, a fresh mapping, both times. It also fails when VmRSS
 * with 256 MiB and 5000 B live is more than 320 MiB above the start:
 * before the fix 524,300 kB, with it 262,160 kB.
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
