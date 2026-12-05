#include <lightc/coroutine.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/heap.h>
#include <lightc/thread.h>
#include <lightc/memory.h>
#include "tcb.h"               /* the thread's control block, which holds its scheduler */

/*
 * Verify that the assembly context-switch offsets match the C struct layout.
 * If any of these fire, the assembly and C disagree on struct layout.
 */
#if defined(__x86_64__)
_Static_assert(sizeof(lc_coroutine_context) == 56,
               "x86_64 lc_coroutine_context must be 7 * 8 = 56 bytes");
#elif defined(__aarch64__)
_Static_assert(sizeof(lc_coroutine_context) == 168,
               "aarch64 lc_coroutine_context must be 21 * 8 = 168 bytes"
               " (x19-x28, x29, x30, sp, d8-d15)");
#endif

/* lc_coroutine_switch is in arch/<arch>/coroutine.S. */

/* --- The context: stacks, a context's setup, and the switch --- */

/* The guard is the kernel's page, as mprotect rounds a shorter length up to
 * a whole one; mmap rounds the mapping up to whole pages too, so a usable
 * size that is not a multiple of the page leaves the end of the last page
 * unused, above base + total. */
lc_result_ptr lc_coroutine_stack_map(size_t usable, size_t *total) {
    if (usable == 0) return lc_err_ptr(LC_ERR_INVAL);
    size_t guard = lc_runtime_page_size();
    size_t size;
    if (__builtin_add_overflow(usable, guard, &size)) return lc_err_ptr(LC_ERR_NOMEM);
    /* The raw call, not lc_kernel_map_memory, which turns every error into
     * MAP_FAILED: the caller gets mmap's errno. No user address is negative. */
    lc_sysret mapped = lc_syscall6(SYS_mmap, 0, (int64_t)size, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapped < 0) return lc_err_ptr((int32_t)-mapped);
    void *base = (void *)(uintptr_t)mapped;
    lc_sysret guarded = lc_kernel_protect_memory(base, guard, PROT_NONE);
    if (guarded < 0) {
        (void)lc_kernel_unmap_memory(base, size);
        return lc_err_ptr((int32_t)-guarded);
    }
    *total = size;
    return lc_ok_ptr(base);
}

/* munmap of a whole mapping has nothing to split, so nothing to fail on. */
void lc_coroutine_stack_unmap(void *base, size_t total) {
    if (base != NULL) (void)lc_kernel_unmap_memory(base, total);
}

/*
 * The layout that lc_coroutine_switch expects of a context it enters for
 * the first time, which only this function and arch/<arch>/coroutine.S
 * know: <lightc/coroutine.h> promises a caller only what the entry gets.
 * Every register of the context but the stack pointer, and on aarch64 the
 * link register, is 0.
 *
 * The switch first pops the FP control state of the context it enters off
 * that context's stack, at its saved stack pointer (arch/<arch>/coroutine.S
 * says how), so the state goes there. A new context starts with the FP
 * control state of the code that sets it up, as a thread starts with its
 * creator's: the caller's MXCSR, whose flags the switch does not load, and
 * x87 control word on x86_64, its FPCR on aarch64.
 *
 * x86_64: the switch's `ret` pops the return address off the stack, so
 * `entry` goes in the low slot of 16 bytes at the top, and the 8 bytes of
 * MXCSR and the x87 control word below it, where rsp points. After the
 * switch pops those, the `ret` enters `entry` with rsp ≡ 8 mod 16, as after
 * a call. One slot less would enter it with rsp ≡ 0 mod 16, and the first
 * aligned SSE spill (movaps) of its call tree would fault.
 *
 * aarch64: the switch restores lr and returns to it, so `entry` goes in x30.
 * FPCR goes in the 16 bytes at the top, where sp points, and the switch
 * pops them, so `entry` runs with sp at the 16-byte-aligned top.
 */
