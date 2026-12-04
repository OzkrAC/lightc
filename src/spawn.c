/*
 * spawn.c — <lightc/process.h>: lc_process_spawn, and lc_close_range and
 * lc_close_all_except, whose loops the spawn's child runs too.
 *
 * The child of lc_process_spawn
 *
 * lc_process_spawn clones with CLONE_VM | CLONE_VFORK | SIGCHLD, and
 * CLONE_PIDFD with LC_SPAWN_PIDFD, through lc_clone_start of
 * arch/<arch>/clone.S, on a stack it maps for the call, above a guard
 * page. In the faultinject build lc_clone_start is src/fault.c's shim,
 * which checks the SYS_clone rules first. The clone is made here, not
 * through lc_kernel_clone, which runs no fork hook for a CLONE_VM child
 * and gives a control block and heap state of its own only to one without
 * CLONE_VFORK or with CLONE_SETTLS, so that what this file reaches, which api/index.md lists,
 * is what the spawn does.
 *
 * The child shares the caller's memory and its thread pointer. The calling
 * thread waits until the child has execed or exited, but the caller's
 * other threads run beside it, and any of them may hold a lock of lightc's
 * or be in the heap. So from the clone to the exec the child calls only:
 *
 *   spawn_child, reset_handlers, run_action, keep_report_off,
 *   close_except, next_kept, refused, close_listed, entry_fd, close_each,
 *   keeps, act_on and report_and_exit
 *                       this file's, static: they read the spawn's
 *                       context and the caller's actions, options and
 *                       strings, which the calling thread does not change
 *                       while it waits, write only locals on the child's
 *                       stack, and store one flag, ran_here, into the
 *                       context, below
 *   the inline lc_kernel_* wrappers, and lc_syscall3 and lc_syscall4, of
 *   <lightc/syscall.h>
 *                       which make one system call each, through the
 *                       assembly of arch/<arch>/syscall.S, or in the
 *                       faultinject build through src/fault.c's shims,
 *                       which read the rule table with atomics and take no
 *                       lock, as the child of a raw clone may
 *   memset              which the compiler may call for a struct's
 *                       initializer: src/mem.c's, which touches only its
 *                       arguments
 *
 * None of them allocates, takes or waits for a lock, logs, or reads the
 * thread pointer, through which a stack protector would read its canary,
 * which the build has none of. So nothing the child does can hang on a
 * lock that a thread of the caller held at the clone, or change what such
 * a thread sees, but the flag.
 *
 * The child's errno reaches the caller through the pipe alone: qemu-user
 * makes a clone of CLONE_VM | CLONE_VFORK a fork, whose stores to memory
 * the caller never sees. The flag ran_here is no report: the child sets
 * it as it starts, and the caller finds it set only where the child ran
 * in its memory, so that the clone returned once the child had execed or
 * exited. The caller then reads the pipe once, without waiting: a report
 * is there, or the exec worked, even while another process holds a copy
 * of the pipe's write end, as the child of a fork that another thread of
 * the caller made meanwhile does until it execs or exits. Without the
 * flag, under qemu-user, the caller waits on the pipe for the report or
 * its end.
 *
 * Signals: the caller blocks them all in its thread before the clone, and
 * the child starts with that mask. The child gives each signal that has a
 * handler its default action before anything else, so that no handler of
 * the caller's, which would run on the caller's memory, can run in it. It
 * finds them with rt_sigaction, one call for each of the 64 signals but
 * SIGKILL and SIGSTOP, and one more for each with a handler: src/signal.c
 * keeps no record of the handlers that lc_signal_handle installs, and a
 * program, the lifecycle or tests/test.h can install one with
 * rt_sigaction directly, which no record would see. A signal that is
 * ignored stays ignored, as across an exec, unless default_signals names
 * it. Only then does the child unblock signals, with the mask it execs
 * with: the caller's from before the block, less what the setup of the
 * shutdown signals blocked, which lc_lifecycle_blocked_signals gives
 * through a weak reference, so that a program that never uses the
 * lifecycle links no lifecycle.o for it.
 */

