/*
 * lightc — the per-thread control block: main's, the hook of _start that
 * installs it, the parts of a new block that src/process.c reaches
 * through weak references, and the stack protector's canary and
 * __stack_chk_fail. src/tcb.h says what a block holds and where each
 * thread's is.
 *
 * This object is linked whenever a program links an object that reads the
 * thread pointer, as each of those includes tcb.h, whose reference pulls
 * it in, and whenever it links an object with code built with the stack
 * protector, which calls __stack_chk_fail, and on aarch64 reads
 * __stack_chk_guard, both defined here, unless the program defines them
 * itself (see __stack_chk_fail below); _start then finds the hook
 * defined, which installs main's block and seeds the canary before main
 * (arch/x86_64/start.S). A program that never allocates, uses no TLS key,
 * scheduler or lightio loop, starts no thread and links no object with
 * code built with the stack protector links none of those, nor this, and
 * makes no system call before main.
 *
 * The stack protector. Code built with -fstack-protector-strong, as
 * lightc is and as distributions' compilers build by default, keeps a
 * copy of a canary in the frame of each function that has an array or a
 * local whose address it takes, between those and the return address, as
 * the function starts, and compares it with the canary as it returns: an
 * overrun of the array that reached the return address changed the copy,
 * and the function calls __stack_chk_fail instead of returning. GCC and
 * clang read the canary at %fs:0x28 on x86_64, the word `canary` of the
 * thread's control block, and from the global __stack_chk_guard on
 * aarch64. The hook seeds it from AT_RANDOM before main, so that each run
 * has its own.
 *
 * Nothing that runs before the seed may be built with the stack
 * protector, nor may a frame that is live across it: one would read a
 * canary of 0 as it started and the seed as it returned. On x86_64 one
 * that ran before the arch_prctl would read %fs:0x28 with no FS base, at
 * address 0x28, and fault. That is _start_pie and _start, in assembly,
 * lc_start_relocate (src/reloc.c), the hook and what it calls here, each
 * of which has the attribute no_stack_protector whatever the flags of the
 * build, and no_sanitize("undefined"), as the ubsan build's checks call
 * handlers built with the stack protector, and makes its system call
 * itself, not through lc_syscallN, which the faultinject build makes C
 * functions of src/fault.c, built with the stack protector. Everything
 * after the hook may be built with it: lc_runtime_init, the next hook,
 * and main among them.
 */

#include "tcb.h"
#include <lightc/memory.h>   /* LC_AT_NULL, LC_AT_RANDOM */
#include <lightc/signal.h>   /* LC_SIGABRT */
#include <lightc/syscall.h>  /* SYS_*, lc_kernel_sigaction, SIG_DFL, LC_SIG_UNBLOCK */
#include "kernel.h"          /* ARCH_SET_FS */

/* The attribute no_stack_protector keeps the stack protector out of the
 * hook and __stack_chk_fail whatever the flags, as above, and a compiler
 * that did not know it would only warn and build a hook that reads a
 * canary of 0 as it starts and the seed as it returns, or on x86_64 one
 * that faults at %fs:0x28 before the arch_prctl: so one that does not
 * know it builds nothing. It is spelled __attribute__((no_stack_protector)),
 * which GCC and clang have both known since their version 11. */
#if !defined(__has_attribute)
#error "lightc: this compiler has no __has_attribute, to say it knows __attribute__((no_stack_protector)), which src/tcb.c needs"
#elif !__has_attribute(no_stack_protector)
#error "lightc: this compiler does not know __attribute__((no_stack_protector)), which src/tcb.c needs"
#endif

/* In .bss: its own address and the canary, the words it needs before
 * main, are stored by the hook, so that it takes no room in the file. */
_Alignas(64) lc_tcb lc_tcb_main;

#if defined(__aarch64__)
/*
 * The canary of code built with the stack protector on aarch64, which
 * GCC and clang read from this global, not through the thread pointer:
 * one for every thread of the process. In .bss, seeded by the hook. Weak,
 * as __stack_chk_fail is, so that a program that defines its own, as one
 * built with the stack protector had to before lightc defined it, links,
 * and has its own seeded instead where it links this object all the same,
 * which its own two no longer make it do: see __stack_chk_fail below.
 */
[[gnu::weak]] uintptr_t __stack_chk_guard;
#endif

/*
 * A system call made here with the instruction itself, not through
 * lc_syscallN: in the faultinject build those are C functions built with
 * the stack protector, which the hook, before the canary is set, and
 * __stack_chk_fail, which calls nothing so built, must not call. Inline
 * however the build optimizes, so that it adds no frame either.
 */
