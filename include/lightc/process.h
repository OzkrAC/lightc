#ifndef LIGHTC_PROCESS_H
#define LIGHTC_PROCESS_H

#include "types.h"

/*
 * Processes: pidfds, waits for a child that decode how it ended, the
 * closing of fds a child should not have, and lc_process_spawn, which
 * starts a program in a child, below.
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
 * Each of the pidfd and wait functions makes one system call, or none,
 * and touches no state of lightc's, so a signal handler can call it, and
 * so can the child of a raw clone. lc_close_range, lc_close_all_except and
 * lc_process_spawn touch none either, and allocate nothing, but make more
 * system calls each, as they say.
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

/* --- A process's files in /proc: lc_proc_path and lc_process_start_time --- */

/*
 * /proc/<pid> is the directory of process pid's files: lc_proc_path writes
 * the path of one, and lc_process_start_time reads when the process
 * started from one, its stat file.
 *
 * Pid 0 is the caller, as /proc/self. That names it in the pid namespace
 * of the /proc mounted at /proc, as the pids /proc lists are, which is not
 * the pid namespace that lc_kernel_get_process_id answers in where a
 * process has a pid namespace of its own but its parent's /proc. A pid
 * below 0 gives LC_ERR_INVAL.
 *
 * A pid is free again once its process is reaped, and a later process can
 * take it, so a pid alone does not tell one process from another; its
 * start time does. A program that keeps a pid with its start time can
 * check later that the pid still names that process by reading the start
 * time again: a process that took the pid over started later. The kernel
 * gives out the pids in turn, so two processes could share a pid and a
 * start time only if every other pid were given out between their starts,
 * within one clock tick. A process that has ended but is not yet reaped, a
 * zombie, keeps its pid and its start time. A pidfd of lc_pidfd_open names
 * one process whatever becomes of its pid, with no such check, once it is
 * open.
 *
 * Neither function allocates or touches any state of lightc's:
 * lc_proc_path makes no system call, and lc_process_start_time makes
 * openat, read and close, on some 1.1 KiB of the caller's stack, so a
 * signal handler and the child of a raw clone can call both.
 */

/*
 * Write into buf the path of the file name in the /proc directory of
 * process pid: "/proc/<pid>/<name>", or "/proc/self/<name>" for pid 0.
 *
 * name is joined to "/proc/<pid>" as lc_path_join of <lightc/path.h> joins
 * its b, so the slashes at its start are one: "stat" and "/stat" both give
 * "/proc/<pid>/stat", and "ns/user" gives "/proc/<pid>/ns/user". A ".." in
 * name, which could lead out of the process's directory, and an empty name
 * give LC_ERR_INVAL. A NULL name, or "/", gives the directory itself,
 * "/proc/<pid>".
 *
 * The buffer rules are those of <lightc/path.h>: value = the path's
 * length, without its NUL. A path that does not fit in size bytes with its
 * NUL is not cut: the error is LC_ERR_NAMETOOLONG, with the length it
 * needs in value. On any error buf holds the empty string, and a size of 0
 * writes nothing, so buf may then be NULL, to measure. The directory is of
 * 16 bytes at most, "/proc/2147483647", so 18 bytes and name's length hold
 * any path. buf must not overlap name.
 *
 * It looks at nothing: the process may have ended, or never been.
 */
[[nodiscard]] lc_result lc_proc_path(char *buf, size_t size, int32_t pid, const char *name);