#include <lightc/memory.h>
#include <lightc/process.h>
#include <lightc/syscall.h>
#include "kernel.h"          /* CLONE_*, RLIMIT_NOFILE, SIGSTOP, struct linux_dirent64 */

/*
 * The clone trampoline, in arch/<arch>/clone.S, as src/process.c declares
 * it: makes clone(flags, the stack at stack_top), the child calls
 * child_hook() unless it is NULL, then fn(arg), then exit_group with what
 * fn returned. Without CLONE_SETTLS in flags, tls is clone's parent_tid,
 * where CLONE_PIDFD has the kernel write the pidfd; child_tid is clone's
 * child_tid, NULL here.
 */
lc_sysret lc_clone_start(int64_t flags, void *stack_top, int (*fn)(void *), void *arg,
                         void *tls, void (*child_hook)(void), int32_t *child_tid);

/* The shutdown signals that lightc blocked, in src/lifecycle.c
 * (src/lifecycle_internal.h): a weak reference, so that a program that
 * never uses the lifecycle links no lifecycle.o for it, and blocked none. */
[[gnu::weak]] uint64_t lc_lifecycle_blocked_signals(void);

_Static_assert(LC_CLOSE_RANGE_UNSHARE == CLOSE_RANGE_UNSHARE, "LC_CLOSE_RANGE_UNSHARE is CLOSE_RANGE_UNSHARE");
_Static_assert(LC_CLOSE_RANGE_CLOEXEC == CLOSE_RANGE_CLOEXEC, "LC_CLOSE_RANGE_CLOEXEC is CLOSE_RANGE_CLOEXEC");

#define CLOSE_FLAGS  (LC_CLOSE_RANGE_UNSHARE | LC_CLOSE_RANGE_CLOEXEC)
#define SPAWN_FLAGS  (LC_SPAWN_PIDFD | LC_SPAWN_SET_MASK)

/* --- Closing fds --- */

/* Does keep list fd? */
static bool keeps(const int32_t *keep, size_t count, uint32_t fd) {
    for (size_t i = 0; i < count; i++)
        if (keep[i] >= 0 && (uint32_t)keep[i] == fd) return true;
    return false;
}

/* Close fd, or with CLOSE_RANGE_CLOEXEC mark it close-on-exec: FD_CLOEXEC
 * is the one flag of an fd. An fd that is not open is no error. */
static void act_on(uint32_t fd, uint32_t flags) {
    if (flags & CLOSE_RANGE_CLOEXEC)
        (void)lc_kernel_fcntl((int32_t)fd, F_SETFD, FD_CLOEXEC);
    else
        (void)lc_kernel_close_file((int32_t)fd);
}

/* Where /proc cannot be opened: each fd from first to last that keep does
 * not list, one call each, up to the soft limit of RLIMIT_NOFILE, above
 * which no new fd is made. */
static lc_sysret close_each(uint32_t first, uint32_t last, const int32_t *keep, size_t count,
                            uint32_t flags) {
    uint64_t limit[2] = { 0, 0 };   /* struct rlimit64: the soft limit, then the hard */
    lc_sysret r = lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, 0, (int64_t)limit);
    if (r < 0) return r;
    uint64_t end = (uint64_t)last + 1;   /* one past the last fd to do */
    if (limit[0] < end) end = limit[0];
    for (uint64_t fd = first; fd < end; fd++)
        if (!keeps(keep, count, (uint32_t)fd)) act_on((uint32_t)fd, flags);
    return 0;
}

/* The fd an entry of /proc/self/fd names, or -1 for "." and "..". */
static int64_t entry_fd(const char *name) {
    if (*name < '0' || *name > '9') return -1;
    int64_t fd = 0;
    for (; *name >= '0' && *name <= '9'; name++) {
        fd = fd * 10 + (*name - '0');
        if (fd > INT32_MAX) return -1;
    }
    return *name == '\0' ? fd : -1;
}