[[gnu::always_inline]] __attribute__((no_stack_protector))
static inline int64_t tcb_syscall(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3) {
#if defined(__x86_64__)
    register int64_t r10 __asm__("r10") = a3;
    int64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(nr), "D"(a0), "S"(a1), "d"(a2), "r"(r10)
                     : "rcx", "r11", "memory");
    return result;
#elif defined(__aarch64__)
    register int64_t x8 __asm__("x8") = nr;
    register int64_t x0 __asm__("x0") = a0;
    register int64_t x1 __asm__("x1") = a1;
    register int64_t x2 __asm__("x2") = a2;
    register int64_t x3 __asm__("x3") = a3;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3)
                     : "memory");
    return x0;
#endif
}

/*
 * The canary, from the auxiliary vector above `stack`, the stack as the
 * kernel left it at _start: argc, argv's pointers and NULL, envp's and
 * NULL, then the vector's pairs, to AT_NULL. It is the first 8 of the 16
 * random bytes that AT_RANDOM names, which the kernel draws for each
 * exec, as glibc takes them; glibc keeps the other 8 for its pointer
 * guard. They are read a byte at a time, as the kernel places them at any
 * address, into a word whose lowest byte, the first in memory on both
 * arches, is then made 0, as glibc's is: a string that an overrun reads
 * past its end stops at the canary's first byte and shows none of it, and
 * a string copy, which writes a 0 only as its last byte, cannot write the
 * canary and go on to the return address beyond it. 56 random bits are
 * left. A vector with no AT_RANDOM, which no Linux since 2.6.29 gives,
 * gets a canary from the addresses the kernel chose at random for the
 * stack, and for a static PIE the program: weaker, but not one that every
 * run shares.
 */
[[gnu::no_sanitize("undefined"), gnu::no_instrument_function]] __attribute__((no_stack_protector))
static uintptr_t tcb_canary_seed(const uint64_t *stack) {
    const uint64_t *word = stack + 1 + stack[0] + 1;
    while (*word != 0) word++;
    word++;
    uintptr_t seed = 0;
    for (; word[0] != LC_AT_NULL; word += 2) {
        if (word[0] != LC_AT_RANDOM || word[1] == 0) continue;
        const uint8_t *bytes = (const uint8_t *)(uintptr_t)word[1];
        for (unsigned i = 0; i < sizeof seed; i++)
            seed |= (uintptr_t)bytes[i] << (8 * i);
        return seed & ~(uintptr_t)0xff;
    }
    seed = ((uintptr_t)stack ^ ((uintptr_t)&lc_tcb_main << 17)) * (uintptr_t)0x9e3779b97f4a7c15u;
    return (seed ^ (seed >> 29)) & ~(uintptr_t)0xff;
}

/*
 * _start's first hook, with the stack as the kernel left it: seeds the
 * stack protector's canary and installs lc_tcb_main as main's block. On
 * x86_64 the canary goes to the block's word at 0x28, and one
 * arch_prctl(ARCH_SET_FS) points the thread pointer at the block; on
 * aarch64 it goes to __stack_chk_guard, and TPIDR_EL0 is set with no
 * system call. Built without the stack protector, as is all it calls:
 * see above.
 */
[[gnu::no_sanitize("undefined"), gnu::no_instrument_function]] __attribute__((no_stack_protector))
void lc_tcb_bootstrap_main(void *stack) {
    uintptr_t canary = tcb_canary_seed(stack);
    /* The thread pointers of lc_tcb_thread_pointer(&lc_tcb_main), written
     * out: that is a function of its own in a build that does not
     * inline. */
#if defined(__x86_64__)
    lc_tcb_main.self = &lc_tcb_main;
    lc_tcb_main.canary = canary;
    (void)tcb_syscall(SYS_arch_prctl, ARCH_SET_FS, (int64_t)(uintptr_t)&lc_tcb_main, 0, 0);
#elif defined(__aarch64__)
    __stack_chk_guard = canary;
    __asm__ volatile("msr tpidr_el0, %0" :: "r"(lc_tcb_main.tp_header) : "memory");
#endif
}

