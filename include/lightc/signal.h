#ifndef LIGHTC_SIGNAL_H
#define LIGHTC_SIGNAL_H

#include <lightc/types.h>

/*
 * The standard signals, 1 to 31, by the kernel's names, each with its
 * default action as signal(7) gives it: Term ends the process, Core ends
 * it and dumps a core where cores are on, Ign does nothing, and Stop
 * stops it until an LC_SIGCONT. The numbers are the same on x86_64 and
 * aarch64: arm64 takes asm-generic/signal.h's, which x86_64's
 * asm/signal.h repeats, LC_SIGSTKFLT and LC_SIGPWR among them. Each
 * number has one name here: the kernel's other names, SIGIOT for SIGABRT,
 * SIGPOLL for SIGIO and SIGUNUSED for SIGSYS, are left out.
 *
 * Linux numbers its signals 1 to LC_SIGNAL_MAX, and those from 32 up are
 * the real-time signals, which have no names. Each function of this
 * header that takes a signal number returns LC_ERR_INVAL for one outside
 * that range, and then makes no system call.
 *
 * A signal sent with a value, as sigqueue sends one, carries the kernel's
 * siginfo_t that lc_queued_signal of <lightc/syscall.h> mirrors, with
 * SI_QUEUE as its code: lc_kernel_pidfd_send_signal sends one, and
 * lc_kernel_wait_for_signal can take one into it. A handler of
 * lc_signal_action, and a read of a signalfd, get its fields in an
 * lc_signal_info.
 */
#define LC_SIGHUP      1   /* Term: the terminal or its controlling process ended */
#define LC_SIGINT      2   /* Term: interrupt from the keyboard */
#define LC_SIGQUIT     3   /* Core: quit from the keyboard */
#define LC_SIGILL      4   /* Core: an illegal instruction */
#define LC_SIGTRAP     5   /* Core: a breakpoint or trap */
#define LC_SIGABRT     6   /* Core: abort */
#define LC_SIGBUS      7   /* Core: a bus error, as past the end of a mapped file */
#define LC_SIGFPE      8   /* Core: an arithmetic error, as a division by 0 */
#define LC_SIGKILL     9   /* Term, and cannot be caught, blocked or ignored */
#define LC_SIGUSR1    10   /* Term: the program's own */
#define LC_SIGSEGV    11   /* Core: an access that the mappings do not allow */
#define LC_SIGUSR2    12   /* Term: the program's own */
#define LC_SIGPIPE    13   /* Term: a write to a pipe or socket no one reads */
#define LC_SIGALRM    14   /* Term: a timer of ITIMER_REAL */
#define LC_SIGTERM    15   /* Term: a request to end */
#define LC_SIGSTKFLT  16   /* Term: a coprocessor's stack fault; never sent */
#define LC_SIGCHLD    17   /* Ign: a child ended, stopped or continued */
#define LC_SIGCONT    18   /* continues a stopped process; Ign in one that runs */
#define LC_SIGSTOP    19   /* Stop, and cannot be caught, blocked or ignored */
#define LC_SIGTSTP    20   /* Stop: stop from the keyboard */
#define LC_SIGTTIN    21   /* Stop: a background read from the terminal */
#define LC_SIGTTOU    22   /* Stop: a background write to the terminal, or tcsetattr */
#define LC_SIGURG     23   /* Ign: urgent data on a socket */
#define LC_SIGXCPU    24   /* Core: the limit of CPU time, RLIMIT_CPU, passed */
#define LC_SIGXFSZ    25   /* Core: the limit of a file's size, RLIMIT_FSIZE, passed */
#define LC_SIGVTALRM  26   /* Term: a timer of ITIMER_VIRTUAL */
#define LC_SIGPROF    27   /* Term: a timer of ITIMER_PROF */
#define LC_SIGWINCH   28   /* Ign: the terminal's window changed size */
#define LC_SIGIO      29   /* Term: an O_ASYNC descriptor is ready */
#define LC_SIGPWR     30   /* Term: the power is failing */
#define LC_SIGSYS     31   /* Core: a bad system call, as a seccomp filter's trap */