/*
 * Where close_range is refused: each fd from first to last that keep does
 * not list, as /proc/self/fd lists them, but the directory's own. After a
 * read of entries that closed one, the listing starts again from the
 * first, as glibc's closefrom does: that it goes on by fd number, so that
 * a close does not move it, is how Linux lists it today, not a promise.
 * The second time it closes none, so it ends.
 */
static lc_sysret close_listed(uint32_t first, uint32_t last, const int32_t *keep, size_t count,
                              uint32_t flags) {
    if (flags & CLOSE_RANGE_UNSHARE) {
        lc_sysret r = lc_kernel_unshare(CLONE_FILES);
        if (r < 0) return r;
    }
    lc_sysret dir = lc_kernel_open_file("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return close_each(first, last, keep, count, flags);
    _Alignas(8) uint8_t entries[512];
    lc_sysret n;
    while ((n = lc_kernel_read_directory((int32_t)dir, entries, sizeof entries)) > 0) {
        bool closed = false;
        for (lc_sysret at = 0; at < n;) {
            const struct linux_dirent64 *e = (const struct linux_dirent64 *)(entries + at);
            at += e->d_reclen;
            int64_t fd = entry_fd(e->d_name);
            if (fd < 0 || fd == dir || (uint64_t)fd < first || (uint64_t)fd > last ||
                keeps(keep, count, (uint32_t)fd))
                continue;
            act_on((uint32_t)fd, flags);
            if (!(flags & CLOSE_RANGE_CLOEXEC)) closed = true;
        }
        if (closed) (void)lc_kernel_seek_position((int32_t)dir, 0, SEEK_SET);
    }
    (void)lc_kernel_close_file((int32_t)dir);
    return n;
}

/* The lowest fd from `from` to last that keep lists, into *next: false
 * when it lists none. */
static bool next_kept(const int32_t *keep, size_t count, uint32_t from, uint32_t last,
                      uint32_t *next) {
    bool found = false;
    for (size_t i = 0; i < count; i++) {
        if (keep[i] < 0) continue;
        uint32_t fd = (uint32_t)keep[i];
        if (fd >= from && fd <= last && (!found || fd < *next)) {
            *next = fd;
            found = true;
        }
    }
    return found;
}

/* Does close_range's answer say that the fds are to be found another way:
 * ENOSYS or EPERM, which only a seccomp filter gives for it, or EINVAL for
 * CLOSE_RANGE_CLOEXEC, which Linux 5.10 lacks? Every call has its first no
 * higher than its last, and no flag but these two, so EINVAL says no more. */
static bool refused(lc_sysret r, uint32_t flags) {
    return r == -LC_ERR_NOSYS || r == -LC_ERR_PERM ||
           (r == -LC_ERR_INVAL && (flags & CLOSE_RANGE_CLOEXEC));
}

/* Close, or mark, every fd from first to last that keep does not list:
 * close_range over each run of them between the listed ones, or where it
 * is refused, what /proc/self/fd lists. first is no higher than last, and
 * flags has no flag but CLOSE_FLAGS. */
static lc_sysret close_except(uint32_t first, uint32_t last, const int32_t *keep, size_t count,
                              uint32_t flags) {
    uint32_t from = first;
    for (;;) {
        uint32_t next = 0;
        bool found = next_kept(keep, count, from, last, &next);
        if (!found || next > from) {
            lc_sysret r = lc_kernel_close_range(from, found ? next - 1 : last, flags);
            if (refused(r, flags)) return close_listed(first, last, keep, count, flags);
            if (r < 0) return r;
        }
        /* next is at most INT32_MAX, so next + 1 does not wrap */
        if (!found || next == last) return 0;
        from = next + 1;
    }
}

lc_result lc_close_range(uint32_t first, uint32_t last, uint32_t flags) {
    if ((flags & ~(uint32_t)CLOSE_FLAGS) != 0 || first > last) return lc_err(LC_ERR_INVAL);
    return lc_result_from_sysret(close_except(first, last, NULL, 0, flags));
}

lc_result lc_close_all_except(const int32_t *keep, size_t count, uint32_t flags) {
    if ((flags & ~(uint32_t)CLOSE_FLAGS) != 0 || (keep == NULL && count > 0)) return lc_err(LC_ERR_INVAL);
    return lc_result_from_sysret(close_except(0, UINT32_MAX, keep, count, flags));
}

/* --- lc_process_spawn --- */

/* The child's stack, above a guard page: what the child calls takes about
 * 1.2 KiB at -O0, the most in close_listed, with its buffer of entries. */
#define SPAWN_STACK_SIZE  (32 * 1024)

/* What the child reads, in the calling thread's frame, which does not
 * change while the child runs. ran_here is the one field it writes. */
typedef struct {
    const lc_spawn_options *options;
    const lc_spawn_action  *actions;
    size_t                  count;
    uint64_t                mask;       /* the mask the child execs with */
    int32_t                 read_fd;    /* the pipe's read end, which the child closes */
    int32_t                 write_fd;   /* its write end, close-on-exec, for the report */
    volatile int32_t        ran_here;   /* 1 once the child runs: the caller sees it only
                                           where the child ran in its memory */
} spawn_context;

/* What a child whose step failed writes to the pipe, in one write, which a
 * pipe keeps whole. */
typedef struct {
    int32_t error;   /* the step's errno */
    int32_t step;    /* i for actions[i], count for the exec */
} spawn_report;

/* Send the report of a step that failed, with every signal blocked, so
 * that none can end the child before the caller has it, and exit. */
static _Noreturn void report_and_exit(int32_t report, int32_t error, int32_t step) {
    uint64_t all = UINT64_MAX;
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &all, NULL);
    spawn_report message = { .error = error, .step = step };
    (void)lc_kernel_write_bytes(report, &message, sizeof message);
    lc_kernel_exit(127);
}

