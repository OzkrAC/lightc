#ifndef LIGHTC_LIFECYCLE_H
#define LIGHTC_LIFECYCLE_H

#include <lightc/types.h>

/* Maximum number of atexit handlers */
#define LC_MAX_ATEXIT_HANDLERS 32

/* Register a cleanup function to be called on exit */
typedef void (*lc_atexit_func)(void);

/* Register a cleanup function.
 *
 * It runs at lc_exit, or when main returns, before the handlers
 * registered before it. Up to LC_MAX_ATEXIT_HANDLERS can be registered at
 * a time: LC_ERR_FULL past that. A handler may register another while the
 * handlers run, and it runs next, in the slot that the running one freed.
 * Once an exit has begun on another thread, the call returns LC_ERR_BUSY
 * and registers nothing. NULL gives LC_ERR_INVAL. It blocks every signal
 * of the calling thread while it takes the slot. */
[[nodiscard]] lc_result lc_atexit(lc_atexit_func func);

/* Exit the process, running all registered atexit handlers first.
 * Handlers are called in reverse registration order (LIFO), each once.
 *
 * The first thread to call it, or to return from main, owns the exit: it
 * runs the handlers, until none is left, then ends the process with
 * exit_group(code). A call on another thread while it does ends only that
 * thread, with every signal blocked, and the process exits with the
 * owner's code. A call on the owner's thread, as from a handler, goes on
 * with the handlers that are left, and the process exits with its code. */
void lc_exit(int code) __attribute__((noreturn));

/* --- Fork hooks --- */

/* Maximum number of lc_atfork registrations */
#define LC_MAX_ATFORK_HANDLERS 16

/* A hook that lc_atfork registers */
typedef void (*lc_atfork_func)(void);

/* Register hooks to run around each fork of lc_kernel_fork, and each
 * clone of lc_kernel_clone without CLONE_VM.
 *
 * prepare runs on the forking thread before the clone, those registered
 * last first, before the heap's own hook takes the heap's locks. parent
 * runs in the parent after the clone, whether it made a child or failed,
 * once the heap's hook has released them, in the order of registration.
 * child runs in the child, on its one thread, after the heap's child
 * hook, in the order of registration: before lc_kernel_fork returns 0
 * there, or on the child's stack before lc_kernel_clone's fn, so that
 * stack must hold it too. So each may allocate, log and make system calls.
 * Any of the three may be NULL, but not all: that gives LC_ERR_INVAL.
 *
 * Up to LC_MAX_ATFORK_HANDLERS registrations: LC_ERR_FULL past that.
 * None can be removed, and a child keeps its parent's. Threads may
 * register at once, and while another thread forks: a fork that begins
 * after the call has returned runs the hooks, and one that began before
 * runs none of them, so a hook that a hook registers runs from the next
 * fork. The call blocks every signal of the calling thread while it takes
 * and fills its slot; when rt_sigprocmask fails, it returns that error and
 * registers nothing.
 *
 * A hook must not fork with lc_kernel_fork, or lc_kernel_clone without
 * CLONE_VM: that fork would run every hook again while this one's have
 * run only in part, so a prepare hook that takes a lock of the program's,
 * for its parent and child hooks to release, would wait for it for ever.
 * The prepare hooks of forks on two threads may run at the same time. No
 * hook runs for a CLONE_VM clone or a raw clone. */
[[nodiscard]] lc_result lc_atfork(lc_atfork_func prepare, lc_atfork_func parent,
                                  lc_atfork_func child);

/* Install signal handlers so SIGTERM/SIGINT trigger the atexit chain.
 * Must be called after setting up any atexit handlers. */
void lc_lifecycle_enable_shutdown_signals(void);

#endif