/* The highest signal number: a mask of the kernel's has one bit for each
 * of the 64 signals. */
#define LC_SIGNAL_MAX  64

/* Signal handler types */
typedef void (*lc_signal_handler)(int signo);
typedef void (*lc_crash_handler)(int signo);

/*
 * Install a handler for a specific signal. The handler gets the signal's
 * number. It is installed without SA_RESTART, so a signal that interrupts
 * a blocking system call ends it with EINTR, and it blocks no signal but
 * signo while it runs; lc_signal_action can restart the call, block more
 * and give the handler what the kernel tells of the signal. A number
 * outside 1 to LC_SIGNAL_MAX gives LC_ERR_INVAL; the kernel refuses
 * SIGKILL (9) and SIGSTOP (19) with it too.
 */
[[nodiscard]] lc_result lc_signal_handle(int signo, lc_signal_handler handler);

/* Block a signal. It is blocked in the calling thread only. A number
 * outside 1 to LC_SIGNAL_MAX gives LC_ERR_INVAL and leaves the thread's
 * mask as it was. */
[[nodiscard]] lc_result lc_signal_block(int signo);

/* Unblock a signal. It is unblocked in the calling thread only. A number
 * outside 1 to LC_SIGNAL_MAX gives LC_ERR_INVAL and leaves the thread's
 * mask as it was. */
[[nodiscard]] lc_result lc_signal_unblock(int signo);

/* Install a handler for the shutdown signals: SIGTERM and SIGINT. It runs
 * as a signal handler, on whatever thread the signal interrupts, so it may
 * call only what a handler may. Once lc_lifecycle_enable_shutdown_signals
 * or lc_lifecycle_shutdown_fd of <lightc/lifecycle.h> has set the signals
 * up, which blocks them, it no longer runs. */
void lc_on_shutdown(lc_signal_handler handler);

/* Ignore a signal */
[[nodiscard]] lc_result lc_signal_ignore(int signo);

/* Reset a signal to default behavior */
[[nodiscard]] lc_result lc_signal_reset(int signo);

/* --- Sets of signals --- */

/*
 * A set of signals, as the kernel's sigset_t holds it on x86_64 and
 * aarch64: signal n is bit n - 1 of bits. A set of {0} is empty, and
 * &set.bits is a mask that lc_kernel_set_signal_mask and
 * lc_kernel_create_signal_fd take.
 */
typedef struct {
    uint64_t bits;
} lc_signal_set;

/* Get a set that holds no signal. */
lc_signal_set lc_signal_set_empty(void);

/* Get the set of every signal, 1 to LC_SIGNAL_MAX. A mask of it blocks all
 * but SIGKILL and SIGSTOP, which the kernel never blocks. */
lc_signal_set lc_signal_set_full(void);

/* Add signal signo to *set. A number outside 1 to LC_SIGNAL_MAX gives
 * LC_ERR_INVAL and leaves *set as it was. */
[[nodiscard]] lc_result lc_signal_set_add(lc_signal_set *set, int signo);

/* Take signal signo out of *set. A number outside 1 to LC_SIGNAL_MAX
 * gives LC_ERR_INVAL and leaves *set as it was. */
[[nodiscard]] lc_result lc_signal_set_remove(lc_signal_set *set, int signo);

/* Tell whether set holds signal signo: false for a number outside 1 to
 * LC_SIGNAL_MAX. */
bool lc_signal_set_has(lc_signal_set set, int signo);

/* --- Handlers that get what the kernel tells of a signal --- */

/*
 * The record of one signal: the kernel's struct signalfd_siginfo, 128
 * bytes, which <lightc/syscall.h> defines with its fields. A read of a
 * signalfd gives one per signal, and a handler of lc_signal_action gets
 * the same record, filled as signalfd fills it.
 */
typedef struct lc_signal_info lc_signal_info;

/*
 * A handler that lc_signal_action installs. It gets the signal's number,
 * what the kernel tells of the signal, and context, the kernel's
 * ucontext_t of the code the signal interrupted, which the handler may
 * read and change. info points into the handler's stack frame, so it is
 * valid until the handler returns.
 */
