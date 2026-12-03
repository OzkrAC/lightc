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

#endif /* LIGHTC_COROUTINE_H */
