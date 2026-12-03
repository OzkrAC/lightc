/*
 * lightc — the per-thread control block: main's, the hook of _start that
 * installs it, and the parts of a new block that src/process.c reaches
 * through weak references. src/tcb.h says what a block holds and where
 * each thread's is.
 *
 * This object is linked whenever a program links an object that reads the
 * thread pointer, as each of those includes tcb.h, whose reference pulls
 * it in; _start then finds the hook defined and installs main's block
 * before main (arch/x86_64/start.S). A program that never allocates, uses
 * no TLS key, scheduler or lightio loop, and starts no thread links none
 * of those, nor this, and makes no system call before main.
 *
 * The stack protector (B.5) adds its seed and __stack_chk_fail here, so
 * that the code it instruments pulls this object, and the hook, into any
 * program: the hook then seeds lc_tcb_main.canary, %fs:0x28, on x86_64, or
 * __stack_chk_guard on aarch64, from AT_RANDOM, read from the auxiliary
 * vector above the stack it is given, before any function built with the
 * stack protector runs. Until then the canary is 0, in every block.
 */

#include "tcb.h"
#include <lightc/syscall.h>
#include "kernel.h"          /* ARCH_SET_FS */

/* In .bss: its own address, the one word it needs before main, is stored
 * by the hook, so that it takes no room in the file. */
_Alignas(64) lc_tcb lc_tcb_main;

void lc_tcb_bootstrap_main(void *stack) {
    (void)stack;   /* for the stack protector's seed (B.5) */
#if defined(__x86_64__)
    lc_tcb_main.self = &lc_tcb_main;
    (void)lc_syscall2(SYS_arch_prctl, ARCH_SET_FS, (int64_t)lc_tcb_thread_pointer(&lc_tcb_main));
#elif defined(__aarch64__)
    __asm__ volatile("msr tpidr_el0, %0" :: "r"(lc_tcb_thread_pointer(&lc_tcb_main)) : "memory");
#endif
}

/*
 * For lc_kernel_clone with CLONE_SETTLS: a block of the child's own, at
 * the top of the stack at stack_top, which the clone installs. Its thread
 * pointer goes to *tls, and the stack below it, 16-byte aligned, is
 * returned, for the child to run on. The block is a new thread's
 * (lc_tcb_init): no heap state and every slot NULL. For a CLONE_VM child,
 * lc_kernel_clone then has the heap set the child's heap state in it
 * (lc_heap_clone_child) before the clone; one with a memory of its own
 * maps it at its first allocation.
 */
void *lc_tcb_clone_child(void *stack_top, void **tls) {
    uintptr_t top = (uintptr_t)stack_top & ~(uintptr_t)(_Alignof(lc_tcb) - 1);
    lc_tcb *tcb = (lc_tcb *)((top - sizeof(lc_tcb)) & ~(uintptr_t)(_Alignof(lc_tcb) - 1));
    lc_tcb_init(tcb);
    *tls = (void *)lc_tcb_thread_pointer(tcb);
    return (void *)((uintptr_t)tcb & ~(uintptr_t)15);
}