/*
 * Read when the process pid started: field 22 of /proc/<pid>/stat, in
 * clock ticks since boot.
 *
 * value = the start time, from 0 up. A clock tick is a second divided by
 * lc_auxv_get(LC_AT_CLKTCK) of <lightc/memory.h>, which is 100 on x86_64
 * and aarch64, and the clock is CLOCK_BOOTTIME, as lc_time_boottime_ms
 * reads it in the caller's time namespace: the process has run for
 * lc_time_boottime_ms() - value * 1000 / ticks_per_second ms, to within a
 * tick. The overview above says how a start time tells a process from a
 * later one that took its pid.
 *
 * The line's second field is the process's name, in parentheses, which
 * may hold any byte but NUL, ')', spaces and newlines among them, as a
 * process can name itself "a) (b" with prctl(PR_SET_NAME). The fields
 * after the name are numbers and one letter, with no ')', so they are
 * counted from the last ')' of the line. It reads the first 1024 bytes of
 * the file, which hold field 22 whatever the name, of fewer than 64 bytes,
 * and parses no byte past what it read.
 *
 * Errors, with value 0:
 *   LC_ERR_INVAL   pid is below 0; no system call is made.
 *   LC_ERR_SRCH    /proc has no process pid: it has been reaped, or never
 *                  was. /proc gives ENOENT for the open of a process that
 *                  is gone, and ESRCH for the read of one reaped after the
 *                  open: both are LC_ERR_SRCH. A /proc mounted with
 *                  hidepid=invisible gives it too, for another user's
 *                  process, as does a /proc that is not mounted.
 *   LC_ERR_BADMSG  what it read is no stat line: it has no ')', or fewer
 *                  than 22 fields, or a field 22 that is not a number from
 *                  0 to INT64_MAX, as lc_parse_uint64 of <lightc/parse.h>
 *                  reads one, followed by a space or a newline.
 *   any other      that of the open or the read, such as LC_ERR_PERM for
 *                  another user's process where /proc is mounted with
 *                  hidepid=noaccess, or LC_ERR_MFILE.
 */
[[nodiscard]] lc_result lc_process_start_time(int32_t pid);

/* --- Closing fds: lc_close_range and lc_close_all_except --- */

/* Flags for lc_close_range and lc_close_all_except, and for the
 * LC_SPAWN_CLOSE_RANGE action: the kernel's CLOSE_RANGE_UNSHARE and
 * CLOSE_RANGE_CLOEXEC. */
#define LC_CLOSE_RANGE_UNSHARE  (1U << 1)  /* first give the caller a table of fds of its own */
#define LC_CLOSE_RANGE_CLOEXEC  (1U << 2)  /* mark the fds close-on-exec instead of closing them */

/*
 * Close every open fd from first to last, both included, or with
 * LC_CLOSE_RANGE_CLOEXEC in flags mark each one close-on-exec. value = 0.
 * A last above the highest open fd stops there, so (3, UINT32_MAX, 0)
 * closes every fd from 3 up. With LC_CLOSE_RANGE_UNSHARE the caller first
 * gets a table of fds of its own, where it shared one with another thread
 * or process, which keeps theirs. LC_ERR_INVAL for first above last or a
 * flag that is not LC_CLOSE_RANGE_*, with no system call made, and
 * LC_ERR_NOMEM where the table cannot be copied.
 *
 * It makes close_range, from Linux 5.9. Where that gives ENOSYS or EPERM,
 * which the kernel never gives for it and a seccomp filter does, or
 * EINVAL for LC_CLOSE_RANGE_CLOEXEC, which Linux 5.10 lacks, it does the
 * same to each fd of the range that /proc/self/fd lists, and where /proc
 * cannot be opened, as before it is mounted, to each fd of the range
 * below the soft limit of RLIMIT_NOFILE, one call each: an fd above that
 * limit, opened before it was lowered, is then left open. With
 * LC_CLOSE_RANGE_UNSHARE these make unshare(CLONE_FILES) first.
 *
 * It allocates nothing and touches no state of lightc's, so the child of
 * a raw clone may call it.
 */
[[nodiscard]] lc_result lc_close_range(uint32_t first, uint32_t last, uint32_t flags);

/*
 * Close every open fd but the count fds that keep lists, or with
 * LC_CLOSE_RANGE_CLOEXEC in flags mark each of those close-on-exec,
 * leaving the listed ones as they were. value = 0. 0, 1 and 2 are closed
 * too, unless listed. keep may be in any order and list an fd more than
 * once, and an entry below 0 keeps nothing, so a list may hold -1 for an
 * fd the caller does not have; keep may be NULL when count is 0, which
 * closes every fd. LC_ERR_INVAL for keep NULL with count above 0 or a flag
 * that is not LC_CLOSE_RANGE_*, with no system call made.
 *
 * It makes one close_range for each run of fds between the listed ones,
 * finding each run with a pass over keep, so its cost grows with the
 * square of count. Where close_range is refused as lc_close_range says, it
 * does the same in one pass over /proc/self/fd, or one fd at a time below
 * RLIMIT_NOFILE where /proc cannot be opened. A helper that closes every
 * fd above 2 but a list is this with 0, 1 and 2 listed. It allocates
 * nothing and touches no state of lightc's, so the child of a raw clone
 * may call it.
 */
