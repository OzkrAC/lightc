/*
 * tcb.h — the per-thread control block: what each thread of a program on
 * lightc keeps for the library, found through the thread pointer (FS's
 * base on x86_64, TPIDR_EL0 on aarch64), and the inline reads of it. What
 * the library's sources share, and no program may use: no lightc header
 * declares it, and api/index.md has no row for it. src/tcb.c holds main's
 * block and the hook of _start that installs it.
 *
 * Which block a thread has:
 *
 *   main           lc_tcb_main, static, in tcb.o, which _start's weak hook
 *                  lc_tcb_bootstrap_main installs before main.
 *   lc_thread      one carved from the top of its stack's mapping by
 *                  lc_thread_create, with room for its heap local below it,
 *                  installed by the clone's CLONE_SETTLS; the join unmaps
 *                  it with the stack.
 *   a fork's child the forking thread's, as the child's copy of the memory
 *                  has it at the same address.
 *   lc_kernel_clone's child, with CLONE_SETTLS (which lc_kernel_clone adds
 *                  to CLONE_VM without CLONE_VFORK): one of its own, carved
 *                  from the top of the stack it is given
 *                  (lc_tcb_clone_child); without, the caller's thread's,
 *                  which a CLONE_VFORK child runs on while the caller
 *                  waits, and a fork-like child has its copy of.
 *   a raw clone    whatever its flags give it: the caller's thread's, or
 *                  what its CLONE_SETTLS names. It may call only the
 *                  clone-safe functions of api/index.md, which read no
 *                  word of a block but, on x86_64, the stack protector's
 *                  canary at 0x28, as each function built with it does
 *                  as it starts and returns: so what a CLONE_SETTLS
 *                  names must be readable there, and hold the canary
 *                  for a function to return (lc_kernel_clone's comment).
 *
 * Where it is placed: per the TLS variant of each arch's ELF ABI, so that
 * a static TLS block can be placed beside it one day, and so that code
 * compiled for the platform finds what it reads at the thread pointer.
 *
 *   x86_64 (variant II): the thread pointer is the block's address. Its
 *   first word, %fs:0, is its own address, as the ABI's TCB has it, and
 *   the word at %fs:0x28 is the stack protector's canary, which GCC's and
 *   clang's -fstack-protector read and compare there. The words between,
 *   the ABI's dtv and the others of glibc's tcbhead_t, are 0. A TLS block
 *   would go below the thread pointer.
 *
 *   aarch64 (variant I): the thread pointer is the address of the block's
 *   last 16 bytes, TP[0..15], which the ABI reserves for the TCB's own
 *   words (the dtv and one more) and which are 0; the library's fields are
 *   below the thread pointer, and a TLS block would go from TP + 16 up.
 *   The canary of -fstack-protector is the global __stack_chk_guard there,
 *   not a word of the block.
 *
 * The static_asserts below pin both. Each field is written by its own
 * thread only, but where a field's comment says otherwise.
 *
 * Every source that includes this header reads the thread pointer, so it
 * must not run in a program where _start has not installed a block: the
 * reference at the end of this header makes each object built from such a
 * source pull tcb.o, and so the hook, out of liblightc.a (see
 * arch/x86_64/start.S). A source that must not pull tcb.o into a program,
 * as process.c, which every program that forks links, reaches it through
 * weak references instead.
 */

#ifndef LIGHTC_SRC_TCB_H
#define LIGHTC_SRC_TCB_H

#include <stddef.h>
#include <stdint.h>
#include <lightc/string.h>   /* lc_bytes_fill */
#include <lightc/thread.h>   /* LC_TLS_MAX_KEYS */

struct lc_heap_local;

typedef struct lc_tcb lc_tcb;

struct lc_tcb {
#if defined(__x86_64__)
    lc_tcb    *self;             /* 0x00, %fs:0: this block's own address */
    uintptr_t  abi_reserved[4];  /* 0x08 to 0x27: the ABI's dtv and the others; 0 */
    uintptr_t  canary;           /* 0x28, %fs:0x28: the stack protector's guard, the hook's seed in main's */
#endif
    void      *tls_slots[LC_TLS_MAX_KEYS];   /* lc_tls_get and lc_tls_set's, NULL in a new block */
    void      *scheduler;        /* coroutine.c: the current lc_scheduler, or NULL */
    void      *lio_loop;         /* lightio.c: the current lio_loop, or NULL */
    void      *signal_stack;     /* the alternate signal stack lc_thread_create mapped, or NULL */
    size_t     signal_stack_size;
    uint32_t   lock_count;       /* the library's locks the thread holds: 0, kept for the trap of B.4 */
    int32_t    tid;              /* reserved for the thread's id: 0, as nothing asks for it yet */
    void      *heap_space;       /* room for the heap local, carved with the block, or NULL */
    struct lc_heap_local *heap;  /* the thread's heap state, or NULL until its first heap call */
#if defined(__aarch64__)
    _Alignas(16) uintptr_t tp_header[2];  /* TP[0..15]: the ABI's TCB words; 0 */
#endif
};

