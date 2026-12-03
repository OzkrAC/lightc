/*
 * HEAP-large-shrink — a large block shrunk in place gives back its tail.
 *
 * Fixed by 3.7. lc_heap_reallocate shrank a large block to a size that is
 * still large in place, by its header's size alone, and kept the whole
 * mapping (src/heap.c): a 512 MiB buffer shrunk to 8 KiB kept 512 MiB
 * mapped and resident (v3_shrink). Now a shrink in place unmaps the tail
 * of the mapping that the block no longer needs, in whole pages of the
 * kernel's, when that tail is at least 64 KiB or a quarter of the
 * mapping, and records the pages that stay in the block's prefix, which
 * its free and the large-block cache go by.
 *
 * The program runs the guard of the id in tests/heap_policy.h with the
 * gate on: a 512 MiB block, touched, shrunk to 8 KiB, which must keep its
 * first and last bytes, and VmRSS after the shrink within 1 MiB of the
 * start (3.7's bound): before the fix 524,292 kB above, with it about
 * 12 kB. The size of the program's mappings must be within 1 MiB of the
 * start too: before the fix 524,292 kB above, with it 12 kB.
 *
 * Under qemu-user VmRSS is not the program's, and the VmRSS check says so
 * and is left out; the mappings are measured there too.
 */

#define POLICY_GATE_LARGE_SHRINK 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_large_shrink);
    return test_main();
}