typedef void (*lc_signal_action_handler)(int signo, const lc_signal_info *info, void *context);

/* lc_signal_action's flag to restart a system call that the handler
 * interrupted, where the kernel can, instead of ending it with EINTR: the
 * kernel's SA_RESTART. */
#define LC_SIGNAL_RESTART  0x10000000U

/*
 * Install a handler for signal signo that gets what the kernel tells of
 * each signal. lightc installs a handler of its own with SA_SIGINFO, which
 * fills an lc_signal_info from the kernel's siginfo_t as a signalfd read
 * fills it, and calls handler with it. While handler runs, signo and the
 * signals of mask are blocked, besides those already blocked.
 *
 * flags is 0 or LC_SIGNAL_RESTART. Without LC_SIGNAL_RESTART the handler
 * is installed as lc_signal_handle installs one, so a signal that
 * interrupts a blocking system call ends it with EINTR. With it, the
 * kernel restarts the call where it can, as signal(7) lists.
 *
 * A number outside 1 to LC_SIGNAL_MAX, a NULL handler or another flag
 * gives LC_ERR_INVAL, and so does SIGKILL (9) or SIGSTOP (19), which the
 * kernel refuses; the signal's handling is then as it was. Each signal has
 * one handler of lc_signal_action: a call replaces the one before it.
 * lc_signal_handle, lc_signal_ignore and lc_signal_reset replace what this
 * installs, as it replaces what they install: the last call for a signal
 * decides. lightc's handler makes no system call, takes no lock and
 * allocates nothing, so what handler may do is what any signal handler may.
 */
[[nodiscard]] lc_result lc_signal_action(int signo, lc_signal_action_handler handler,
                                         lc_signal_set mask, uint32_t flags);

/* --- Crash handlers --- */

/*
 * Install a handler for the crash signals: SIGSEGV, SIGBUS, SIGABRT,
 * SIGILL, SIGFPE, SIGTRAP and SIGSYS. It runs once, on the thread that
 * crashed, on that thread's alternate signal stack, so a stack overflow
 * runs it too; then the process ends by the signal, as if no handler had
 * been installed: a parent's wait sees WIFSIGNALED with the signal, and a
 * core is dumped where cores are on.
 *
 * lightc installs a trampoline of its own for the seven signals, with
 * SA_SIGINFO, SA_ONSTACK, SA_NODEFER, SA_RESETHAND and every signal in its
 * mask. It calls handler with the signal's number; when handler returns,
 * it gives the signal its default action, unblocks it and sends it to its
 * own thread with tgkill, so the process ends by it. Where the kernel
 * spares the process that signal, as it spares the init of a pid
 * namespace one it sends itself, it ends it with exit_group(128 + signo).
 * handler may end the process itself instead, as with lc_kernel_exit.
 *
 * The handler runs at most once in the process, with every signal
 * blocked. A fault inside it ends the process at once by that fault's
 * signal, as the kernel gives a fault it finds blocked its default action;
 * lc_panic and a failed lc_assert inside it end the process by SIGABRT,
 * without running it again; and a crash on another thread while it runs
 * ends the process at once by that thread's signal. It must do only what
 * any signal handler may: what api/index.md marks clone-safe, with objects
 * the code it interrupted is not using.
 *
 * A thread of lc_thread_create has an alternate stack of its own, beside
 * its stack. lc_on_crash maps one for the calling thread when that has
 * none, as main has none until then, so call it from main; one the
 * program set is kept. A coroutine runs on the alternate stack of the
 * thread that runs it. A thread made another way, by lc_kernel_clone with
 * CLONE_VM or by a raw clone, starts with none: there the handler runs on
 * the crashing stack, and not on an overflow of it, unless that thread
 * calls lc_on_crash, or sets one with lc_kernel_set_signal_stack.
 *
 * A child of fork keeps the handler and its thread's alternate stack. The
 * child of lc_process_spawn gives every signal with a handler its default
 * action before it unblocks any, so the handler never runs there, and an
 * exec gives them all their default action. The last call for a signal
 * decides: lc_signal_handle, lc_signal_action, lc_signal_ignore and
 * lc_signal_reset replace the trampoline for theirs, and a later
 * lc_on_crash or lc_on_crash_info replaces the handler. A NULL handler
 * gives the seven signals their default action back.
 *
 * LC_ERR_NOMEM when the alternate stack cannot be mapped, and the error
 * of sigaltstack or rt_sigaction when one fails: the signals then keep
 * the handling they had.
 */
