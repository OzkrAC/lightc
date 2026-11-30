#ifndef LIGHTC_PROCESS_H
#define LIGHTC_PROCESS_H

#include "types.h"

/*
 * Processes: pidfds, and waits for a child that decode how it ended.
 *
 * A pidfd is a file descriptor for one process, whatever later becomes of
 * its pid: lc_pidfd_send_signal through it never signals a process that
 * took the pid over, and lc_process_wait through it reaps that one child.
 * It reads as ready once the process has ended, so a poll can wait for
 * the end with a deadline. A child that has ended keeps its pid until it
 * is reaped, so a parent can open a pidfd for its child at any time until
 * it waits for it, and the pidfd is then surely that child's.
 *
 * A wait decodes the kernel's report into an lc_wait_status: whether the
 * child exited, with what exit status, or a signal killed it, and whether
 * it dumped core. lc_wait_status_exit_code gives the exit status a shell
 * would, 128 plus the signal for a signal's death. lc_process_wait waits
 * through a pidfd, and lc_process_wait_pid by pid, as wait4 does, for a
 * child that has no pidfd.
 *
 * Each function makes one system call, or none, and touches no state of
 * lightc's, so a signal handler can call it, and so can the child of a
 * raw clone.
 *
 * Without pidfds: pidfd_send_signal is from Linux 5.1, pidfd_open from
 * 5.3 and waitid's P_PIDFD from 5.4, each older than lightc's floor of
 * 5.10, but a seccomp filter can take one away, and
 * lc_probe_kernel(LC_KFEAT_PIDFD) tells whether it took pidfd_open. Then
 * lc_pidfd_open and lc_pidfd_send_signal fail with the filter's answer,
 * LC_ERR_NOSYS for ENOSYS or LC_ERR_PERM for EPERM, and neither falls back
 * to a pid, which could reach a process that took it over.
 * lc_process_wait_pid needs no pidfd, so it waits for children there too.
 *
 * <lightc/syscall.h> has the system calls these make, with every argument:
 * lc_kernel_pidfd_open, lc_kernel_pidfd_send_signal, which also sends a
 * value with the signal, and lc_kernel_waitid, which also gives what the
 * child used.
 */

/* Flag for lc_pidfd_open: the pidfd is non-blocking, so lc_process_wait
 * through it gives LC_ERR_AGAIN, instead of waiting, while the child has
 * not changed state. It is the kernel's PIDFD_NONBLOCK. */
#define LC_PIDFD_NONBLOCK  04000

/* Flags for lc_process_wait and lc_process_wait_pid, which always report a
 * child that has ended, and these changes too where flags asks. They are
 * the kernel's WNOHANG, WSTOPPED, WCONTINUED and WNOWAIT. */
#define LC_WAIT_NOHANG     0x00000001  /* do not wait: report a change, or none */
#define LC_WAIT_STOPPED    0x00000002  /* a child that a signal stopped */
#define LC_WAIT_CONTINUED  0x00000008  /* a stopped child that SIGCONT continued */
#define LC_WAIT_NOWAIT     0x01000000  /* leave the child as it was: the next wait reports it again */

/* What a wait reports of a child. */
typedef enum {
    LC_CHILD_RUNNING = 0,     /* with LC_WAIT_NOHANG: no change to report */
    LC_CHILD_EXITED = 1,      /* it ended itself, with the exit status code */
    LC_CHILD_KILLED = 2,      /* the signal `signal` ended it */
    LC_CHILD_STOPPED = 3,     /* the signal `signal` stopped it */
    LC_CHILD_CONTINUED = 4    /* SIGCONT continued it */
} lc_child_state;

/*
 * How a child ended or changed state, from the kernel's report: what a
 * wait status of wait4 holds, decoded.
 *
 *   state        what happened, as above.
 *   code         the exit status of a child that exited, 0 to 255: the
 *                low 8 bits of what it passed to exit. 0 otherwise.
 *   signal       the signal that killed or stopped it, and SIGCONT for one
 *                continued. 0 otherwise.
 *   core_dumped  for a child that a signal killed, whether it dumped core.
 *                That needs a signal whose default action dumps one, such
 *                as SIGSEGV or SIGQUIT, a process that is dumpable, and a
 *                dump that succeeds: with a core_pattern that names a file,
 *                RLIMIT_CORE must allow it, but one that pipes to a
 *                program ignores RLIMIT_CORE. false otherwise.
 *
 * A traced child that stopped for its tracer, which only the tracer sees,
 * is LC_CHILD_STOPPED too, with the signal that stopped it.
 */
typedef struct {
    lc_child_state state;
    int32_t        code;
    int32_t        signal;
    bool           core_dumped;
} lc_wait_status;

