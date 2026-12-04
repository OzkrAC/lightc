/*
 * lightc — the exit handlers: lc_atexit, lc_exit, and main's return; the
 * shutdown signals' state, lc_lifecycle_shutdown_fd and lc_exit_by_signal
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
 *
 * The shutdown signals, SIGTERM, SIGINT and SIGHUP on opt-in, are taken
 * in normal context, never in a signal handler: a setup blocks them in
 * the only thread there is, so that every thread made later inherits the
 * block and none takes them, and a signal sent to the process stays
 * pending until a thread takes it on purpose. Either lightc's watcher, a
 * thread that src/shutdown.c starts and that waits for them with
 * rt_sigtimedwait, or the program, which reads them from the signalfd of
 * lc_lifecycle_shutdown_fd, then calls lc_exit_by_signal. That runs the
 * handlers on its own thread, through exit_claim and exit_run_handlers as
 * lc_exit does, and ends the process by the signal's default action,
 * where the old handler of lc_lifecycle_enable_shutdown_signals ran the
 * whole chain inside the handler, in the middle of whatever the signal
 * had interrupted, and exited with status 0.
 *
 * The setup keeps, in shutdown_blocked, the signals it blocked that the
 * thread had not blocked already. Those are what a new process or image
 * gets back: src/process.c's fork child hook calls
 * lc_lifecycle_fork_child, which unblocks them, and lc_kernel_execute
 * unblocks them before the execve, both through weak references, so that
 * a program that never sets the signals up sees no change to its mask,
 * and one that never uses the lifecycle links no lifecycle.o. The setup
 * refuses, with LC_ERR_BUSY, while any lc_thread runs, as such a thread
 * would not inherit the block: lc_thread_live_count, which it reads
 * through a weak reference, so that a program that uses the lifecycle but
 * makes no thread links no thread.o, as without it no lc_thread can exist.
 */

#include <lightc/lifecycle.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <stdatomic.h>
#include "lifecycle_internal.h"
#include "signal_internal.h"   /* lc_signal_raise_default */
#include "thread_internal.h"   /* lc_thread_live_count */

/* The thread module's count of live threads, in thread.c, as a weak
 * reference: 0, its address, when the program links no thread.o. */
[[gnu::weak]] uint32_t lc_thread_live_count(void);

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

/* Make the calling thread the exit's owner, or find that it is: true. False
 * when another thread began the exit, and owns it. */
static bool exit_claim(void) {
    int32_t self = lc_kernel_get_thread_id();
    uint64_t state = atomic_load_explicit(&exit_state, memory_order_acquire);
    for (;;) {
        int32_t owner = state_owner(state);
        if (owner == self)
            return true;                /* re-entry: go on with the chain */
        if (owner != 0)
            return false;
        uint64_t owned = state | ((uint64_t)(uint32_t)self << STATE_OWNER_SHIFT);
        if (atomic_compare_exchange_weak_explicit(&exit_state, &state, owned,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire))
            return true;
    }
}

/* Make the calling thread the exit's owner, or find that it is. A thread
 * that is not, as another began the exit, does not return: it ends itself
 * with status code. */