/*
 * What a function built with the stack protector calls when the canary
 * of its frame changed, as an overrun of an array of its frame changes
 * it: writes one line to fd 2 and ends the process by SIGABRT, with the
 * signal's default action, unblocked, sent to this thread, as abort does
 * when the program has no handler: a core where cores are on, and the
 * status of a death by SIGABRT. Where even that returns, as in a process
 * that is the init of a pid namespace, which the kernel spares the
 * signals it sends itself, or one whose seccomp filter fails one of the
 * calls with an errno, it ends with exit_group(128 + SIGABRT), 134, the
 * status a shell gives a process that SIGABRT ended.
 *
 * It runs neither a handler of SIGABRT nor the crash handler of
 * lc_on_crash, which lc_panic runs: the process is known to have had a
 * frame overwritten, by an input that may be an attacker's, and those
 * handlers are the program's code, which formats, writes, and may take
 * locks and allocate, in a process whose state an attacker may then
 * steer. The line, the signal and the core are what is left to tell of
 * it. It needs neither the heap nor a lock nor the thread pointer, and
 * calls nothing built with the stack protector, so it works in any
 * thread, in a signal handler and in the child of a raw clone alike, in
 * any state of the library.
 *
 * A program that defined its own __stack_chk_fail, or on aarch64
 * __stack_chk_guard, as one built with the stack protector had to before
 * lightc defined them, should delete it. Both are weak here, so one it
 * keeps takes the place of lightc's, and satisfies every reference to
 * it, the program's and the library's: the program then links this
 * object only for another of its symbols, such as the thread pointer's
 * of the heap, a thread or a TLS key, and where it links none, _start
 * runs no hook. On x86_64 the thread pointer then stays 0, and the first
 * function built with the stack protector, the program's own or one of
 * print.o's, io.o's, process.o's and the others', faults as it reads
 * %fs:0x28, with SIGSEGV; on aarch64 the canary is whatever the
 * program's __stack_chk_guard holds, never seeded. A program that keeps
 * one links with -Wl,-u,lc_tcb_bootstrap_main, which links this object
 * and its hook, which installs main's block and seeds the canary, the
 * program's __stack_chk_guard among it.
 */
[[gnu::weak, gnu::no_sanitize("undefined"), gnu::no_instrument_function, noreturn]] __attribute__((no_stack_protector))
void __stack_chk_fail(void) {
    static const char message[] = "lightc: __stack_chk_fail: the stack protector found a smashed stack\n";
    (void)tcb_syscall(SYS_write, 2, (int64_t)(uintptr_t)message, sizeof message - 1, 0);
    /* Constants, not locals: a local whose address it took would be what
     * -fstack-protector-strong instruments, were the attribute ignored,
     * and an initialized local struct clang at -O0 fills with a call of
     * memset, a function of the library. With no pointer but NULL, they
     * need no relocation in a static PIE. */
    static const lc_kernel_sigaction dfl = {.handler = SIG_DFL, .flags = 0, .restorer = NULL, .mask = 0};
    (void)tcb_syscall(SYS_rt_sigaction, LC_SIGABRT, (int64_t)(uintptr_t)&dfl, 0, 8);
    static const uint64_t abort_bit = (uint64_t)1 << (LC_SIGABRT - 1);
    (void)tcb_syscall(SYS_rt_sigprocmask, LC_SIG_UNBLOCK, (int64_t)(uintptr_t)&abort_bit, 0, 8);
    int64_t pid = tcb_syscall(SYS_getpid, 0, 0, 0, 0);
    int64_t tid = tcb_syscall(SYS_gettid, 0, 0, 0, 0);
    (void)tcb_syscall(SYS_tgkill, pid, tid, LC_SIGABRT, 0);
    for (;;)
        (void)tcb_syscall(SYS_exit_group, 128 + LC_SIGABRT, 0, 0, 0);
}

/*
 * For lc_kernel_clone with CLONE_SETTLS: a block of the child's own, at
 * the top of the stack at stack_top, which the clone installs. Its thread
 * pointer goes to *tls, and the stack below it, 16-byte aligned, is
 * returned, for the child to run on. The block is a new thread's
 * (lc_tcb_init): no heap state, every slot NULL and, on x86_64, the
 * caller's canary, so that the child's code built with the stack
 * protector reads the canary every thread of the process has. For a
 * CLONE_VM child, lc_kernel_clone then has the heap set the child's heap
 * state in it (lc_heap_clone_child) before the clone; one with a memory
 * of its own maps it at its first allocation.
 */
void *lc_tcb_clone_child(void *stack_top, void **tls) {
    uintptr_t top = (uintptr_t)stack_top & ~(uintptr_t)(_Alignof(lc_tcb) - 1);
    lc_tcb *tcb = (lc_tcb *)((top - sizeof(lc_tcb)) & ~(uintptr_t)(_Alignof(lc_tcb) - 1));
    lc_tcb_init(tcb);
    *tls = (void *)lc_tcb_thread_pointer(tcb);
    return (void *)((uintptr_t)tcb & ~(uintptr_t)15);
}
