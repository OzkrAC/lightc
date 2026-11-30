/*
 * lightc — the exit handlers: lc_atexit, lc_exit, and main's return
 *
 * The handlers are a stack of slots, handlers[], and one word, exit_state,
 * holds both how many slots are taken and who owns the exit:
 *
 *   bits  0 to 31   the count: slots 0 to count - 1 are taken
 *   bits 32 to 63   the owner: 0 until an exit begins, then the thread id
 *                   of the thread that began it, for the rest of the
 *                   process's life
 *
 * lc_atexit takes a slot with a compare-and-swap of the whole word, then
 * stores the handler into it with a release store. lc_exit's caller
 * becomes the owner with a compare-and-swap of the word too, then pops
 * slots, the top one first, until the count is 0, and runs each handler as
 * it pops it: a handler that a handler registers goes on top, so it runs
 * next. With the chain empty the owner ends the process with exit_group.
 *
 * Once the owner is set, only the owner's thread changes the word:
 *
 *   - lc_atexit on another thread finds the owner set, before its
 *     compare-and-swap or when that fails because the word changed, and
 *     returns LC_ERR_BUSY. So no other thread takes a slot while the owner
 *     pops, and a pop never meets a store to the slot it reads.
 *   - lc_exit on another thread finds the owner set too. That thread blocks
 *     every signal and ends itself with SYS_exit, and the owner finishes
 *     the chain and ends the process.
 *   - lc_exit on the owner's thread, as from a handler, goes on popping
 *     from where the chain is, so no handler runs twice. The process's exit
 *     status is the code of the lc_exit that empties the chain, the
 *     innermost one.
 *
 * A slot taken before the owner was set may not hold its handler yet when
 * the owner pops it: the thread that took it is between its
 * compare-and-swap and its store. The owner waits for the store, which
 * comes a few instructions later, as that thread runs lc_atexit with every
 * signal blocked: no signal handler, which could end the thread or make it
 * the owner, runs in between. For the same reason the owner blocks every
 * signal while it pops a slot, so that an lc_atexit in a signal handler on
 * its thread cannot take a slot between the pop and the read of the slot's
 * handler. It unblocks them before it runs the handler, which so runs with
 * the signal mask that lc_exit was called with.
 *
 * Returning from main calls lc_lifecycle_on_main_return(code), which is
 * lc_exit(code). Both arch/<arch>/start.S name it as a weak reference, so a
 * program that never calls lc_atexit or lc_exit links no lifecycle.o for
 * it: its _start finds the address 0 and goes straight to exit_group.
 */

#include <lightc/lifecycle.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <stdatomic.h>

static _Atomic(lc_atexit_func) handlers[LC_MAX_ATEXIT_HANDLERS];
static _Atomic(uint64_t) exit_state = 0;   /* owner << 32 | count */

#define STATE_OWNER_SHIFT 32

static inline uint32_t state_count(uint64_t state) {
    return (uint32_t)state;
}

static inline int32_t state_owner(uint64_t state) {
    return (int32_t)(uint32_t)(state >> STATE_OWNER_SHIFT);
}

/* Block every signal in the calling thread, keeping its mask in *old. */
static inline lc_sysret block_signals(uint64_t *old) {
    uint64_t all = UINT64_MAX;
    return lc_kernel_set_signal_mask(LC_SIG_BLOCK, &all, old);
}

static inline void restore_signals(const uint64_t *old) {
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, old, NULL);
}

