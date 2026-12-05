#ifndef LIGHTC_COROUTINE_H
#define LIGHTC_COROUTINE_H

#include "types.h"

/*
 * Coroutines — cooperative multitasking in userspace.
 *
 * Each coroutine has its own stack (mmap'd) and saved registers.
 * Context switches are ~30 instructions, pure userspace, no syscalls.
 *
 * Usage:
 *   lc_scheduler sched = lc_scheduler_create();
 *   lc_coroutine *co1 = lc_coroutine_create(&sched, my_func, arg);
 *   lc_coroutine *co2 = lc_coroutine_create(&sched, other_func, arg);
 *   lc_scheduler_run(&sched);    // runs all coroutines until they finish
 *   lc_scheduler_destroy(&sched);
 */

#define LC_COROUTINE_STACK_SIZE (64 * 1024)  /* 64 KiB per coroutine */
#define LC_MAX_COROUTINES 256

/* Coroutine states */
typedef enum {
    LC_COROUTINE_READY,
    LC_COROUTINE_RUNNING,
    LC_COROUTINE_FINISHED
} lc_coroutine_state;

/* Saved CPU context — callee-saved registers only. The FP control state,
 * which a call preserves too (MXCSR's control bits and the x87 control
 * word on x86_64, FPCR on aarch64), is not here: the switch keeps it on
 * the context's own stack, at the saved stack pointer. */
typedef struct {
#if defined(__x86_64__)
    uint64_t rbx, rbp, r12, r13, r14, r15, rsp;
#elif defined(__aarch64__)
    uint64_t x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    uint64_t x29, x30;  /* fp, lr */
    uint64_t sp;
    /* AAPCS64 also makes the low 64 bits of v8-v15 callee-saved, so a double
     * (or any value the compiler pins in d8-d15) held across a context switch
     * must be preserved too — otherwise another coroutine silently clobbers it. */
    uint64_t d8, d9, d10, d11, d12, d13, d14, d15;
#endif
} lc_coroutine_context;

/* Coroutine function signature */
typedef void (*lc_coroutine_func)(void *arg);

/* Forward declaration */
typedef struct lc_scheduler lc_scheduler;

/* A single coroutine */
typedef struct {
    lc_coroutine_context context;
    lc_coroutine_state   state;
    lc_coroutine_func    func;
    void                *arg;
    void                *stack_base;     /* mmap'd stack */
    size_t               stack_size;
    lc_scheduler        *scheduler;      /* back-pointer to scheduler */
} lc_coroutine;

/* Scheduler — manages a set of coroutines */
struct lc_scheduler {
    lc_coroutine *coroutines;     /* dynamically allocated coroutine array */
    uint32_t      capacity;       /* max coroutines (size of array) */
    uint32_t      count;          /* total coroutines */
    uint32_t      active_count;   /* coroutines not yet finished */
    uint32_t      current;        /* index of currently running coroutine */
    lc_coroutine_context main_context;  /* saved context of the caller of run:
                                         * plain code, or a coroutine when nested */
};

/* --- Scheduler API --- */

/* Initialize a scheduler with default capacity (LC_MAX_COROUTINES). */
lc_scheduler lc_scheduler_create(void);

/* Initialize a scheduler with a custom coroutine capacity.
 * The coroutine array is heap-allocated; destroy with lc_scheduler_destroy(). */
lc_scheduler lc_scheduler_create_with_capacity(uint32_t max_coroutines);

/* Destroy a scheduler and free all coroutine stacks. */
void lc_scheduler_destroy(lc_scheduler *sched);

/* Create a new coroutine in the scheduler. Returns pointer to it, or NULL if full.
 * The coroutine starts with the FP control state its caller has at this
 * call, as a thread starts with its creator's: the rounding mode,
 * flush-to-zero and the exception masks, which are MXCSR's control bits
 * and the x87 control word on x86_64 and FPCR on aarch64. From then on it
 * keeps its own across every switch, so a mode it sets changes no other
 * coroutine's, nor that of the code that runs the scheduler. The exception
 * flags are not part of it: as across a call, they are the thread's, and
 * its coroutines share them. */
lc_coroutine *lc_coroutine_create(lc_scheduler *sched, lc_coroutine_func func, void *arg);

