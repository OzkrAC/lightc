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

/* --- Shutdown signals --- */

/* lc_lifecycle_enable_shutdown_signals_ex's and lc_lifecycle_shutdown_fd's
 * flag: SIGHUP is a shutdown signal too, beside SIGTERM and SIGINT. */
#define LC_SHUTDOWN_HANGUP  1

/*
 * Make SIGTERM and SIGINT run the exit handlers, on a thread of lightc's,
 * and then end the process by the signal.
 *
 * It blocks them in the calling thread, from which every thread made
 * later inherits the block, and starts a watcher: a thread of
 * lc_thread_create, with LC_DEFAULT_STACK_SIZE, that waits for them with
 * rt_sigtimedwait. It returns once the watcher runs. When one is sent to
 * the process, the watcher takes it and calls lc_exit_by_signal with it:
 * the handlers run on the watcher, in normal context and not in a signal
 * handler, so a handler may allocate, log, and wait for a lock that the
 * interrupted code holds, as any thread may. Then the process ends by
 * that signal, as it would have without the call, so its parent's wait
 * gives WIFSIGNALED with it, and a shell stops a script on a Ctrl-C.
 *
 * Once an exit has begun, by such a signal or by an lc_exit or a return
 * from main on any thread, a shutdown signal that comes ends the process
 * at once, by its default action, with the handlers cut short: so a
 * second Ctrl-C ends a handler that waits for ever, and a supervisor's
 * SIGTERM an exit that takes too long. Those already pending as the
 * watcher's exit begins come with the first, and end nothing.
 *
 * From the call on the signals are lightc's: a handler the program
 * installs for one does not run, and once the watcher's exit begins each
 * is reset to SIG_DFL, but one the program ignores, as a shell has a
 * background job ignore SIGINT and nohup SIGHUP, stays ignored and never
 * comes. A signal sent to one thread alone, with tgkill, stays pending on
 * that thread, blocked, and is not taken. The child of lc_kernel_fork,
 * and of lc_kernel_clone without CLONE_VM, starts with them as they were
 * before the block, and has none set up, and so does an image that
 * lc_kernel_execute starts; see <lightc/syscall.h> for the clones that
 * restore nothing.
 *
 * It returns LC_ERR_BUSY, and changes nothing, while another lc_thread
 * runs: one of lc_thread_create or lc_thread_create_with_stack that has
 * not yet returned from its function, or that ended itself with SYS_exit
 * and has not been joined, as it kept the mask it had, and a signal could
 * go to it. An lc_thread that calls it counts too, as the main thread runs
 * beside it. A thread made another way, by a raw clone or by
 * lc_kernel_clone with CLONE_VM, is not counted: it must block the signals
 * itself first, or be gone. A second call, of this or of
 * lc_lifecycle_enable_shutdown_signals_ex or lc_lifecycle_shutdown_fd,
 * returns LC_ERR_ALREADY and changes nothing, as the watcher is an
 * lc_thread itself; in a child of fork they are not set up, and the
 * child may call it. When the watcher cannot be made it returns that
 * error, as LC_ERR_NOMEM or LC_ERR_AGAIN, with the mask as it was. A
 * signal handler must not call it.
 */
[[nodiscard]] lc_result lc_lifecycle_enable_shutdown_signals(void);

/* Make the shutdown signals run the exit handlers as
 * lc_lifecycle_enable_shutdown_signals does, with SIGHUP among them when
 * flags has LC_SHUTDOWN_HANGUP. Any other flag gives LC_ERR_INVAL. */
[[nodiscard]] lc_result lc_lifecycle_enable_shutdown_signals_ex(uint32_t flags);

/*
 * Block the shutdown signals and get a signalfd that reads them, for a
 * program that waits for them itself: value = the fd.
 *
 * It blocks SIGTERM and SIGINT, and SIGHUP with LC_SHUTDOWN_HANGUP, as
 * lc_lifecycle_enable_shutdown_signals does, and refuses as it does, but
 * starts no watcher: an event loop reads the fd beside its other fds, with
 * lc_signal_fd_read, and a supervisor that drops privileges can pass a
 * signal on to its children before it ends. lc_exit_by_signal with the
 * signal read then runs the handlers and ends the process by it, as the
 * watcher does. flags may also hold LC_SIGNAL_FD_NONBLOCK and
 * LC_SIGNAL_FD_INHERIT of <lightc/signal.h>, as lc_signal_fd_create takes
 * them: the fd is close-on-exec unless it has the second. Any other flag
 * gives LC_ERR_INVAL. The fd is the program's to read and close, and a
 * child of fork keeps it, with the signals unblocked.
 */
[[nodiscard]] lc_result lc_lifecycle_shutdown_fd(uint32_t flags);

/*
 * Run the exit handlers, then end the process by signal signo, as its
 * default action does.
 *
 * As lc_exit, the calling thread becomes the exit's owner and runs the
 * handlers, or goes on with them when it owns the exit already, as from a
 * handler. When the shutdown signals are set up, it first takes those of
 * them that are pending, and resets those that their setup blocked to
 * SIG_DFL, but one that is ignored, and unblocks them in the calling
 * thread, so that one that comes while the handlers run ends the process
 * at once. Then it resets signo to SIG_DFL, unblocks it in the calling
 * thread and sends it there with tgkill, so that the process ends by it,
 * with a core for a signal whose default action dumps one, and the
 * parent's wait gives WIFSIGNALED with signo. When the process lives on,
 * as the init of a pid namespace does, which the kernel spares a signal it
 * sends itself under SIG_DFL, it ends with exit_group(128 + signo), the
 * status a shell gives a process that signo ended.
 *
 * signo is a signal from 1 to LC_SIGNAL_MAX. For SIGCHLD, SIGCONT,
 * SIGURG, SIGWINCH, SIGSTOP, SIGTSTP, SIGTTIN and SIGTTOU, whose default
 * action does not end the process, it sends nothing and ends it with
 * exit_group(128 + signo), and it does so too for a number outside that
 * range, of which the parent sees the low 8 bits. On a thread that does
 * not own an exit that another thread has begun, it runs no handler and
 * ends the process at once, as a shutdown signal then does: lc_exit
 * would end only that thread.
 */
void lc_exit_by_signal(int signo) __attribute__((noreturn));

#endif