/* Give each signal that has a handler, and each of defaults, its default
 * action. SIGKILL's and SIGSTOP's cannot change. A signal whose action
 * cannot be read, as qemu-user refuses some real-time ones, is left. */
static void reset_handlers(uint64_t defaults) {
    for (int32_t signo = 1; signo <= 64; signo++) {
        if (signo == SIGKILL || signo == SIGSTOP) continue;
        if ((defaults & ((uint64_t)1 << (signo - 1))) == 0) {
            lc_kernel_sigaction old = { 0 };
            if (lc_syscall4(SYS_rt_sigaction, signo, 0, (int64_t)&old, 8) < 0 ||
                old.handler == SIG_DFL || old.handler == SIG_IGN)
                continue;
        }
        (void)lc_kernel_reset_signal(signo);
    }
}

/* The report's fd is no fd of the caller's, so an action that makes fd
 * must not close it: where it is fd, move it to the lowest free fd,
 * close-on-exec. The action then replaces the old one. */
static lc_sysret keep_report_off(int32_t *report, int32_t fd) {
    if (fd != *report) return 0;
    lc_sysret moved = lc_kernel_fcntl(*report, F_DUPFD_CLOEXEC, 0);
    if (moved < 0) return moved;
    *report = (int32_t)moved;
    return 0;
}

/* Do action a in the child: 0 or more, or -errno. The report's fd is not
 * open as the actions see it: copying it gives -EBADF, closing it does
 * nothing, a range leaves it, and making an fd of its number moves it. */