/* Run all coroutines until they all finish. A coroutine may run a scheduler
 * of its own: when run returns, the scheduler that was running before it is
 * the current one again, or none at top level. */
void lc_scheduler_run(lc_scheduler *sched);

/* --- Called from within a coroutine --- */

/* Yield control to the next ready coroutine of the running scheduler.
 * Outside a running scheduler, as after lc_scheduler_run has returned, it
 * does nothing. */
void lc_coroutine_yield(void);

/* --- The context underneath, for a library that runs its own coroutines ---
 *
 * The scheduler above is built on these: a stack with a guard page below
 * it, a context that enters a function on such a stack, and the switch
 * between two contexts. A library that keeps coroutines of its own, in
 * slots and a loop of its own, uses them directly:
 *
 *   size_t total;
 *   lc_result_ptr stack = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total);
 *   if (lc_ptr_is_err(stack)) return stack.error;
 *   lc_coroutine_context_init(&co->context, stack.value, total, co_entry);
 *   lc_coroutine_switch(&loop->main, &co->context);   // co_entry runs until it switches back
 *   ...
 *   lc_coroutine_stack_unmap(stack.value, total);     // once nothing can enter it
 *
 * The entry function takes no argument: it finds what it is to run, as the
 * scheduler's does, in state of the library's own, such as the coroutine
 * its loop was entering. */

/* Map a stack for a coroutine: `usable` bytes above a PROT_NONE guard of one
 * page, so that an overflow faults where it starts instead of running into
 * the mapping below. It returns the mapping's base, where the guard starts,
 * and sets *total to the size of the whole mapping, which
 * lc_coroutine_context_init and lc_coroutine_stack_unmap take with the
 * base: the guard is the kernel's page, lc_runtime_page_size(), and the
 * usable stack is the `usable` bytes from base + (*total - usable) up to
 * base + *total. .error is LC_ERR_INVAL for a `usable` of 0, LC_ERR_NOMEM
 * when `usable` and the guard together do not fit in a size_t, and
 * otherwise the errno of mmap, or of the mprotect that makes the guard,
 * after which nothing is left mapped. *total is set only on success. */
[[nodiscard]] lc_result_ptr lc_coroutine_stack_map(size_t usable, size_t *total);

/* Unmap a stack that lc_coroutine_stack_map mapped, given the base and
 * *total that call gave. A NULL base unmaps nothing. No context may be
 * entered on the stack once it is unmapped. */
void lc_coroutine_stack_unmap(void *base, size_t total);

/* Set `context` so that the first lc_coroutine_switch to it enters `entry`
 * on the stack mapped at [base, base + total), as lc_coroutine_stack_map
 * gives them. `entry` runs on that stack with the FP control state that
 * the code calling this has at this call, as a thread starts with its
 * creator's: MXCSR's control bits and the x87 control word on x86_64, FPCR
 * on aarch64. `entry` must never return, as there is nothing to return to:
 * it leaves by switching away for the last time, and its context is not
 * entered again. The stack must stay mapped while the context can be
 * entered. It writes the context and the top of the stack, and makes no
 * system call. */
void lc_coroutine_context_init(lc_coroutine_context *context, void *base, size_t total,
                               void (*entry)(void));

/* Save the calling context into `save` and enter the one in `restore`,
 * which goes on from where it last called this, or, the first time, enters
 * the entry of lc_coroutine_context_init. It saves and restores what a
 * call preserves: the registers rbx, rbp, r12 to r15 and rsp on x86_64,
 * and x19 to x28, x29, x30, sp and d8 to d15 on aarch64; and the FP control
 * state, MXCSR's control bits and the x87 control word on x86_64 and FPCR
 * on aarch64, which it keeps on the stack it leaves, at the saved stack
 * pointer, so that each context keeps its own rounding mode, flush-to-zero
 * and exception masks. The exception flags are not saved: MXCSR's status
 * bits, the x87 status word and FPSR stay the thread's, as a call does not
 * preserve them either. The call returns when a later switch enters
 * `save`. `restore` must have been saved by a switch, or set by
 * lc_coroutine_context_init, on a stack that is still mapped, and must not
 * be running. It makes no system call. */
void lc_coroutine_switch(lc_coroutine_context *save, lc_coroutine_context *restore);

#endif /* LIGHTC_COROUTINE_H */
