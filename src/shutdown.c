/*
 * lightc — the shutdown watcher: lc_lifecycle_enable_shutdown_signals
 *
 * A source of its own, apart from src/lifecycle.c, as the watcher is a
 * thread of lc_thread_create: a program that calls the two enable
 * functions links thread.o for it, as it then runs a thread, while one
 * that uses only lc_atexit, lc_exit, lc_exit_by_signal or
 * lc_lifecycle_shutdown_fd links lifecycle.o and no thread.o.
 *
 * The setup is src/lifecycle.c's: lc_lifecycle_shutdown_begin blocks the
 * set in the calling thread, the only one that runs, and the watcher made
 * then starts with that thread's mask, the set blocked in it too. So a
 * shutdown signal sent to the process stays pending, and the watcher takes
 * it with rt_sigtimedwait, in normal context: no handler runs for it, and
 * no fd is needed, which the program could close under the watcher. A
 * handler of another signal of the program's may run on the watcher, as
 * on any of its threads, and only makes the wait start again. With the
 * signal taken, the watcher calls lc_exit_by_signal, which runs the exit
 * handlers on it and ends the process.
 *
 * The enable returns once the watcher runs, so that the thread's start is
 * over: qemu-user 8.2 hangs the child of a fork made while another thread
 * of the process is starting one, and a program may fork at once.
 */

#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <stdatomic.h>
#include "lifecycle_internal.h"

/* The watcher, which nothing joins, as the process ends first. */
static lc_thread watcher;

/* 1 once the watcher runs, which its creator waits for. */
static _Atomic(int32_t) watcher_running;

/*
 * The watcher: arg is the set. When the wait fails for good, as when a
 * seccomp filter refuses rt_sigtimedwait, the signals the setup blocked
 * are unblocked on the watcher, which then sleeps: a shutdown signal then
 * takes the action it has on it, its default ending the process at once,
 * with no handler run, rather than staying pending for ever.
 */
static int32_t shutdown_watcher(void *arg) {
    uint64_t set = (uint64_t)(uintptr_t)arg;
    atomic_store_explicit(&watcher_running, 1, memory_order_release);
    (void)lc_kernel_futex_wake((int32_t *)&watcher_running, 1);

    for (;;) {
        lc_sysret signo = lc_kernel_wait_for_signal(&set, NULL, NULL);
        if (signo > 0)
            lc_exit_by_signal((int)signo);
        if (signo != -LC_ERR_INTR)
            break;
    }

    uint64_t blocked = lc_lifecycle_blocked_signals();
    (void)lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &blocked, NULL);
    for (;;) {
        lc_timespec day = { .seconds = 24 * 60 * 60, .nanoseconds = 0 };
        (void)lc_kernel_sleep(&day);
    }
}

/* Start the watcher, and wait until it runs. */
static lc_result start_watcher(uint64_t set) {
    atomic_store_explicit(&watcher_running, 0, memory_order_relaxed);
    lc_result r = lc_thread_create(&watcher, shutdown_watcher, (void *)(uintptr_t)set);
    if (lc_is_err(r))
        return r;
    while (atomic_load_explicit(&watcher_running, memory_order_acquire) == 0)
        (void)lc_kernel_futex_wait((int32_t *)&watcher_running, 0);
    return lc_ok(0);
}

lc_result lc_lifecycle_enable_shutdown_signals_ex(uint32_t flags) {
    uint64_t set = 0;
    lc_result r = lc_lifecycle_shutdown_begin(flags, &set);
    if (lc_is_err(r))
        return r;
    r = start_watcher(set);
    lc_lifecycle_shutdown_end(lc_is_ok(r));
    return lc_is_ok(r) ? lc_ok(0) : r;
}

lc_result lc_lifecycle_enable_shutdown_signals(void) {
    return lc_lifecycle_enable_shutdown_signals_ex(0);
}
