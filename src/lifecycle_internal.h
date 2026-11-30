/*
 * lifecycle_internal.h — what src/lifecycle.c gives the library's other
 * sources and its tests, and no program may use: the state of the
 * shutdown signals, the steps that set them up, and the hook that sets
 * the lifecycle right in a fork's child.
 *
 * No lightc header declares these, so they are no public function, and
 * api/index.md has no row for them; liblightc.a defines them. src/process.c
 * reaches lc_lifecycle_blocked_signals and lc_lifecycle_fork_child through
 * weak references, declared there, so that a program that forks or execs
 * but never uses the lifecycle links no lifecycle.o: lightbox is one. Any
 * other source that must not pull lifecycle.o into such a program, as
 * lc_process_spawn's will, names them the same way. A test reaches them
 * by including "../src/lifecycle_internal.h".
 */

#ifndef LIGHTC_SRC_LIFECYCLE_INTERNAL_H
#define LIGHTC_SRC_LIFECYCLE_INTERNAL_H

#include <lightc/types.h>
#include <stdbool.h>

/*
 * The signals that the setup of the shutdown signals blocked: those of its
 * set, SIGTERM, SIGINT and with LC_SHUTDOWN_HANGUP SIGHUP, that the thread
 * that set them up had not blocked already, as a mask, signal n at bit
 * n - 1. 0 while they are not set up, as in a program that never sets
 * them up, so 0 says that lightc blocked nothing, and a child of a fork
 * has its own, 0 again, as its hook unblocks them.
 *
 * A thread that starts a process, or a new image, with the mask that a
 * thread of the program had before the block unblocks these: in the child,
 * or before the execve, as lc_kernel_execute does, the child of
 * lc_kernel_fork gets it from lc_lifecycle_fork_child, and as
 * lc_process_spawn's child will, from the mask its caller had. It reads
 * the state with one atomic load and writes nothing, so the child of a
 * raw clone, and a vfork child, may call it.
 */
uint64_t lc_lifecycle_blocked_signals(void);

/*
 * The lifecycle's fork hook: run in the child of lc_kernel_fork, and of
 * lc_kernel_clone without CLONE_VM, on its one thread, after the heap's
 * and the thread module's hooks and before the program's, as
 * src/process.c's fork_child calls it.
 *
 *   - When an exit had begun in the parent, its owner, a thread that the
 *     child does not have, is replaced by the child's thread, which so
 *     owns the exit there: its lc_exit, or a return from the handler that
 *     forked, goes on with the handlers that the parent had not yet
 *     popped, and lc_atexit on another thread of the child gives
 *     LC_ERR_BUSY, as in the parent. This costs a gettid, and only then.
 *   - When the shutdown signals were set up, it unblocks in the child
 *     those that the setup blocked, and the child has none set up: no
 *     watcher, which was a thread of the parent, and no state, so that it
 *     may set them up again. A signalfd of lc_lifecycle_shutdown_fd stays
 *     open in the child, as the program's fd.
 *
 * A child of a program that never set the shutdown signals up, and never
 * began an exit, runs it without a system call.
 */
void lc_lifecycle_fork_child(void);

/*
 * The first step of a setup of the shutdown signals, which
 * lc_lifecycle_shutdown_fd and the enable functions take: check flags,
 * which may hold LC_SHUTDOWN_HANGUP and nothing else, claim the setup for
 * this call, which fails with LC_ERR_ALREADY when the process has them set
 * up or another call is setting them up, check that no lc_thread runs
 * beside the caller (LC_ERR_BUSY), and block the set in the calling
 * thread, keeping the bits it blocked for lc_lifecycle_blocked_signals.
 * On success *set holds the set, and the caller must end the setup with
 * lc_lifecycle_shutdown_end. On an error nothing has changed.
 */
[[nodiscard]] lc_result lc_lifecycle_shutdown_begin(uint32_t flags, uint64_t *set);

/*
 * End a setup that lc_lifecycle_shutdown_begin began, on the same thread:
 * with done true the shutdown signals are set up, and later calls get
 * LC_ERR_ALREADY; with done false, as when its watcher or its fd could not
 * be made, the block is undone, the calling thread's mask as it was, and
 * a later call may set them up again.
 */
void lc_lifecycle_shutdown_end(bool done);

#endif /* LIGHTC_SRC_LIFECYCLE_INTERNAL_H */