static lc_sysret run_action(const lc_spawn_action *a, int32_t *report) {
    lc_sysret r;
    switch (a->kind) {
    case LC_SPAWN_DUP2:
        if (a->from == *report) return -LC_ERR_BADF;
        if (a->from == a->fd) {
            r = lc_kernel_fcntl(a->fd, F_GETFD, 0);
            if (r < 0) return r;
            return lc_kernel_fcntl(a->fd, F_SETFD, (uint64_t)r & ~(uint64_t)FD_CLOEXEC);
        }
        r = keep_report_off(report, a->fd);
        if (r < 0) return r;
        return lc_kernel_duplicate_fd(a->from, a->fd, 0);
    case LC_SPAWN_CLOSE:
        if (a->fd != *report) (void)lc_kernel_close_file(a->fd);
        return 0;
    case LC_SPAWN_CLOSE_RANGE:
        return close_except((uint32_t)a->fd, a->last, report, 1, a->flags);
    case LC_SPAWN_OPEN: {
        r = keep_report_off(report, a->fd);
        if (r < 0) return r;
        lc_sysret opened = lc_kernel_open_file(a->path, (int32_t)a->flags, (int32_t)a->mode);
        if (opened < 0 || opened == a->fd) return opened;
        r = lc_kernel_duplicate_fd((int32_t)opened, a->fd, (int32_t)(a->flags & O_CLOEXEC));
        (void)lc_kernel_close_file((int32_t)opened);
        return r;
    }
    case LC_SPAWN_CHDIR:
        return lc_kernel_chdir(a->path);
    case LC_SPAWN_FCHDIR:
        if (a->fd == *report) return -LC_ERR_BADF;
        return lc_kernel_fchdir(a->fd);
    case LC_SPAWN_SETSID:
        return lc_kernel_create_session();
    }
    return -LC_ERR_INVAL;   /* lc_process_spawn checked each kind */
}

/* The child, on its own stack: the steps, in order, then the exec. */
static int spawn_child(void *arg) {
    spawn_context *ctx = arg;
    ctx->ran_here = 1;
    (void)lc_kernel_close_file(ctx->read_fd);
    int32_t report = ctx->write_fd;
    reset_handlers(ctx->options->default_signals);
    for (size_t i = 0; i < ctx->count; i++) {
        lc_sysret r = run_action(&ctx->actions[i], &report);
        if (r < 0) report_and_exit(report, (int32_t)-r, (int32_t)i);
    }
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &ctx->mask, NULL);
    lc_sysret r = lc_syscall3(SYS_execve, (int64_t)ctx->options->path, (int64_t)ctx->options->argv,
                              (int64_t)ctx->options->envp);
    report_and_exit(report, (int32_t)-r, (int32_t)ctx->count);
}

/* Are the options and the actions ones the spawn can start? */
static bool spawn_valid(const lc_spawn_options *options, const lc_spawn_action *actions,
                        size_t count, const lc_spawn_result *result) {
    if (options == NULL || options->path == NULL || (options->flags & ~(uint32_t)SPAWN_FLAGS) != 0)
        return false;
    if ((options->flags & LC_SPAWN_PIDFD) && result == NULL) return false;
    if ((actions == NULL && count > 0) || count > INT32_MAX) return false;
    for (size_t i = 0; i < count; i++) {
        const lc_spawn_action *a = &actions[i];
        switch (a->kind) {
        case LC_SPAWN_DUP2:
        case LC_SPAWN_CLOSE:
        case LC_SPAWN_FCHDIR:
        case LC_SPAWN_SETSID:
            break;
        case LC_SPAWN_OPEN:
        case LC_SPAWN_CHDIR:
            if (a->path == NULL) return false;
            break;
        case LC_SPAWN_CLOSE_RANGE:
            if (a->fd < 0 || (uint32_t)a->fd > a->last || (a->flags & ~(uint32_t)CLOSE_FLAGS) != 0)
                return false;
            break;
        default:
            return false;
        }
    }
    return true;
}

/* Read the child's report from the read end fd, which is non-blocking:
 * true, with *message, when a step failed; false when the exec closed the
 * pipe, or the child ended without a report. With settled, the child has
 * execed or exited, so one read tells. */
static bool read_report(int32_t fd, bool settled, spawn_report *message) {
    for (;;) {
        lc_sysret n = lc_kernel_read_bytes(fd, message, sizeof *message);
        if (n == (lc_sysret)sizeof *message) return true;
        if (n == -LC_ERR_INTR) continue;
        if (n != -LC_ERR_AGAIN || settled) return false;
        lc_pollfd one = { .fd = fd, .events = POLLIN, .revents = 0 };
        (void)lc_kernel_ppoll(&one, 1, NULL, NULL, 0);
    }
}