void lc_coroutine_context_init(lc_coroutine_context *context, void *base, size_t total,
                               void (*entry)(void)) {
    lc_bytes_fill(context, 0, sizeof(*context));
    uint64_t *stack_top = (uint64_t *)((uintptr_t)((uint8_t *)base + total) & ~(uintptr_t)15);
#if defined(__x86_64__)
    uint32_t mxcsr;
    uint16_t x87_control;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    __asm__ volatile("fnstcw %0" : "=m"(x87_control));
    stack_top -= 3;
    stack_top[0] = (uint64_t)mxcsr | (uint64_t)x87_control << 32;
    stack_top[1] = (uint64_t)(uintptr_t)entry;
    context->rsp = (uint64_t)(uintptr_t)stack_top;
#elif defined(__aarch64__)
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    stack_top -= 2;
    stack_top[0] = fpcr;
    context->sp  = (uint64_t)(uintptr_t)stack_top;
    context->x30 = (uint64_t)(uintptr_t)entry;
#endif
}

/* --- The scheduler --- */

/*
 * Per-thread pointer to the currently active scheduler, so each thread can
 * run its own. It is a field of the thread's control block, not a TLS key:
 * with every key taken, the key the scheduler failed to get was 0, the
 * program's own.
 */
static lc_scheduler *get_current_scheduler(void) {
    return (lc_scheduler *)lc_tcb_self()->scheduler;
}

static void set_current_scheduler(lc_scheduler *sched) {
    lc_tcb_self()->scheduler = sched;
}

/*
 * Trampoline — entered when a coroutine is first switched to.
 *
 * The context switch "returns" into this function (via ret/lr).
 * It calls the user's function, marks the coroutine finished,
 * and yields one last time to return control to the scheduler.
 */
static void coroutine_trampoline(void) {
    lc_scheduler *sched = get_current_scheduler();
    lc_coroutine *co = &sched->coroutines[sched->current];

    /* Run the user's coroutine function */
    co->func(co->arg);

    /* Mark as finished */
    co->state = LC_COROUTINE_FINISHED;
    sched->active_count--;

    /* Yield back — scheduler will find the next coroutine or return to main */
    lc_coroutine_yield();

    /* Should never reach here — the coroutine is finished and will never
     * be switched back to. */
    __builtin_unreachable();
}

/* --- Scheduler API --- */

lc_scheduler lc_scheduler_create_with_capacity(uint32_t max_coroutines) {
    lc_scheduler sched;
    lc_bytes_fill(&sched, 0, sizeof(sched));
    sched.capacity = max_coroutines;
    if (max_coroutines > 0) {
        lc_result_ptr alloc = lc_heap_allocate_zeroed(max_coroutines * sizeof(lc_coroutine));
        if (lc_ptr_is_err(alloc)) {
            /* Allocation failed — leave coroutines NULL but drop capacity to 0 so
             * lc_coroutine_create refuses instead of writing through a NULL array. */
            sched.capacity = 0;
        } else {
            sched.coroutines = alloc.value;
        }
    }
    return sched;
}

lc_scheduler lc_scheduler_create(void) {
    return lc_scheduler_create_with_capacity(LC_MAX_COROUTINES);
}

lc_coroutine *lc_coroutine_create(lc_scheduler *sched, lc_coroutine_func func, void *arg) {
    if (sched->count >= sched->capacity) return NULL;

    lc_coroutine *co = &sched->coroutines[sched->count];
    sched->count++;

    /* A stack with a guard page below it, and a context that enters the
     * trampoline on it, aligned as after a call. */
    size_t total_size;
    lc_result_ptr mapped = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total_size);
    if (lc_ptr_is_err(mapped)) {
        sched->count--;
        return NULL;
    }
    void *stack = mapped.value;

    co->func       = func;
    co->arg        = arg;
    co->stack_base = stack;
    co->stack_size = total_size;
    co->scheduler  = sched;
    co->state      = LC_COROUTINE_READY;
    lc_coroutine_context_init(&co->context, stack, total_size, coroutine_trampoline);

    return co;
}