[[nodiscard]] lc_result lc_on_crash(lc_crash_handler handler);

/*
 * Install a handler for the crash signals that gets what the kernel tells
 * of the crash: as lc_on_crash, but handler gets the signal's number, an
 * lc_signal_info filled as a read of a signalfd fills it, and the kernel's
 * ucontext_t of the code that crashed, as a handler of lc_signal_action
 * does. For a fault, info->code is its kind, such as SEGV_MAPERR, and
 * info->addr the address that faulted; for a signal a process sent, as
 * lc_panic sends SIGABRT, info->pid and info->uid are the sender's; for
 * the SIGSYS of a seccomp filter, info->syscall, info->arch and
 * info->call_addr say which call it trapped. The context holds the
 * registers of the code that crashed, its program counter and stack
 * pointer among them; a change to them changes nothing, as the process
 * ends when the handler returns. A NULL handler gives the seven signals
 * their default action back, as lc_on_crash's does.
 */
[[nodiscard]] lc_result lc_on_crash_info(lc_signal_action_handler handler);

/* --- Signals read from a descriptor: signalfd --- */

/* Flags for lc_signal_fd_create. LC_SIGNAL_FD_NONBLOCK is the kernel's
 * SFD_NONBLOCK. LC_SIGNAL_FD_INHERIT is lightc's own and never reaches the
 * kernel: the fd is then not close-on-exec, for a program that hands it
 * to one it execs. */
#define LC_SIGNAL_FD_NONBLOCK  04000
#define LC_SIGNAL_FD_INHERIT   0x40000000

/*
 * Create a signalfd, a descriptor that reads the signals of set, as
 * signalfd4 does. value = fd. Each read takes pending signals of set and
 * gives an lc_signal_info for each. It is close-on-exec unless flags has
 * LC_SIGNAL_FD_INHERIT, and its reads wait for a signal unless flags has
 * LC_SIGNAL_FD_NONBLOCK. Another flag gives LC_ERR_INVAL.
 *
 * A signal stays pending for the fd only while it is blocked: block set
 * first, with lc_signal_block for each signal of it or with
 * lc_kernel_set_signal_mask(LC_SIG_BLOCK, &set.bits, &old) for all of it.
 * One that is not blocked goes to its handler or its default action
 * instead, and the default of most ends the process. The mask is each
 * thread's own, and a new thread starts with its creator's, so a program
 * with threads blocks set before it makes them. A read gives the signals
 * pending for the process, and those sent to the reading thread alone, as
 * lc_kernel_send_thread_signal sends them, but no other thread's. The
 * kernel leaves SIGKILL and SIGSTOP out of set.
 */
[[nodiscard]] lc_result lc_signal_fd_create(lc_signal_set set, int32_t flags);

/*
 * Read signals from the signalfd fd into infos, which has room for count
 * records. value = the number of records read: as many signals as are
 * pending, up to count, so fewer than count when fewer were pending. While
 * none is pending the read waits, or on a non-blocking fd it gives 0 at
 * once, so value is 0 only then. Each record is a whole lc_signal_info,
 * whose fields <lightc/syscall.h> defines. A count of 0 gives
 * LC_ERR_INVAL, with no system call made. A handler that interrupts the
 * wait, unless lc_signal_action installed it with LC_SIGNAL_RESTART, ends
 * it with LC_ERR_INTR, and the caller decides whether to wait again.
 */
[[nodiscard]] lc_result lc_signal_fd_read(int32_t fd, lc_signal_info *infos, size_t count);

#endif
