/*
 * HEAP-large-shrink — a large block shrunk in place gives back its tail.
 *
 * Pending until 3.7 fixes it. lc_heap_reallocate shrinks a large block to
 * a size that is still large in place, by its header's size alone, and
 * keeps the whole mapping (src/heap.c): a 512 MiB buffer shrunk to 8 KiB
 * keeps 512 MiB resident (v3_shrink).
 *
 * The program runs the guard of the id in tests/heap_policy.h with the
 * gate on: a 512 MiB block, touched, shrunk to 8 KiB, which must keep its
 * first and last bytes, and VmRSS after the shrink within 1 MiB of the
 * start (3.7's bound). Before the fix 524,292 kB above.
 *
 * Under qemu-user VmRSS is not the program's, so the test skips.
 */

#define POLICY_GATE_LARGE_SHRINK 1
#include "heap_policy.h"

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_large_shrink);
    return test_main();
}