#if defined(__x86_64__)
static_assert(offsetof(lc_tcb, self) == 0, "x86_64: %fs:0 is the block's own address");
static_assert(offsetof(lc_tcb, canary) == 0x28, "x86_64: the stack protector reads its canary at %fs:0x28");
#elif defined(__aarch64__)
static_assert(offsetof(lc_tcb, tp_header) + 16 == sizeof(lc_tcb),
              "aarch64: the block ends with TP[0..15], so the library's fields are below the thread pointer");
static_assert(offsetof(lc_tcb, tp_header) % 16 == 0 && _Alignof(lc_tcb) >= 16,
              "aarch64: the thread pointer is 16-byte aligned");
static_assert(offsetof(lc_tcb, tp_header) - offsetof(lc_tcb, heap) <= 256,
              "aarch64: the heap local is one ldur from the thread pointer");
#else
#error "lightc's control block: unsupported architecture"
#endif

/*
 * The room lc_thread_create keeps below each thread's block for its heap
 * local (heap_space), which src/heap.c checks is enough with a
 * static_assert. With the block and the start block of src/thread.c it
 * takes the top page of the mapping, which the thread touches anyway.
 */
enum { LC_TCB_HEAP_SPACE = 2048 };   /* an enum: a macro here would be one for tests/abi_check.c to list */

/* main's block, in tcb.o, which _start's hook installs. */
extern lc_tcb lc_tcb_main;

/*
 * _start's hook in tcb.o, called through a weak reference with the stack
 * as the kernel left it: seeds the stack protector's canary from the
 * AT_RANDOM of the auxiliary vector above that stack, and installs
 * lc_tcb_main as main's block, with no system call but the arch_prctl of
 * x86_64. __stack_chk_fail, and on aarch64 __stack_chk_guard, are in
 * tcb.o beside it, so that any code built with the stack protector pulls
 * them in with the block and its seed (src/tcb.c).
 */
void lc_tcb_bootstrap_main(void *stack);

/* The thread pointer that installs `tcb`, for CLONE_SETTLS or the hook. */
static inline uintptr_t lc_tcb_thread_pointer(lc_tcb *tcb) {
#if defined(__x86_64__)
    return (uintptr_t)tcb;
#else
    return (uintptr_t)tcb->tp_header;
#endif
}

/* The block that the thread pointer `tp` installs: the inverse of
 * lc_tcb_thread_pointer. */
static inline lc_tcb *lc_tcb_of_thread_pointer(void *tp) {
#if defined(__x86_64__)
    return (lc_tcb *)tp;
#else
    return (lc_tcb *)((uintptr_t)tp - offsetof(lc_tcb, tp_header));
#endif
}

/*
 * The calling thread's block. The read is not volatile: a thread's
 * pointer never changes once its block is installed, which _start's hook
 * does before main and the clone does before the thread's first
 * instruction, so the compiler may keep it, as for a const.
 */
static inline lc_tcb *lc_tcb_self(void) {
#if defined(__x86_64__)
    lc_tcb *tcb;
    __asm__("movq %%fs:0, %0" : "=r"(tcb));
    return tcb;
#else
    uintptr_t tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    return (lc_tcb *)(tp - offsetof(lc_tcb, tp_header));
#endif
}

/*
 * Make `tcb` a new thread's block: all zero but its own address, and, on
 * x86_64, the canary of the calling thread's block, which a new thread
 * shares with its creator, as glibc's do. The caller fills in what else
 * it carves for it.
 */
static inline void lc_tcb_init(lc_tcb *tcb) {
#if defined(__x86_64__)
    uintptr_t canary = lc_tcb_self()->canary;
#endif
    lc_bytes_fill(tcb, 0, sizeof *tcb);
#if defined(__x86_64__)
    tcb->self = tcb;
    tcb->canary = canary;
#endif
}

/* The reference that pulls tcb.o into any program that links an object
 * of a source that includes this header; --gc-sections drops it. */
[[gnu::used]] static void (*const lc_tcb_linked)(void *) = lc_tcb_bootstrap_main;

#endif /* LIGHTC_SRC_TCB_H */
