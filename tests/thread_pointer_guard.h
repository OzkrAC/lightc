/*
 * thread_pointer_guard.h — a thread pointer that names no control block
 * of lightc's, for a test's child that stands in for the child of a raw
 * clone, which has no thread of lightc's: test_index's clone-safe cases
 * and test_cpu's child without a thread pointer point theirs at it, so
 * that a read through it of the block's words, the TLS slots, the heap
 * state and the rest of src/tcb.h, faults with SIGSEGV.
 *
 * Code built with the stack protector reads its canary through the
 * thread pointer on x86_64, at %fs:0x28, as each such function starts and
 * returns, the library's and the test's alike, so there the guard is three
 * pages: the thread pointer is 0x28 below the start of the middle one, a
 * read-only page whose first word is the calling thread's canary and
 * whose every other word is an address no load can reach, one that is not
 * canonical; the pages either side cannot be read. A read of the block's
 * first 0x28 bytes, as lc_tcb_self's read of %fs:0 is, faults, and so does
 * a write anywhere; a read of a later word, as the heap's read of
 * %fs:heap is, gets that address, and the first use of it as a pointer
 * faults. On aarch64 the canary is the global __stack_chk_guard, so the
 * guard is a page that cannot be read at all, as before the stack
 * protector.
 */

#ifndef LIGHTC_TEST_THREAD_POINTER_GUARD_H
#define LIGHTC_TEST_THREAD_POINTER_GUARD_H

#include <lightc/syscall.h>

/* A word of the guard page but the canary's: not canonical on x86_64, so
 * that a load or store at it, or near it, faults. */
#define THREAD_POINTER_GUARD_POISON 0xdead0bad0badd00dull

/* Maps the guard and returns the thread pointer that names it, or NULL
 * when a mapping or protection fails. */
static inline void *thread_pointer_guard(void) {
#if defined(__x86_64__)
    uint8_t *pages = lc_kernel_map_memory(NULL, 3 * 4096, PROT_NONE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages == MAP_FAILED) return NULL;
    uint64_t *page = (uint64_t *)(pages + 4096);
    if (lc_kernel_protect_memory(page, 4096, PROT_READ | PROT_WRITE) < 0) {
        lc_kernel_unmap_memory(pages, 3 * 4096);
        return NULL;
    }
    for (size_t i = 0; i < 4096 / sizeof *page; i++) page[i] = THREAD_POINTER_GUARD_POISON;
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(page[0]));
    if (lc_kernel_protect_memory(page, 4096, PROT_READ) < 0) {
        lc_kernel_unmap_memory(pages, 3 * 4096);
        return NULL;
    }
    return (uint8_t *)page - 0x28;
#else
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return page == MAP_FAILED ? NULL : page;
#endif
}

#endif