[[nodiscard]] lc_result lc_close_all_except(const int32_t *keep, size_t count, uint32_t flags);

/* --- Starting a program: lc_process_spawn --- */

/*
 * lc_process_spawn starts a program in a new child process, as posix_spawn
 * does: the child does what a list of lc_spawn_action says, in order, and
 * execs the program, and the caller learns whether it got that far.
 *
 * The child is a clone with CLONE_VM and CLONE_VFORK: it runs in the
 * caller's memory, on a small stack of its own, while the calling thread
 * waits until it has execed or exited, so no memory is copied, however
 * much the caller has. It runs neither lightc's fork hooks nor those of
 * lc_atfork, and it allocates nothing and takes no lock, so threads that
 * allocate, log or hold locks beside it cannot hang it. The actions are
 * data, each one or two system calls, not code the caller gives.
 *
 * Signals: the calling thread blocks every signal around the clone, so
 * the child starts with all of them blocked. The child then gives each
 * signal that has a handler, and each of options->default_signals, its
 * default action; a signal that the caller ignores stays ignored, as
 * across an exec. Then it does the actions, sets its signal mask to the
 * caller's from before the call, less the shutdown signals that lightc
 * blocked (<lightc/lifecycle.h>), or to options->mask with
 * LC_SPAWN_SET_MASK, and execs. So no handler of the caller's ever runs in
 * the child, and a program spawned once the shutdown signals are set up
 * starts with them unblocked, as one that lc_kernel_execute starts does.
 * The calling thread's own mask is as it was when the call returns.
 *
 * An action or exec that fails sends its errno to the caller through a
 * close-on-exec pipe, and the child exits with status 127, which
 * lc_process_spawn reaps: the call returns that errno, and
 * result->failed_step says which step failed. The exec closes the pipe, so
 * nothing on it says the exec worked. A child that a signal ends before
 * its exec, such as one whose default action a pending signal takes once
 * the mask is set, is reported as started, and the wait tells how it
 * ended.
 *
 * qemu-user makes a clone of CLONE_VM and CLONE_VFORK a fork: the child
 * then has a copy of the memory and the caller does not wait for its
 * exec, but reads the pipe until the exec or the error, so the call
 * returns the same.
 */

/* What an lc_spawn_action does in the child. */
typedef enum {
    LC_SPAWN_DUP2 = 1,         /* make fd a copy of from, open without close-on-exec;
                                  with from == fd, take close-on-exec off fd */
    LC_SPAWN_CLOSE = 2,        /* close fd; one that is not open is no error */
    LC_SPAWN_CLOSE_RANGE = 3,  /* close each fd from fd to last, as lc_close_range
                                  does with flags */
    LC_SPAWN_OPEN = 4,         /* open path with flags and mode, as fd */
    LC_SPAWN_CHDIR = 5,        /* make path the working directory */
    LC_SPAWN_FCHDIR = 6,       /* make the directory fd is open on the working directory */
    LC_SPAWN_SETSID = 7        /* start a new session, and a process group, that the child leads */
} lc_spawn_action_kind;

/*
 * One step of the child before its exec: kind, and the fields that kind
 * reads, as lc_spawn_action_kind says. The fds are the child's, which
 * start as copies of the caller's, and each action sees what those before
 * it did. A field that kind does not read is not read, so an initializer
 * names only the ones it needs:
 *   { .kind = LC_SPAWN_DUP2, .fd = 1, .from = pipe_write }
 *   { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX }
 *   { .kind = LC_SPAWN_OPEN, .fd = 0, .path = "/dev/null", .flags = O_RDONLY }
 */
typedef struct {
    lc_spawn_action_kind kind;
    int32_t     fd;      /* the fd the action makes, closes or reads; LC_SPAWN_CLOSE_RANGE's first */
    int32_t     from;    /* LC_SPAWN_DUP2: the fd that fd becomes a copy of */
    uint32_t    last;    /* LC_SPAWN_CLOSE_RANGE: the last fd of the range */
    uint32_t    flags;   /* LC_SPAWN_OPEN: the open's O_* flags; LC_SPAWN_CLOSE_RANGE: LC_CLOSE_RANGE_* */
    uint32_t    mode;    /* LC_SPAWN_OPEN: the mode of a file that O_CREAT makes */
    const char *path;    /* LC_SPAWN_OPEN and LC_SPAWN_CHDIR */
} lc_spawn_action;