void lc_scheduler_run(lc_scheduler *sched) {
    if (sched->count == 0) return;

    /* The scheduler current when we were called: none at top level, the outer
     * one when a coroutine runs a scheduler of its own. Every return below
     * makes it current again, so a later yield outside any coroutine of
     * `sched` is a no-op at top level and goes to the outer scheduler when
     * nested, never to the main_context of this finished run. */
    lc_scheduler *prev = get_current_scheduler();
    set_current_scheduler(sched);

    /*
     * Count the runnable (not-yet-finished) coroutines and find the first one.
     * A FINISHED coroutine must NOT be resurrected: its saved context sits just
     * past its final yield, right before __builtin_unreachable(), so switching
     * back into it is undefined behavior. This also makes re-running a
     * completed scheduler a safe no-op, and lets coroutines added after an
     * earlier run() start cleanly on a later run().
     */
    uint32_t runnable = 0;
    uint32_t first = sched->count;  /* sentinel = "none found" */
    for (uint32_t i = 0; i < sched->count; i++) {
        if (sched->coroutines[i].state != LC_COROUTINE_FINISHED) {
            if (first == sched->count) first = i;
            runnable++;
        }
    }
    if (runnable == 0) {  /* nothing left to run */
        set_current_scheduler(prev);
        return;
    }

    sched->active_count = runnable;

    /* Start the first runnable coroutine */
    sched->current = first;
    sched->coroutines[first].state = LC_COROUTINE_RUNNING;
    lc_coroutine_switch(&sched->main_context, &sched->coroutines[first].context);

    /*
     * We return here when all coroutines have finished.
     * (lc_coroutine_yield switches back to main_context when none remain.)
     */
    set_current_scheduler(prev);
}

void lc_coroutine_yield(void) {
    lc_scheduler *sched = get_current_scheduler();
    /* Called outside a running scheduler (no scheduler on this thread, or an
     * empty one): nothing to yield to. Return instead of NULL-dereferencing
     * sched or dividing by a zero coroutine count below. */
    if (sched == NULL || sched->count == 0) return;

    uint32_t current_idx = sched->current;
    lc_coroutine *current_co = &sched->coroutines[current_idx];

    /* Mark current as ready (unless it just finished) */
    if (current_co->state == LC_COROUTINE_RUNNING) {
        current_co->state = LC_COROUTINE_READY;
    }

    /* Find next non-finished coroutine (round-robin) */
    uint32_t next_idx = current_idx;
    bool found = false;
    for (uint32_t i = 1; i <= sched->count; i++) {
        uint32_t candidate = (current_idx + i) % sched->count;
        if (sched->coroutines[candidate].state != LC_COROUTINE_FINISHED) {
            next_idx = candidate;
            found = true;
            break;
        }
    }

    if (!found) {
        /* No more coroutines to run — return to lc_scheduler_run */
        lc_coroutine_switch(&current_co->context, &sched->main_context);
        return;
    }

    /* Switch to the next coroutine */
    sched->current = next_idx;
    sched->coroutines[next_idx].state = LC_COROUTINE_RUNNING;
    lc_coroutine_switch(&current_co->context, &sched->coroutines[next_idx].context);
}

void lc_scheduler_destroy(lc_scheduler *sched) {
    /* Never leave this thread's current scheduler pointing at one that is
     * gone: a later yield would read its freed coroutines. */
    if (get_current_scheduler() == sched) set_current_scheduler(NULL);
    for (uint32_t i = 0; i < sched->count; i++) {
        if (sched->coroutines[i].stack_base != NULL) {
            lc_coroutine_stack_unmap(sched->coroutines[i].stack_base,
                                     sched->coroutines[i].stack_size);
            sched->coroutines[i].stack_base = NULL;
        }
    }
    lc_heap_free(sched->coroutines);
    sched->coroutines = NULL;
    sched->count = 0;
    sched->active_count = 0;
    sched->capacity = 0;
}