/* Reap the child of a spawn that failed, which has exited or is about to,
 * through its pidfd where there is one. ECHILD, when another thread's wait
 * or an ignored SIGCHLD reaped it first, leaves nothing to do. */
static void reap(int32_t pid, int32_t pidfd) {
    lc_child_info info;
    lc_sysret r;
    do {
        r = pidfd >= 0 ? lc_kernel_waitid(P_PIDFD, pidfd, &info, WEXITED, NULL)
                       : lc_kernel_waitid(P_PID, pid, &info, WEXITED, NULL);
    } while (r == -LC_ERR_INTR);
}

lc_result lc_process_spawn(const lc_spawn_options *options, const lc_spawn_action *actions,
                           size_t count, lc_spawn_result *result) {
    if (result != NULL) *result = (lc_spawn_result){ .pid = -1, .pidfd = -1, .failed_step = -1 };
    if (!spawn_valid(options, actions, count, result)) return lc_err(LC_ERR_INVAL);

    int32_t pipe_fds[2];
    lc_sysret r = lc_kernel_create_pipe(pipe_fds, O_CLOEXEC | O_NONBLOCK);
    if (r < 0) return lc_result_from_sysret(r);

    size_t page = lc_runtime_page_size();
    size_t size = page + ((SPAWN_STACK_SIZE + page - 1) & ~(page - 1));
    lc_sysret map = lc_syscall6(SYS_mmap, 0, (int64_t)size, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map < 0 && map >= -4095) {
        (void)lc_kernel_close_file(pipe_fds[0]);
        (void)lc_kernel_close_file(pipe_fds[1]);
        return lc_result_from_sysret(map);
    }
    uint8_t *stack = (uint8_t *)(uintptr_t)map;
    (void)lc_kernel_protect_memory(stack, page, PROT_NONE);   /* the guard */

    bool want_pidfd = (options->flags & LC_SPAWN_PIDFD) != 0;
    uint64_t all = UINT64_MAX, old_mask = 0;
    r = lc_kernel_set_signal_mask(LC_SIG_SETMASK, &all, &old_mask);
    lc_sysret pid = r;
    int32_t pidfd = -1;
    spawn_context ctx = { .options = options, .actions = actions, .count = count,
                          .read_fd = pipe_fds[0], .write_fd = pipe_fds[1], .ran_here = 0 };
    if (r == 0) {
        uint64_t blocked = lc_lifecycle_blocked_signals ? lc_lifecycle_blocked_signals() : 0;
        ctx.mask = (options->flags & LC_SPAWN_SET_MASK) ? options->mask : old_mask & ~blocked;
        int64_t flags = CLONE_VM | CLONE_VFORK | SIGCHLD | (want_pidfd ? CLONE_PIDFD : 0);
        pid = lc_clone_start(flags, stack + size, spawn_child, &ctx, want_pidfd ? &pidfd : NULL, NULL, NULL);
        (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &old_mask, NULL);
    }
    /* The child has execed or exited, or under qemu-user has a copy of
     * the stack and of the fds: neither is the caller's to keep. */
    (void)lc_kernel_unmap_memory(stack, size);
    (void)lc_kernel_close_file(pipe_fds[1]);
    if (pid < 0) {
        (void)lc_kernel_close_file(pipe_fds[0]);
        return lc_result_from_sysret(pid);
    }

    spawn_report message = { .error = 0, .step = -1 };
    bool failed = read_report(pipe_fds[0], ctx.ran_here != 0, &message);
    (void)lc_kernel_close_file(pipe_fds[0]);
    if (failed) {
        reap((int32_t)pid, pidfd);
        if (pidfd >= 0) (void)lc_kernel_close_file(pidfd);
        if (result != NULL) result->failed_step = message.step;
        return lc_err(message.error);
    }
    if (result != NULL) {
        result->pid = (int32_t)pid;
        result->pidfd = pidfd;
    }
    return lc_ok(pid);
}