/* Flags of lc_spawn_options. */
#define LC_SPAWN_PIDFD     0x1   /* give a pidfd of the child, in result->pidfd */
#define LC_SPAWN_SET_MASK  0x2   /* the child's signal mask is options->mask */

/*
 * What lc_process_spawn starts, and how. path, argv and envp are what
 * execve takes: path names the program, which is not looked for in PATH,
 * and argv and envp are lists that end with NULL. mask is read with
 * LC_SPAWN_SET_MASK only. mask and default_signals hold signal n at bit
 * n - 1, as an lc_signal_set's bits do; SIGKILL and SIGSTOP are left as
 * they are.
 */
typedef struct {
    const char  *path;             /* the program */
    char *const *argv;             /* its arguments */
    char *const *envp;             /* its environment */
    uint64_t     mask;             /* with LC_SPAWN_SET_MASK, the child's signal mask */
    uint64_t     default_signals;  /* signals the child gives their default action, ignored or not */
    uint32_t     flags;            /* LC_SPAWN_PIDFD, LC_SPAWN_SET_MASK */
} lc_spawn_options;

/*
 * What lc_process_spawn made. On success pid is the child's, pidfd a
 * pidfd of it with LC_SPAWN_PIDFD and -1 without, and failed_step -1. When
 * the call fails, pid and pidfd are -1, and failed_step is the step of the
 * child that failed: i for actions[i], count for the exec, and -1 when no
 * step of a child failed, as when no child was made.
 */
typedef struct {
    int32_t pid;
    int32_t pidfd;
    int32_t failed_step;
} lc_spawn_result;

/*
 * Start the program that options names in a new child process, after the
 * count actions of actions, and write what it made to *result, unless
 * result is NULL. value = the child's pid. The overview above says what
 * the child does and in what order.
 *
 * The caller reaps the child, unless SIGCHLD is ignored: with
 * LC_SPAWN_PIDFD, lc_process_wait(result->pidfd, ...) does, and
 * lc_wait_fd of <lightc/event.h> waits for its end until a deadline, and
 * the caller closes the pidfd, which is close-on-exec, when done with it;
 * without it, lc_process_wait_pid(pid, ...) does. The pidfd comes from
 * CLONE_PIDFD, made by the clone itself, so it is the child's whatever
 * becomes of its pid. A spawn that fails leaves no child: one that failed
 * after the clone has been reaped, through its pidfd with LC_SPAWN_PIDFD,
 * else by pid, which another thread that waits for any child can reap
 * first, harmlessly. Every fd the call opened is closed again, and the
 * calling thread's signal mask is as it was.
 *
 * The errors: LC_ERR_INVAL, with no child made, for options or its path
 * NULL, a flag that is not LC_SPAWN_*, LC_SPAWN_PIDFD with result NULL,
 * actions NULL with count above 0, a count above INT32_MAX, or an action
 * of no kind, with path NULL for LC_SPAWN_OPEN or LC_SPAWN_CHDIR, or with
 * LC_SPAWN_CLOSE_RANGE's fd below 0 or above last or a flag that is not
 * LC_CLOSE_RANGE_*. The errors of the pipe, of the stack's mapping and of
 * the clone, with no child made: a kernel or filter that refuses
 * CLONE_PIDFD refuses the clone with LC_SPAWN_PIDFD. The errno of the
 * action or exec that failed, as execve gives them: LC_ERR_NOENT for a
 * path that does not exist, LC_ERR_ACCES for one that is no file the
 * caller may run, LC_ERR_NOEXEC for a file the kernel cannot run.
 *
 * The child's fds start as copies of the caller's, so a caller with other
 * threads that open fds without O_CLOEXEC can pass such an fd to the
 * program; LC_SPAWN_CLOSE_RANGE from the last fd the program is to have
 * closes them. path, argv, envp and the actions must stay unchanged until
 * the call returns, as the child reads them in the caller's memory. An
 * action that waits, such as an open of a FIFO, holds the calling thread
 * until it ends.
 */
[[nodiscard]] lc_result lc_process_spawn(const lc_spawn_options *options,
                                         const lc_spawn_action *actions, size_t count,
                                         lc_spawn_result *result);

#endif /* LIGHTC_PROCESS_H */