/*
 * Open a pidfd for the process pid. value = fd. It is close-on-exec, as
 * every pidfd is. flags is 0 or LC_PIDFD_NONBLOCK, and the kernel refuses
 * another with LC_ERR_INVAL, but for Linux 6.9's PIDFD_THREAD, which
 * lightc does not name. LC_ERR_SRCH when no process has pid, and
 * LC_ERR_INVAL for a pid of 0 or less, or, before 6.9, of a thread that is
 * not its process's first. A seccomp filter that takes pidfd_open away
 * gives LC_ERR_NOSYS or LC_ERR_PERM, as lc_probe_kernel(LC_KFEAT_PIDFD)
 * tells beforehand.
 */
[[nodiscard]] lc_result lc_pidfd_open(int32_t pid, uint32_t flags);

/*
 * Send signal to the process that the pidfd pidfd refers to. value = 0.
 * The receiver sees a kill from the caller: si_code SI_USER, and the
 * caller's pid and uid. Signal 0 sends none, and only checks that the
 * process is there. LC_ERR_SRCH once the process has been reaped,
 * LC_ERR_BADF for an fd that is neither a pidfd nor a /proc/<pid>
 * directory, LC_ERR_PERM where the caller may not signal the process, and
 * LC_ERR_INVAL for a signal that is not 0 to 64. A seccomp filter that takes pidfd_send_signal away gives
 * LC_ERR_NOSYS or LC_ERR_PERM, and lc_probe_kernel(LC_KFEAT_PIDFD), which
 * tests only pidfd_open, does not tell. To send a value with the signal,
 * as sigqueue does, use lc_kernel_pidfd_send_signal with an
 * lc_queued_signal.
 */
[[nodiscard]] lc_result lc_pidfd_send_signal(int32_t pidfd, int32_t signal);

/*
 * Wait for the child that the pidfd pidfd refers to to end, reap it, and
 * write how it ended to *status, unless status is NULL. value = the
 * child's pid, or 0 with LC_WAIT_NOHANG while it has not changed state,
 * when status->state is LC_CHILD_RUNNING. With LC_WAIT_STOPPED or
 * LC_WAIT_CONTINUED in flags it also returns when the child is stopped or
 * continued, which reaps nothing, and with LC_WAIT_NOWAIT it reaps nothing
 * either, so the next wait reports the same.
 *
 * LC_ERR_CHILD when the process is no child of the caller's, or has been
 * reaped; LC_ERR_AGAIN, for a pidfd opened with LC_PIDFD_NONBLOCK and
 * flags without LC_WAIT_NOHANG, while the child has not changed state;
 * LC_ERR_BADF for an fd that is no pidfd, and LC_ERR_INVAL for one below
 * 0. A flag that is not one of LC_WAIT_* gives LC_ERR_INVAL, with no
 * system call made. A handler that interrupts the wait, unless
 * lc_signal_action installed it with LC_SIGNAL_RESTART, ends it with
 * LC_ERR_INTR, so a handler's stop flag is seen at once: the caller
 * decides whether to wait again. On an error *status is not written.
 *
 * It waits with waitid(P_PIDFD), from Linux 5.4. A seccomp filter that
 * takes waitid away gives LC_ERR_NOSYS or LC_ERR_PERM; wait4, which
 * lc_kernel_wait_for_child makes, may then still wait by pid.
 */
[[nodiscard]] lc_result lc_process_wait(int32_t pidfd, uint32_t flags, lc_wait_status *status);

/*
 * Wait for a child named by pid to end, as wait4 names one, reap it, and
 * write how it ended to *status, unless status is NULL. pid is that
 * child's pid; -1 is any child; 0 any child in the caller's process
 * group; and below -1 any child in the process group -pid. value = the
 * pid of the child reported, or 0 with LC_WAIT_NOHANG while none of them
 * has changed state, when status->state is LC_CHILD_RUNNING.
 *
 * Its flags and its errors are those of lc_process_wait, but that
 * LC_ERR_CHILD means the caller has no such child to wait for, and a pid
 * of INT32_MIN, whose group would be -INT32_MIN, gives LC_ERR_SRCH, as
 * wait4 does. It makes waitid with P_PID, P_ALL or P_PGID, which needs no
 * pidfd, so it works where pidfds are taken away.
 */
[[nodiscard]] lc_result lc_process_wait_pid(int32_t pid, uint32_t flags, lc_wait_status *status);

/*
 * The exit status a shell gives a child that ended as *status says: its
 * exit status if it exited, and 128 plus the signal if a signal killed or
 * stopped it, as a shell's $? has it. -1 for a child still running or
 * continued, which no exit status describes. It makes no system call.
 */
[[nodiscard]] int32_t lc_wait_status_exit_code(const lc_wait_status *status);

#endif /* LIGHTC_PROCESS_H */
