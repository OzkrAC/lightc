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

/* Install signal handlers so SIGTERM/SIGINT trigger the atexit chain.
 * Must be called after setting up any atexit handlers. */
void lc_lifecycle_enable_shutdown_signals(void);

#endif