static void exit_begin(int code) {
    if (!exit_claim())
        end_this_thread(code);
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
 * is linked only into a program that links lifecycle.o for lc_atexit,
 * lc_exit or the shutdown signals; in any other _start makes the
 * exit_group itself. No header declares it, as no program calls it.
 */
void lc_lifecycle_on_main_return(int code);

void lc_lifecycle_on_main_return(int code) {
    lc_exit(code);
}

/* --- The shutdown signals --- */

/*
 * The state of the setup, which lc_lifecycle_shutdown_begin and
 * lc_lifecycle_shutdown_end change:
 *
 *   shutdown_state    SHUTDOWN_NONE until a setup claims it, SHUTDOWN_CLAIMED
 *                     while that setup runs, on one thread, SHUTDOWN_DONE
 *                     once the signals are set up, for the rest of the
 *                     process's life
 *   shutdown_set      the set the setup blocked, 0 while there is none
 *   shutdown_blocked  those of the set that the setup's thread had not
 *                     blocked before it: what lc_lifecycle_blocked_signals
 *                     gives, and a child gets back
 *
 * A setup runs while no lc_thread runs beside it, so no other thread of
 * lightc's reads the set while it changes; but a thread made another way
 * may call lc_kernel_execute, and a signal handler may, so the set and the
 * blocked signals are atomics, read and written whole. A fork's child,
 * which has one thread, puts them back to NONE and 0.
 */
enum { SHUTDOWN_NONE, SHUTDOWN_CLAIMED, SHUTDOWN_DONE };

static _Atomic(uint32_t) shutdown_state = SHUTDOWN_NONE;
static _Atomic(uint64_t) shutdown_set = 0;
static _Atomic(uint64_t) shutdown_blocked = 0;

/* The bit of signal signo in a mask. */
static inline uint64_t signal_mask_bit(int signo) {
    return (uint64_t)1 << (signo - 1);
}

uint64_t lc_lifecycle_blocked_signals(void) {
    /* A plain read of the atomic, a load whole, as the child of a raw
     * clone may read it: it takes no address of the library's state. */
    return shutdown_blocked;
}

lc_result lc_lifecycle_shutdown_begin(uint32_t flags, uint64_t *set) {
    if ((flags & ~(uint32_t)LC_SHUTDOWN_HANGUP) != 0)
        return lc_err(LC_ERR_INVAL);

    uint32_t none = SHUTDOWN_NONE;
    if (!atomic_compare_exchange_strong_explicit(&shutdown_state, &none, SHUTDOWN_CLAIMED,
                                                 memory_order_acquire, memory_order_relaxed))
        return lc_err(LC_ERR_ALREADY);

    /* A thread of lc_thread_create that runs now kept the mask it had, and
     * a shutdown signal could go to it, to its handler or default action.
     * Without thread.o there is none. */
    if (lc_thread_live_count && lc_thread_live_count() != 0) {
        atomic_store_explicit(&shutdown_state, SHUTDOWN_NONE, memory_order_release);
        return lc_err(LC_ERR_BUSY);
    }

    uint64_t signals = signal_mask_bit(LC_SIGTERM) | signal_mask_bit(LC_SIGINT);
    if (flags & LC_SHUTDOWN_HANGUP) signals |= signal_mask_bit(LC_SIGHUP);
    uint64_t before = 0;
    lc_sysret blocked = lc_kernel_set_signal_mask(LC_SIG_BLOCK, &signals, &before);
    if (blocked < 0) {
        atomic_store_explicit(&shutdown_state, SHUTDOWN_NONE, memory_order_release);
        return lc_result_from_sysret(blocked);
    }
    atomic_store(&shutdown_set, signals);
    atomic_store(&shutdown_blocked, signals & ~before);
    *set = signals;
    return lc_ok(0);
}

void lc_lifecycle_shutdown_end(bool done) {
    if (done) {
        atomic_store_explicit(&shutdown_state, SHUTDOWN_DONE, memory_order_release);
        return;
    }
    uint64_t blocked = atomic_load(&shutdown_blocked);
    atomic_store(&shutdown_blocked, 0);
    atomic_store(&shutdown_set, 0);
    if (blocked != 0)
        (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &blocked, NULL);
    atomic_store_explicit(&shutdown_state, SHUTDOWN_NONE, memory_order_release);
}

lc_result lc_lifecycle_shutdown_fd(uint32_t flags) {
    const uint32_t fd_flags = LC_SIGNAL_FD_NONBLOCK | LC_SIGNAL_FD_INHERIT;
    if ((flags & ~(fd_flags | (uint32_t)LC_SHUTDOWN_HANGUP)) != 0)
        return lc_err(LC_ERR_INVAL);
    uint64_t set = 0;
    lc_result r = lc_lifecycle_shutdown_begin(flags & ~fd_flags, &set);
    if (lc_is_err(r))
        return r;
    r = lc_signal_fd_create((lc_signal_set){ set }, (int32_t)(flags & fd_flags));
    lc_lifecycle_shutdown_end(lc_is_ok(r));
    return r;
}

void lc_lifecycle_fork_child(void) {
    /* The owner of an exit begun in the parent is a thread the child does
     * not have: the child's one thread takes the exit over. */
    uint64_t state = atomic_load_explicit(&exit_state, memory_order_relaxed);
    if (state_owner(state) != 0) {
        uint64_t mine = (uint64_t)state_count(state) |
                        ((uint64_t)(uint32_t)lc_kernel_get_thread_id() << STATE_OWNER_SHIFT);
        atomic_store_explicit(&exit_state, mine, memory_order_relaxed);
    }

    /* The child starts as the parent's thread was before the setup: none
     * of the shutdown signals blocked by lightc, none set up. */
    uint64_t blocked = atomic_load_explicit(&shutdown_blocked, memory_order_relaxed);
    if (blocked != 0)
        (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &blocked, NULL);
    if (atomic_load_explicit(&shutdown_state, memory_order_relaxed) != SHUTDOWN_NONE) {
        atomic_store_explicit(&shutdown_blocked, 0, memory_order_relaxed);
        atomic_store_explicit(&shutdown_set, 0, memory_order_relaxed);
        atomic_store_explicit(&shutdown_state, SHUTDOWN_NONE, memory_order_relaxed);
    }
}

/*
 * Before the exit handlers run on a thread that ends the process by a
 * signal: when the shutdown signals are set up, take those of the set
 * already pending, which come with the one that began the exit, and give
 * those the setup blocked their default action, unless the program
 * ignores one, and unblock them in this thread. A shutdown signal that
 * comes later, while the handlers run, so ends the process at once: the
 * other threads still block it, and this one takes it under SIG_DFL.
 */
static void shutdown_release(void) {
    uint64_t set = atomic_load(&shutdown_set);
    if (set == 0)
        return;
    lc_timespec now = { .seconds = 0, .nanoseconds = 0 };
    for (int taken = 0; taken < LC_SIGNAL_MAX; taken++) {
        lc_sysret r = lc_kernel_wait_for_signal(&set, NULL, &now);
        if (r < 0 && r != -LC_ERR_INTR)
            break;
    }
    uint64_t blocked = atomic_load(&shutdown_blocked);
    if (blocked == 0)
        return;
    for (int signo = 1; signo <= LC_SIGNAL_MAX; signo++) {
        if ((blocked & signal_mask_bit(signo)) == 0)
            continue;
        lc_kernel_sigaction default_action = { .handler = SIG_DFL };
        lc_kernel_sigaction old = { 0 };
        if (lc_syscall4(SYS_rt_sigaction, signo, (int64_t)&default_action, (int64_t)&old, 8) == 0 &&
            old.handler == SIG_IGN)
            (void)lc_syscall4(SYS_rt_sigaction, signo, (int64_t)&old, 0, 8);
    }
    (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &blocked, NULL);
}

/* End the process by signal signo, or, when it is not ended so, with the
 * status a shell gives a process that signo ended. */
static _Noreturn void exit_raising(int signo) {
    lc_signal_raise_default(signo);
    for (;;)
        lc_kernel_exit((int32_t)(128u + (uint32_t)signo));
}

void lc_exit_by_signal(int signo) {
    /* An exit that another thread runs is cut short: a second request to
     * stop is to stop now. */
    if (!exit_claim())
        exit_raising(signo);
    shutdown_release();
    exit_run_handlers();
    exit_raising(signo);
}