lc_result lc_atexit(lc_atexit_func func) {
    /* The owner reads a NULL slot as one whose store has not come yet. */
    if (func == NULL)
        return lc_err(LC_ERR_INVAL);

    uint64_t old_mask = 0;
    lc_sysret blocked = block_signals(&old_mask);
    if (blocked < 0)
        return lc_result_from_sysret(blocked);

    lc_result result = lc_ok(0);
    int32_t self = 0;   /* this thread's id, asked for once an exit has begun */
    uint64_t state = atomic_load_explicit(&exit_state, memory_order_relaxed);
    for (;;) {
        int32_t owner = state_owner(state);
        if (owner != 0) {
            if (self == 0)
                self = lc_kernel_get_thread_id();
            if (owner != self) {
                result = lc_err(LC_ERR_BUSY);
                break;
            }
        }
        uint32_t n = state_count(state);
        if (n >= LC_MAX_ATEXIT_HANDLERS) {
            result = lc_err(LC_ERR_FULL);
            break;
        }
        /* Expects the word as read, owner and all, so it fails if an exit
         * began since. */
        if (atomic_compare_exchange_weak_explicit(&exit_state, &state, state + 1,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {
            atomic_store_explicit(&handlers[n], func, memory_order_release);
            break;
        }
    }
    restore_signals(&old_mask);
    return result;
}

/* End the calling thread, which is not the exit's owner, and not the
 * process. With every signal blocked first, no handler runs on it any
 * more, and a signal sent to the process goes to a thread that can take
 * it. */
static _Noreturn void end_this_thread(int code) {
    uint64_t ignored = 0;
    (void)block_signals(&ignored);
    for (;;)
        (void)lc_syscall1(SYS_exit, code);
}

/* Make the calling thread the exit's owner, or find that it is. A thread
 * that is not, as another began the exit, does not return: it ends itself
 * with status code. */
static void exit_begin(int code) {
    int32_t self = lc_kernel_get_thread_id();
    uint64_t state = atomic_load_explicit(&exit_state, memory_order_acquire);
    for (;;) {
        int32_t owner = state_owner(state);
        if (owner == self)
            return;                     /* re-entry: go on with the chain */
        if (owner != 0)
            end_this_thread(code);
        uint64_t owned = state | ((uint64_t)(uint32_t)self << STATE_OWNER_SHIFT);
        if (atomic_compare_exchange_weak_explicit(&exit_state, &state, owned,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire))
            return;
    }
}

/* Wait a moment for another thread's store to a slot it has taken. */
static void wait_for_store(uint32_t *rounds) {
    if (*rounds < 64) {
        (void)lc_syscall0(SYS_sched_yield);
    } else {
        /* A thread of higher priority yields to no lower one on its CPU:
         * sleep, so that the storing thread gets to run. */
        lc_timespec moment = { .seconds = 0, .nanoseconds = 1000 * 1000 };
        (void)lc_kernel_sleep(&moment);
    }
    (*rounds)++;
}

/* Take the top handler off the stack: NULL when the stack is empty. Only
 * the owner calls it. */
static lc_atexit_func exit_pop(void) {
    uint64_t old_mask = 0;
    bool blocked = block_signals(&old_mask) >= 0;
    lc_atexit_func func = NULL;
    uint64_t state = atomic_load_explicit(&exit_state, memory_order_acquire);
    while (state_count(state) > 0) {
        if (!atomic_compare_exchange_weak_explicit(&exit_state, &state, state - 1,
                                                   memory_order_acq_rel,
                                                   memory_order_acquire))
            continue;
        uint32_t slot = state_count(state) - 1;
        uint32_t rounds = 0;
        while ((func = atomic_exchange_explicit(&handlers[slot], NULL,
                                                memory_order_acquire)) == NULL)
            wait_for_store(&rounds);
        break;
    }
    if (blocked)
        restore_signals(&old_mask);
    return func;
}

/* Run the handlers, the top one first, until none is left. Only the owner
 * calls it. */
static void exit_run_handlers(void) {
    lc_atexit_func func;
    while ((func = exit_pop()) != NULL)
        func();
}

void lc_exit(int code) {
    exit_begin(code);
    exit_run_handlers();
    lc_kernel_exit(code);
}

/*
 * Run the exit handlers and end the process with main's value, code, as
 * lc_exit(code) does: what returning from main does. Both
 * arch/<arch>/start.S call it after main, through a weak reference, so it
 * is linked only into a program that links lifecycle.o for lc_atexit or
 * lc_exit; in any other _start makes the exit_group itself. No header
 * declares it, as no program calls it.
 */
void lc_lifecycle_on_main_return(int code);

void lc_lifecycle_on_main_return(int code) {
    lc_exit(code);
}

static void shutdown_handler(int signo) {
    (void)signo;
    /* Ignore a shutdown signal that comes, on any thread, once an exit has
     * begun, so that the exit in progress finishes rather than being cut
     * short. */
    if (state_owner(atomic_load_explicit(&exit_state, memory_order_acquire)) != 0)
        return;
    lc_exit(0);
}

void lc_lifecycle_enable_shutdown_signals(void) {
    lc_on_shutdown(shutdown_handler);
}
