#ifndef LIGHTC_SYSCALL_H
#define LIGHTC_SYSCALL_H

#include "types.h"

/*
 * Arch-specific syscall numbers
 */
#if defined(__x86_64__)
#include "arch/x86_64/syscall_nr.h"
#elif defined(__aarch64__)
#include "arch/aarch64/syscall_nr.h"
#else
#error "Unsupported architecture"
#endif

/*
 * Generic syscalls, implemented in arch-specific assembly: lc_syscallN
 * makes system call nr with N arguments, up to 6, the Linux maximum.
 *
 * In the faultinject build (./configure faultinject) they are C functions,
 * in src/fault.c, that first check the fault rules of <lightc/fault.h>: a
 * call that an armed rule fails returns -errno without being made.
 */
/* Make system call nr with no argument. */
lc_sysret lc_syscall0(int64_t nr);
/* Make system call nr with 1 argument. */
lc_sysret lc_syscall1(int64_t nr, int64_t a0);
/* Make system call nr with 2 arguments. */
lc_sysret lc_syscall2(int64_t nr, int64_t a0, int64_t a1);
/* Make system call nr with 3 arguments. */
lc_sysret lc_syscall3(int64_t nr, int64_t a0, int64_t a1, int64_t a2);
/* Make system call nr with 4 arguments. */
lc_sysret lc_syscall4(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3);
/* Make system call nr with 5 arguments. */
lc_sysret lc_syscall5(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4);
/* Make system call nr with 6 arguments. */
lc_sysret lc_syscall6(int64_t nr, int64_t a0, int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5);

/*
 * Constants
 */

/* openat: use current working directory as base */
#define AT_FDCWD  (-100)

/* open flags */
#define O_RDONLY    0
#define O_WRONLY    1
#define O_RDWR      2
#define O_CREAT     0100
#define O_TRUNC     01000
#define O_APPEND    02000
#define O_NONBLOCK  04000
#define O_CLOEXEC   02000000

/* These three differ per arch: arm64's asm/fcntl.h overrides the generic values */
#if defined(__x86_64__)
#define O_DIRECT    040000
#define O_DIRECTORY 0200000
#define O_NOFOLLOW  0400000
#elif defined(__aarch64__)
#define O_DIRECTORY 040000
#define O_NOFOLLOW  0100000
#define O_DIRECT    0200000
#endif

/* With O_CREAT, fail with -EEXIST where path exists, as a symlink too,
 * which it never follows, dangling or not: the file is one the open made.
 * The same on both arches. */
#define O_EXCL      0200

/*
 * The other open flags, by the kernel's names. O_ACCMODE masks the access
 * mode, O_RDONLY, O_WRONLY or O_RDWR, out of a set of flags, such as the
 * ones fcntl's F_GETFL gives. O_PATH opens a descriptor that only holds the
 * file: it reads and writes nothing, so it needs no permission on the file
 * itself and wakes no FIFO or device, and holds a symlink itself with
 * O_NOFOLLOW. lc_kernel_fchdir, lc_kernel_fstatfs, F_GETFD, F_SETFD and
 * F_GETFL, lc_file_stat_fd and dirfd of the *at calls take one; read,
 * write and lc_kernel_fchmod give -EBADF. O_TMPFILE, with O_WRONLY or
 * O_RDWR, opens a directory to make a file there with no name, which
 * lc_kernel_linkat can give one. O_TMPFILE holds O_DIRECTORY, so it differs
 * per arch as that does; the others here are the same on both arches.
 */
#define O_ACCMODE   03
#define O_NOCTTY    0400
#define O_DSYNC     010000
#define O_NOATIME   01000000
#define O_PATH      010000000
#define O_SYNC      04010000
#define O_TMPFILE   (020000000 | O_DIRECTORY)

/* Differs per arch, as O_DIRECTORY does. The kernel adds it to every open of
 * a 64-bit process, so F_GETFL gives it whether the open asked for it or not. */
#if defined(__x86_64__)
#define O_LARGEFILE 0100000
#elif defined(__aarch64__)
#define O_LARGEFILE 0400000
#endif

/* A mode's file type, as statx gives it and mknodat takes it: mode &
 * S_IFMT is one of the seven after it. The same on both arches. */
#define S_IFMT    0170000
#define S_IFSOCK  0140000
#define S_IFLNK   0120000
#define S_IFREG   0100000
#define S_IFBLK   0060000
#define S_IFDIR   0040000
#define S_IFCHR   0020000
#define S_IFIFO   0010000

/* A mode's permission bits, as an open with O_CREAT, mkdirat and
 * lc_kernel_fchmod take them: set-user-id, set-group-id and sticky, then
 * read, write and execute for the owner (U), the group (G) and the others
 * (O), each three of them together as S_IRWX*. */
#define S_ISUID   04000
#define S_ISGID   02000
#define S_ISVTX   01000
#define S_IRWXU   0700
#define S_IRUSR   0400
#define S_IWUSR   0200
#define S_IXUSR   0100
#define S_IRWXG   070
#define S_IRGRP   040
#define S_IWGRP   020
#define S_IXGRP   010
#define S_IRWXO   07
#define S_IROTH   04
#define S_IWOTH   02
#define S_IXOTH   01

/* mmap prot */
#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4

/* mmap flags */
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED    ((void *)-1)

/* lseek whence */
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2

/* standard file descriptors */
#define STDIN   0
#define STDOUT  1
#define STDERR  2

/* waitpid options */
#define WNOHANG  1

/* signal numbers */
#define SIGHUP    1
#define SIGINT    2
#define SIGQUIT   3
#define SIGKILL   9
#define SIGUSR1  10
#define SIGUSR2  12
#define SIGTERM  15
#define SIGCHLD  17

/* signal dispositions */
#define SIG_DFL  ((void *)0)
#define SIG_IGN  ((void *)1)

/* sigprocmask how */
#define LC_SIG_BLOCK    0
#define LC_SIG_UNBLOCK  1
#define LC_SIG_SETMASK  2

/* signalfd flags */
#define SFD_CLOEXEC   02000000
#define SFD_NONBLOCK  04000

/*
 * Typed kernel wrappers
 *
 * lc_kernel_* = talks directly to the Linux kernel.
 * All inlined — zero overhead over raw syscalls.
 */

/* --- Process --- */

/* End the process, every thread of it, with exit status `code`. */
static inline _Noreturn void lc_kernel_exit(int32_t code) {
    lc_syscall1(SYS_exit_group, code);
    __builtin_unreachable();
}

/* The process id of the caller. */
static inline int32_t lc_kernel_get_process_id(void) {
    return (int32_t)lc_syscall0(SYS_getpid);
}

/*
 * Fork the current process. Returns 0 in child, child pid in parent.
 *
 * The child has a copy of the memory and one thread, the caller, and the
 * heap works in it as before the fork, also when other threads were using
 * it then: around the clone, lc_kernel_fork runs the heap's fork hooks,
 * which take its locks, so that the child finds none held, and give the
 * child's thread a heap state of its own, which no later thread of the
 * child can share, even one that gets the id the caller had. The blocks
 * other threads allocated stay valid in the child, which may free them.
 * See docs/heap.html#fork.
 *
 * Around the heap's hooks it runs those that lc_atfork registers, in
 * <lightc/lifecycle.h>: the prepare hooks before them, and the parent and
 * child hooks after them, the child's before it returns 0 in the child.
 *
 * It takes the heap's locks, so it is not async-signal-safe: a signal
 * handler that forks while its thread is in a heap call waits for ever.
 * lc_syscall5(SYS_clone, SIGCHLD, 0, 0, 0, 0) stays the raw fork, which
 * runs no hook: its child may call only the clone-safe functions of
 * api/index.md. lc_kernel_fork is a function of the library, not inline
 * as it was before 0.2.0, so a program built with an older header needs a
 * rebuild.
 *
 * Once the shutdown signals of <lightc/lifecycle.h> are set up, the child
 * starts with them as they were before the setup blocked them: before
 * the program's child hooks, lightc unblocks in the child those that the
 * setup blocked, and the child is a process with no shutdown signals set
 * up, which may set them up again. A program that never set them up
 * makes no system call for this, and its child keeps the caller's mask.
 */
lc_sysret lc_kernel_fork(void);

/*
 * Clone a new process with the given flags and stack.
 *
 * Unlike raw SYS_clone, this is safe to use from C: fn and arg are placed
 * on the child's stack before the syscall, so the child never accesses the
 * parent's stack frame (which is unreachable after clone changes %rsp/sp).
 *
 * The child calls fn(arg) and then _exit_group — it never returns.
 * The parent receives the child's PID (positive) or -errno (negative).
 *
 * The caller must allocate the stack (e.g., via lc_kernel_map_memory)
 * and pass stack_top = base + size (stacks grow downward).
 *
 * In the faultinject build, the SYS_clone rules of <lightc/fault.h> are
 * checked before the clone is made, as for a clone made through
 * lc_syscall5: after the heap's prepare hook, whose locks the parent's
 * hook releases when a rule fails the clone.
 *
 * What the flags do to the heap:
 *   - CLONE_THREAD gives -EINVAL, and no clone: a thread of the caller's
 *     would run on its heap state, and its exit would end the whole
 *     process. lc_thread_create makes a thread.
 *   - Without CLONE_VM the child has a copy of the memory, and the heap's
 *     fork hooks run as for lc_kernel_fork, the child's on the child's
 *     stack before fn. Then, as lc_kernel_fork, it is not
 *     async-signal-safe. With CLONE_VFORK too, the caller holds the heap's
 *     locks until the child execs or exits: every other thread of the
 *     caller that needs one spins on it, at full CPU, until then, so the
 *     child must not wait for such a thread.
 *   - With CLONE_VM and without CLONE_VFORK, the child shares the memory
 *     and runs beside the caller: it gets CLONE_SETTLS with a control
 *     block of its own, which takes the top of its stack, under 1 KiB, so
 *     its TLS slots start NULL, and a heap state of its own, which the
 *     caller takes for it before the clone, from a child that has ended
 *     or with an mmap: -ENOMEM, and no clone, when that mmap fails. The
 *     clone gets CLONE_CHILD_CLEARTID with a word of that heap state's,
 *     which the kernel clears as the child exits or execs, however it
 *     ends; the heap then gives the state back, with what the child left
 *     in it, when the next lc_kernel_clone of this kind, an allocation
 *     that would map a new segment, or lc_heap_collect finds it cleared.
 *     When fn returns, the child blocks every signal and gives its pages
 *     back itself, as a thread of lc_thread_create does, before its
 *     exit_group. It takes the heap's lock, so it is not async-signal-safe
 *     either; and a child killed while it is in a heap call, as SIGKILL
 *     can kill it alone, leaves the heap as that call had it, a lock held
 *     or a state half changed, which the heap then gives, as it is, to a
 *     later child of this kind. CLONE_NEWPID with it gives -EINVAL, and no
 *     clone.
 *   - With CLONE_VM and CLONE_VFORK, the caller waits until the child
 *     execs or exits, and the child runs on the caller's control block and
 *     heap state: what it allocates is the caller's, and stays allocated
 *     unless it frees it.
 * lc_kernel_clone has no TLS argument: with CLONE_SETTLS in flags, the
 * child gets a control block of its own at the top of its stack, as
 * above, also without CLONE_VM, which holds, on x86_64, the caller's
 * canary of the stack protector, as each thread's block does. A raw clone,
 * lc_syscall5(SYS_clone, ...), with CLONE_SETTLS and a thread pointer of
 * the caller's own gives the child that pointer, and on x86_64 every
 * function built with the stack protector, the library's and so the
 * clone-safe functions of api/index.md among them, reads its canary at
 * the word 0x28 bytes past it, as it starts and as it returns: that word
 * must be readable, and must hold the caller's canary, the word at
 * %fs:0x28, for such a function to return rather than end the process
 * through __stack_chk_fail. On aarch64 they read the global
 * __stack_chk_guard, which every thread shares, and nothing through the
 * thread pointer.
 * Nor has it a child_tid argument: CLONE_CHILD_CLEARTID and
 * CLONE_CHILD_SETTID in flags name no word of the caller's, and with
 * CLONE_VM and without CLONE_VFORK the word is the heap's, as above.
 *
 * Without CLONE_VM, the hooks that lc_atfork registers run as for
 * lc_kernel_fork, the child's on the child's stack before fn, which must
 * have room for them too; with CLONE_VM none runs.
 *
 * Without CLONE_VM, the child also starts with the shutdown signals of
 * <lightc/lifecycle.h> as they were before the setup blocked them, as for
 * lc_kernel_fork. With CLONE_VM, and in the child of a raw clone, nothing
 * is restored: the child keeps the caller's mask, with the shutdown
 * signals blocked, until it execs with lc_kernel_execute, which unblocks
 * them.
 */
lc_sysret lc_kernel_clone(int64_t flags, void *stack_top,
                           int (*fn)(void *), void *arg);

/*
 * Replace the process image with the program at `path`. Returns only on
 * an error, -errno.
 *
 * Once the shutdown signals of <lightc/lifecycle.h> are set up, which
 * blocks them, it first unblocks in the calling thread those that the
 * setup blocked, so that the new image starts with the mask the thread
 * had before the block, and blocks them again when the execve fails. When
 * that unblock fails it returns its error and execs nothing. A shutdown
 * signal that comes between the unblock and the new image takes the
 * action it has, as it would in the new image: its default action ends
 * the process. In a program that never set them up, as one that links no
 * lifecycle.o, it makes the execve alone and leaves the mask as it is.
 * It writes no state of the library, so the child of a raw clone, and a
 * vfork child, may call it. lc_kernel_execute is a function of the
 * library, in src/process.c, not inline as it was before 0.2.0, so a
 * program built with an older header needs a rebuild to get this.
 */
lc_sysret lc_kernel_execute(const char *path, char *const argv[], char *const envp[]);

/* Wait for child `pid` to change state, and store its status in `*status`. */
static inline lc_sysret lc_kernel_wait_for_child(int32_t pid, int32_t *status, int32_t options) {
    return lc_syscall4(SYS_wait4, pid, (int64_t)status, options, 0);
}

/* Create a pipe: `fds[0]` reads, `fds[1]` writes. */
static inline lc_sysret lc_kernel_create_pipe(int32_t fds[2], int32_t flags) {
    return lc_syscall2(SYS_pipe2, (int64_t)fds, flags);
}

/* Make `new_fd` a copy of `old_fd`, closing what `new_fd` was before. */
static inline lc_sysret lc_kernel_duplicate_fd(int32_t old_fd, int32_t new_fd, int32_t flags) {
    return lc_syscall3(SYS_dup3, old_fd, new_fd, flags);
}

/* Start a new session with the caller as its leader. */
static inline lc_sysret lc_kernel_create_session(void) {
    return lc_syscall0(SYS_setsid);
}

/* --- Process descriptors and waitid --- */

/*
 * A pidfd is a file descriptor for one process, whatever later becomes of
 * its pid: a signal sent through it never reaches a process that took the
 * pid over, and a wait through it reaps that one child. It reads as ready
 * once the process has ended, and every pidfd is close-on-exec.
 * pidfd_send_signal is from Linux 5.1, pidfd_open from 5.3, waitid's
 * P_PIDFD from 5.4 and PIDFD_NONBLOCK from 5.10, so every kernel lightc
 * runs on has them, but a seccomp filter can take them away:
 * lc_probe_kernel(LC_KFEAT_PIDFD) tests pidfd_open. <lightc/process.h>
 * has the module's forms, which decode how a child ended.
 */

/* pidfd_open's flag, O_NONBLOCK's value: a waitid(P_PIDFD) of a child that
 * has not changed state gives -EAGAIN instead of waiting */
#define PIDFD_NONBLOCK  04000

/* waitid's idtype: what its id names */
#define P_ALL    0   /* any child; id is not read */
#define P_PID    1   /* the child whose pid is id */
#define P_PGID   2   /* any child in the process group id, or the caller's for 0 */
#define P_PIDFD  3   /* the child that the pidfd id refers to */

/* waitid's options: which changes of state to report, at least one of the
 * first three, with WNOHANG, as for wait4, and WNOWAIT */
#define WSTOPPED    0x00000002   /* stopped by a signal */
#define WEXITED     0x00000004   /* ended */
#define WCONTINUED  0x00000008   /* continued by SIGCONT */
#define WNOWAIT     0x01000000   /* left waitable: the next wait reports it again */

/* The si_code of a child's siginfo: how it changed state */
#define CLD_EXITED     1   /* it exited, and status is its exit status */
#define CLD_KILLED     2   /* the signal in status killed it */
#define CLD_DUMPED     3   /* the signal in status killed it, and it dumped core */
#define CLD_TRAPPED    4   /* it is traced, and stopped for its tracer */
#define CLD_STOPPED    5   /* the signal in status stopped it */
#define CLD_CONTINUED  6   /* SIGCONT, in status, continued it */

/* The si_code of a queued signal, which sigqueue sends: a siginfo that
 * pidfd_send_signal passes to another process needs a code below 0 */
#define SI_QUEUE  (-1)

/*
 * The kernel's siginfo_t, 128 bytes on both arches, as waitid fills it for
 * a child: it writes signal, error, code, pid, uid and status, and nothing
 * else. signal is SIGCHLD, or 0 when WNOHANG found no child to report, and
 * the other five are then 0 too. code is a CLD_* value, pid is the child's
 * in the caller's pid namespace and uid its real uid. status is the exit
 * status, 0 to 255, for CLD_EXITED, and the signal for the other codes,
 * which for a tracer's CLD_TRAPPED can have ptrace's bits above it.
 */
typedef struct {
    int32_t  signal;
    int32_t  error;
    int32_t  code;
    int32_t  _pad0;
    int32_t  pid;
    uint32_t uid;
    int32_t  status;
    uint8_t  _pad[100];
} lc_child_info;

_Static_assert(sizeof(lc_child_info) == 128, "lc_child_info must be 128 bytes");

/*
 * The kernel's siginfo_t, 128 bytes on both arches, as a queued signal
 * carries it, for pidfd_send_signal. signal must be the signal the call
 * sends, or it gives -EINVAL. For a process other than the caller, code
 * must be below 0, as SI_QUEUE is, or it gives -EPERM: the codes from 0 up
 * are the kernel's own. pid and uid are the sender's, as the receiver sees
 * them, which the kernel does not check. value is the signal's sigval: the
 * receiver reads all of it as si_ptr and its low 32 bits as si_int, as
 * both arches are little-endian.
 */
typedef struct {
    int32_t  signal;
    int32_t  error;
    int32_t  code;
    int32_t  _pad0;
    int32_t  pid;
    uint32_t uid;
    uint64_t value;
    uint8_t  _pad[96];
} lc_queued_signal;

_Static_assert(sizeof(lc_queued_signal) == 128, "lc_queued_signal must be 128 bytes");

/*
 * The kernel's struct rusage, 144 bytes on both arches: the resources a
 * process used. The times are seconds and microseconds of CPU time, in
 * user mode and in the kernel, and max_resident_kib the largest resident
 * set, in KiB, which since Linux 6.2 the kernel sums only roughly from
 * counters per CPU, so a small process can show 0. Linux keeps shared_kib,
 * data_kib, stack_kib, swaps, messages_sent, messages_received and signals
 * at 0.
 */
typedef struct {
    int64_t user_seconds;
    int64_t user_microseconds;
    int64_t system_seconds;
    int64_t system_microseconds;
    int64_t max_resident_kib;
    int64_t shared_kib;
    int64_t data_kib;
    int64_t stack_kib;
    int64_t minor_faults;
    int64_t major_faults;
    int64_t swaps;
    int64_t blocks_in;
    int64_t blocks_out;
    int64_t messages_sent;
    int64_t messages_received;
    int64_t signals;
    int64_t voluntary_switches;
    int64_t involuntary_switches;
} lc_resource_usage;

_Static_assert(sizeof(lc_resource_usage) == 144, "lc_resource_usage must be 144 bytes");

/*
 * Open a pidfd for the process pid, as pidfd_open does. Returns the fd,
 * which is close-on-exec. flags is 0 or PIDFD_NONBLOCK; Linux 6.9 adds
 * PIDFD_THREAD, which lightc does not name. A process that has ended keeps
 * its pid until it is reaped, so a parent can open one for its child until
 * it waits for it. -ESRCH when no process has pid, and -EINVAL for a pid
 * of 0 or less, or, before 6.9, a thread that is not its process's first.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_pidfd_open(int32_t pid, uint32_t flags) {
    return lc_syscall2(SYS_pidfd_open, pid, flags);
}

/*
 * Send signal to the process that pidfd refers to, as pidfd_send_signal
 * does. With info NULL the receiver sees a kill from the caller; else
 * *info is the siginfo it sees, as lc_queued_signal says. flags is 0;
 * Linux 6.9 adds flags that choose a thread or a process group, which
 * lightc does not name. Signal 0 sends none and only checks that the
 * process is there: -ESRCH once it has been reaped. pidfd may also be a
 * /proc/<pid> directory; another fd gives -EBADF.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_pidfd_send_signal(int32_t pidfd, int32_t signal,
                                                                 const lc_queued_signal *info,
                                                                 uint32_t flags) {
    return lc_syscall4(SYS_pidfd_send_signal, pidfd, signal, (int64_t)info, flags);
}

/*
 * Wait for a child of the caller to change state, as waitid does. idtype
 * and id say which: P_PID and its pid, P_PIDFD and a pidfd of it, P_PGID
 * and a process group, or P_ALL. options has WEXITED, WSTOPPED or
 * WCONTINUED, at least one, for the changes to report, and WNOHANG and
 * WNOWAIT as needed. Returns 0, with *info filled unless info is NULL, and
 * *usage, unless NULL, with what the child used, its own and that of the
 * children it reaped; WNOHANG with no child to report sets info->signal
 * to 0 and leaves *usage alone. A child reported as ended is reaped,
 * unless options has WNOWAIT. -ECHILD when there is no such child to wait
 * for, -EAGAIN for a pidfd opened with PIDFD_NONBLOCK without WNOHANG.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_waitid(int32_t idtype, int32_t id, lc_child_info *info,
                                                      int32_t options, lc_resource_usage *usage) {
    return lc_syscall5(SYS_waitid, idtype, id, (int64_t)info, options, (int64_t)usage);
}

/* --- close_range --- */

/* close_range's flags. CLOSE_RANGE_UNSHARE gives the caller a table of fds
 * of its own first, as unshare(CLONE_FILES) does, where it shares one with
 * another process or thread: the fds are then closed in that copy alone,
 * and the kernel copies none of the range into it. CLOSE_RANGE_CLOEXEC,
 * from Linux 5.11, marks the fds close-on-exec instead of closing them:
 * Linux 5.10 refuses it with -EINVAL. */
#define CLOSE_RANGE_UNSHARE  (1U << 1)
#define CLOSE_RANGE_CLOEXEC  (1U << 2)

/*
 * Close every open fd from first to last, both included, as close_range
 * does, or with CLOSE_RANGE_CLOEXEC in flags mark each close-on-exec.
 * Returns 0. A last above the highest open fd stops there, so (3, ~0U, 0)
 * closes every fd from 3 up. -EINVAL for first above last or another
 * flag, and -ENOMEM where CLOSE_RANGE_UNSHARE cannot copy the table. It is
 * from Linux 5.9, older than lightc's floor of 5.10, but a seccomp filter
 * can answer it with -ENOSYS, as lc_probe_kernel(LC_KFEAT_CLOSE_RANGE)
 * tells; <lightc/process.h>'s lc_close_range then closes what
 * /proc/self/fd lists instead.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_close_range(uint32_t first, uint32_t last, uint32_t flags) {
    return lc_syscall3(SYS_close_range, first, last, flags);
}

/* --- File I/O --- */

/* Open `path`, relative to the current directory. Returns the fd. */
static inline lc_sysret lc_kernel_open_file(const char *path, int32_t flags, int32_t mode) {
    return lc_syscall4(SYS_openat, AT_FDCWD, (int64_t)path, flags, mode);
}

/* Open `path`, relative to the directory `dirfd`. Returns the fd. */
static inline lc_sysret lc_kernel_open_file_at(int32_t dirfd, const char *path, int32_t flags, int32_t mode) {
    return lc_syscall4(SYS_openat, dirfd, (int64_t)path, flags, mode);
}

/* Close `fd`. */
static inline lc_sysret lc_kernel_close_file(int32_t fd) {
    return lc_syscall1(SYS_close, fd);
}

/* One read of up to `count` bytes. Returns the count read, 0 at EOF. */
static inline lc_sysret lc_kernel_read_bytes(int32_t fd, void *buf, size_t count) {
    return lc_syscall3(SYS_read, fd, (int64_t)buf, (int64_t)count);
}

/* One write of up to `count` bytes. Returns the count written. */
static inline lc_sysret lc_kernel_write_bytes(int32_t fd, const void *buf, size_t count) {
    return lc_syscall3(SYS_write, fd, (int64_t)buf, (int64_t)count);
}

/*
 * EINTR- and partial-I/O-safe wrappers.
 *
 * The raw read/write syscalls can (a) fail with -EINTR when a signal arrives —
 * a transient condition that must be retried, not treated as EOF or a hard
 * error — and (b) transfer fewer bytes than requested. All buffered I/O, print,
 * and logging should go through these instead of the raw calls so a signal or a
 * short write never silently drops data.
 */

/* Write all `count` bytes: retries EINTR, loops over partial writes. Returns
 * `count` on full success, a negative errno on a hard error before completion,
 * or a short count if the fd stops accepting bytes (e.g. a 0-return). */
static inline lc_sysret lc_kernel_write_all(int32_t fd, const void *buf, size_t count) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t written = 0;
    while (written < count) {
        lc_sysret ret = lc_syscall3(SYS_write, fd, (int64_t)(p + written),
                                    (int64_t)(count - written));
        if (ret < 0) {
            if (ret == -LC_ERR_INTR) continue;  /* interrupted — retry */
            return ret;                          /* hard error */
        }
        if (ret == 0) break;                     /* no progress */
        written += (size_t)ret;
    }
    return (lc_sysret)written;
}

/* Single read that retries only EINTR. A short read is normal and returned as
 * is (0 = EOF); the caller decides whether to loop. Negative = hard error. */
static inline lc_sysret lc_kernel_read_retry(int32_t fd, void *buf, size_t count) {
    for (;;) {
        lc_sysret ret = lc_syscall3(SYS_read, fd, (int64_t)buf, (int64_t)count);
        if (ret == -LC_ERR_INTR) continue;
        return ret;
    }
}

/* Read up to `count` bytes, retrying EINTR and looping over short reads until
 * the buffer is full or EOF. Returns the byte count (< count means EOF) or a
 * negative errno on a hard error. */
static inline lc_sysret lc_kernel_read_all(int32_t fd, void *buf, size_t count) {
    uint8_t *p = (uint8_t *)buf;
    size_t total = 0;
    while (total < count) {
        lc_sysret ret = lc_syscall3(SYS_read, fd, (int64_t)(p + total),
                                    (int64_t)(count - total));
        if (ret < 0) {
            if (ret == -LC_ERR_INTR) continue;
            return ret;         /* hard error */
        }
        if (ret == 0) break;    /* EOF */
        total += (size_t)ret;
    }
    return (lc_sysret)total;
}

/* Move the file offset of `fd`. Returns the new offset. */
static inline lc_sysret lc_kernel_seek_position(int32_t fd, int64_t offset, int32_t whence) {
    return lc_syscall3(SYS_lseek, fd, offset, whence);
}

/* Issue the ioctl `request` on `fd`. */
static inline lc_sysret lc_kernel_device_control(int32_t fd, uint64_t request, void *arg) {
    return lc_syscall3(SYS_ioctl, fd, (int64_t)request, (int64_t)arg);
}

/*
 * Flush what the file fd is open on holds to its storage, data and
 * metadata, as fsync does, and wait until the device has it. For a
 * directory, fd may be open read-only, and what it holds are its entries:
 * the names that a create, rename, link or unlink made or took away there,
 * which an fsync of the file alone does not flush. An error, such as -EIO,
 * means that some of it may be lost; a filesystem with no fsync, as /proc,
 * gives -EINVAL.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_sync_file(int32_t fd) {
    return lc_syscall1(SYS_fsync, fd);
}

/* --- Directories --- */

/* Read directory entries of `fd` into `buf`, as getdents64 records. */
static inline lc_sysret lc_kernel_read_directory(int32_t fd, void *buf, size_t count) {
    return lc_syscall3(SYS_getdents64, fd, (int64_t)buf, (int64_t)count);
}

/* --- Sockets --- */

/*
 * Copy the local address of socket fd into addr, which has room for
 * *addr_length bytes, and set *addr_length to the address's full size. An
 * address larger than that room is cut short. After a bind to port 0 this
 * gives the port the kernel picked: pass an lc_socket_address from
 * <lightc/socket.h>, with *addr_length = sizeof(lc_socket_address).
 */
static inline lc_sysret lc_kernel_getsockname(int32_t fd, void *addr, uint32_t *addr_length) {
    return lc_syscall3(SYS_getsockname, fd, (int64_t)addr, (int64_t)addr_length);
}

/* --- Memory --- */

/* Map memory, as mmap does. Returns MAP_FAILED on any error. */
static inline void *lc_kernel_map_memory(void *addr, size_t len, int32_t prot, int32_t flags,
                                         int32_t fd, int64_t offset) {
    /* The raw syscall returns -errno (e.g. -ENOMEM) on failure, not MAP_FAILED.
     * Any value in [-4095, -1] is an error code; normalize it to MAP_FAILED so
     * callers can rely on a single `== MAP_FAILED` check. */
    uintptr_t ret = (uintptr_t)lc_syscall6(SYS_mmap, (int64_t)addr, (int64_t)len,
                                           prot, flags, fd, offset);
    if (ret >= (uintptr_t)-4095) return MAP_FAILED;
    return (void *)ret;
}

/* Unmap the `len` bytes at `addr`. */
static inline lc_sysret lc_kernel_unmap_memory(void *addr, size_t len) {
    return lc_syscall2(SYS_munmap, (int64_t)addr, (int64_t)len);
}

/* Change the protection of the `len` bytes at `addr`. */
static inline lc_sysret lc_kernel_protect_memory(void *addr, size_t len, int32_t prot) {
    return lc_syscall3(SYS_mprotect, (int64_t)addr, (int64_t)len, prot);
}

/* Move the end of the data segment, as brk does. */
static inline lc_sysret lc_kernel_set_heap_end(void *addr) {
    return lc_syscall1(SYS_brk, (int64_t)addr);
}

/* madvise advice flags */
#define MADV_DONTNEED  4
#define MADV_DONTFORK  10   /* a child of fork gets no copy of the range */

/* madvise's advice to read the range in ahead of use, which lc_file_map's
 * LC_FILE_MAP_WILLNEED gives */
#define MADV_WILLNEED  3

/* Advise the kernel about the `len` bytes at `addr`, as madvise does. */
static inline lc_sysret lc_kernel_advise_memory(void *addr, size_t len, int32_t advice) {
    return lc_syscall3(SYS_madvise, (int64_t)addr, (int64_t)len, advice);
}

/* --- Threading --- */

/* The thread id of the caller. */
static inline int32_t lc_kernel_get_thread_id(void) {
    return (int32_t)lc_syscall0(SYS_gettid);
}

/* futex operations */
#define FUTEX_WAIT  0
#define FUTEX_WAKE  1
/* Or'd into an operation: the futex is private to this process. A private
 * wait is woken only by a private wake of the same process. */
#define FUTEX_PRIVATE_FLAG 128

/*
 * Wait on the shared futex at `addr` while it holds `expected`.
 *
 * futex takes six arguments: uaddr, op, val, timeout, uaddr2 and val3.
 * FUTEX_WAIT reads only the first four, FUTEX_WAKE the first three, and
 * the rest are passed as 0. A NULL timeout waits with no time limit.
 * These two are shared futexes, which also work between processes that
 * map the same memory; lightc's sync objects use private ones.
 */
static inline lc_sysret lc_kernel_futex_wait(int32_t *addr, int32_t expected) {
    return lc_syscall6(SYS_futex, (int64_t)addr, FUTEX_WAIT, expected, 0, 0, 0);
}

/* Wake up to `count` waiters of the shared futex at `addr`. */
static inline lc_sysret lc_kernel_futex_wake(int32_t *addr, int32_t count) {
    return lc_syscall6(SYS_futex, (int64_t)addr, FUTEX_WAKE, count, 0, 0, 0);
}

/* --- Time --- */

#define LC_CLOCK_REALTIME  0
#define LC_CLOCK_MONOTONIC 1

/* CLOCK_BOOTTIME: CLOCK_MONOTONIC and the time the machine has spent
 * suspended, so it goes on through a suspend, where CLOCK_MONOTONIC
 * stops. <lightc/time.h>'s lc_time_boottime_ms reads it. */
#define LC_CLOCK_BOOTTIME  7

/* lc_kernel_clock_sleep's flag: the time is a deadline on the clock */
#define LC_TIMER_ABSTIME   1

typedef struct {
    int64_t seconds;
    int64_t nanoseconds;
} lc_timespec;

/* Read the clock `clock_id` into `*ts`. */
static inline lc_sysret lc_kernel_get_clock(int32_t clock_id, lc_timespec *ts) {
    return lc_syscall2(SYS_clock_gettime, clock_id, (int64_t)ts);
}

/* Sleep for `*duration`. An interrupting signal ends it early with -EINTR. */
static inline lc_sysret lc_kernel_sleep(const lc_timespec *duration) {
    return lc_syscall2(SYS_nanosleep, (int64_t)duration, 0);
}

/* Sleep on the clock `clock_id` until `*request`, a deadline on it when
 * flags has LC_TIMER_ABSTIME, or else for `*request` as a duration. An
 * interrupting signal ends it early with -EINTR; a duration's sleep then
 * writes what was left to `*remaining`, unless it is NULL. A deadline is the
 * same after an interruption, so sleeping again to it loses no time. */
static inline lc_sysret lc_kernel_clock_sleep(int32_t clock_id, int32_t flags,
                                              const lc_timespec *request, lc_timespec *remaining) {
    return lc_syscall4(SYS_clock_nanosleep, clock_id, flags, (int64_t)request, (int64_t)remaining);
}

/* timerfd_create's flags, O_CLOEXEC's and O_NONBLOCK's values */
#define TFD_CLOEXEC   02000000
#define TFD_NONBLOCK  04000

/* timerfd_settime's flags: the time is a deadline on the timer's clock;
 * and, with that on LC_CLOCK_REALTIME, a read fails with -ECANCELED once
 * the clock is set, so the program can see its deadline moved */
#define TFD_TIMER_ABSTIME        1
#define TFD_TIMER_CANCEL_ON_SET  2

/* The setting of a timer, the kernel's struct __kernel_itimerspec: it
 * expires first at value, then every interval. An interval of zero expires
 * once, and a value of zero disarms the timer. */
typedef struct {
    lc_timespec interval;
    lc_timespec value;
} lc_timer_spec;

/*
 * Create a timer descriptor on the clock clock_id, as timerfd_create does.
 * Returns the fd, with its timer disarmed. A read of it gives a uint64_t,
 * the number of expirations since the timer was set or last read, and
 * waits for one unless flags has TFD_NONBLOCK. The clocks it takes are
 * LC_CLOCK_REALTIME, LC_CLOCK_MONOTONIC, CLOCK_BOOTTIME (7), and the
 * alarm clocks with CAP_WAKE_ALARM. <lightc/time.h>'s lc_timer_fd_create
 * makes it close-on-exec unless asked not to.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_create_timer_fd(int32_t clock_id, int32_t flags) {
    return lc_syscall2(SYS_timerfd_create, clock_id, flags);
}

/* Set the timer of the timer descriptor fd to *new_value, as
 * timerfd_settime does, and write its setting before to *old_value unless
 * it is NULL. With TFD_TIMER_ABSTIME in flags new_value->value is a time on
 * the timer's clock, and without it a time from now. */
[[nodiscard]] static inline lc_sysret lc_kernel_set_timer_fd(int32_t fd, int32_t flags,
                                                            const lc_timer_spec *new_value,
                                                            lc_timer_spec *old_value) {
    return lc_syscall4(SYS_timerfd_settime, fd, flags, (int64_t)new_value, (int64_t)old_value);
}

/* --- Signals --- */

/*
 * Kernel sigaction struct, as rt_sigaction reads and writes it.
 * Same layout on x86_64 and aarch64: 32 bytes, mask at offset 24. arm64
 * defines SA_RESTORER too (for AArch32 tasks), so its struct also has the
 * restorer slot. Only x86_64 uses it; on aarch64 restorer stays NULL and
 * SA_RESTORER is never set.
 */
typedef struct {
    void    *handler;
    uint64_t flags;
    void    *restorer;
    uint64_t mask;
} lc_kernel_sigaction;

/*
 * signalfd_siginfo — 128 bytes: the record a read of a signalfd gives for
 * each signal, and the one a handler of lc_signal_action (<lightc/signal.h>)
 * gets. The kernel's signalfd_copyinfo (fs/signalfd.c) fills signal, error
 * and code, then the fields of the signal's kind, and zeroes the rest: pid
 * and uid for a kill; pid, uid, int_val and ptr_val for a queued signal;
 * tid, overrun, int_val and ptr_val for a POSIX timer's; band and fd for
 * SIGIO; pid, uid, status, utime and stime for SIGCHLD; addr for a fault,
 * with addr_lsb for a memory error's SIGBUS; and syscall, call_addr and
 * arch for a seccomp filter's SIGSYS. trapno is only filled on arches
 * other than x86_64 and aarch64.
 */
typedef struct lc_signal_info {
    uint32_t signal;
    int32_t  error;
    int32_t  code;
    uint32_t pid;
    uint32_t uid;
    int32_t  fd;
    uint32_t tid;
    uint32_t band;
    uint32_t overrun;
    uint32_t trapno;
    int32_t  status;
    int32_t  int_val;
    uint64_t ptr_val;
    uint64_t utime;
    uint64_t stime;
    uint64_t addr;
    uint16_t addr_lsb;
    uint16_t _pad2;
    int32_t  syscall;
    uint64_t call_addr;
    uint32_t arch;
    uint8_t  _pad[28];
} lc_signal_info;

_Static_assert(sizeof(lc_signal_info) == 128, "lc_signal_info must be 128 bytes");

/* Reset a signal to SIG_DFL. Safe to call in child after fork (no restorer needed). */
static inline lc_sysret lc_kernel_reset_signal(int32_t signum) {
    lc_kernel_sigaction sa;
    sa.handler = SIG_DFL;
    sa.flags = 0;
    sa.restorer = NULL;
    sa.mask = 0;
    return lc_syscall4(SYS_rt_sigaction, signum, (int64_t)&sa, 0, 8);
}

/* Set signal mask. how: LC_SIG_BLOCK/UNBLOCK/SETMASK. mask is a 64-bit bitmask. */
static inline lc_sysret lc_kernel_set_signal_mask(int32_t how, const uint64_t *new_mask,
                                                    uint64_t *old_mask) {
    return lc_syscall4(SYS_rt_sigprocmask, how, (int64_t)new_mask, (int64_t)old_mask, 8);
}

/* Create or update a signalfd. fd=-1 to create new. mask is a 64-bit bitmask. */
static inline lc_sysret lc_kernel_create_signal_fd(int32_t fd, const uint64_t *mask,
                                                     int32_t flags) {
    return lc_syscall4(SYS_signalfd4, fd, (int64_t)mask, 8, flags);
}

/* Send a signal to a process. */
static inline lc_sysret lc_kernel_send_signal(int32_t pid, int32_t signal) {
    return lc_syscall2(SYS_kill, pid, signal);
}

/* Send a signal to the thread tid of the process tgid, as tgkill does.
 * The signal is pending for that thread alone: no other thread takes it,
 * or reads it from a signalfd. Signal 0 sends none, and only checks that
 * the thread is there: -ESRCH when it is not. */
static inline lc_sysret lc_kernel_send_thread_signal(int32_t tgid, int32_t tid, int32_t signal) {
    return lc_syscall3(SYS_tgkill, tgid, tid, signal);
}

/*
 * Wait for a signal of the set at `mask` and take it, as rt_sigtimedwait
 * does: value = its number. It takes one pending for the process, or sent
 * to the calling thread alone, the lowest-numbered first, as a read of a
 * signalfd takes them, and waits while none is. The set's signals must be
 * blocked in the calling thread, and in every other thread for those sent
 * to the process, or one can go to its handler or default action instead.
 * `info` gets the kernel's siginfo_t of the signal, 128 bytes, unless it is
 * NULL. `timeout` bounds the wait: NULL waits for ever, and {0, 0} only
 * looks. A wait that ends with none taken gives -EAGAIN, and one that a
 * handler interrupts -EINTR.
 */
static inline lc_sysret lc_kernel_wait_for_signal(const uint64_t *mask, void *info,
                                                   const lc_timespec *timeout) {
    return lc_syscall4(SYS_rt_sigtimedwait, (int64_t)mask, (int64_t)info, (int64_t)timeout, 8);
}

/* sigaltstack's flags: in the stack it reads back, SS_ONSTACK says the
 * thread runs on it now and SS_DISABLE that it has none; in a new stack,
 * SS_DISABLE takes the thread's away */
#define SS_ONSTACK  1
#define SS_DISABLE  2

/* An alternate signal stack, the kernel's stack_t: 24 bytes on both
 * arches. base is its lowest address, and size its length in bytes. */
typedef struct {
    void    *base;
    int32_t  flags;
    size_t   size;
} lc_signal_stack;

/*
 * Set the alternate signal stack of the calling thread to *new_stack, as
 * sigaltstack does, and write the one before to *old_stack. Either may be
 * NULL: NULL and &old only read it. A handler installed with SA_ONSTACK
 * runs on that stack. One smaller than the arch's MINSIGSTKSZ, 2048 bytes
 * on x86_64 and 5120 on aarch64, gives -ENOMEM, and a change while the
 * thread runs on it -EPERM. A child that clone makes with CLONE_VM and
 * without CLONE_VFORK starts with none, and a thread of lc_thread_create
 * then sets its own, which lightc maps beside its stack; a fork's child,
 * and a vfork's, keep their parent's, and an exec drops it.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_set_signal_stack(const lc_signal_stack *new_stack,
                                                                lc_signal_stack *old_stack) {
    return lc_syscall2(SYS_sigaltstack, (int64_t)new_stack, (int64_t)old_stack);
}

/* --- Event counters --- */

/* eventfd2's flags: EFD_CLOEXEC and EFD_NONBLOCK have O_CLOEXEC's and
 * O_NONBLOCK's values, and with EFD_SEMAPHORE a read takes 1 from the
 * counter instead of all of it */
#define EFD_SEMAPHORE  1
#define EFD_CLOEXEC    02000000
#define EFD_NONBLOCK   04000

/*
 * Create an event counter descriptor, with its counter at initial, as
 * eventfd2 does. Returns the fd. A write of a uint64_t adds it to the
 * counter, and a read of one takes the whole counter and sets it to 0, or
 * with EFD_SEMAPHORE takes 1 from it and gives 1. A read waits while the
 * counter is 0, and a write while the sum would pass UINT64_MAX - 1,
 * unless flags has EFD_NONBLOCK. <lightc/event.h> has the lc_result
 * forms, which make it close-on-exec unless asked not to.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_create_event_fd(uint32_t initial, int32_t flags) {
    return lc_syscall2(SYS_eventfd2, initial, flags);
}

/* --- Waiting on descriptors: ppoll --- */

/* ppoll's events, the same on both arches (asm-generic/poll.h): what an
 * lc_pollfd waits for, in events, and what the kernel found, in revents.
 * POLLERR, POLLHUP and POLLNVAL come in revents whether events asks for
 * them or not. <lightc/event.h> names them LC_POLL*. */
#define POLLIN     0x0001   /* data to read, or an end of file; for a pidfd, its process has ended */
#define POLLPRI    0x0002   /* urgent data, or a change that the file reports so */
#define POLLOUT    0x0004   /* a write would not wait */
#define POLLERR    0x0008   /* an error; for a pipe's write end, no reader is left */
#define POLLHUP    0x0010   /* hung up: for a pipe's read end, no writer is left */
#define POLLNVAL   0x0020   /* fd is no open descriptor */
#define POLLRDHUP  0x2000   /* the peer of a stream socket has shut its writing down */

/* The kernel's struct pollfd, 8 bytes on both arches: one descriptor that
 * ppoll waits on. fd is the descriptor, or below 0 for an entry that the
 * kernel skips and whose revents it sets to 0. events holds the POLL*
 * flags to wait for, and the kernel writes the ones it found to revents,
 * which the caller need not clear. */
typedef struct lc_pollfd {
    int32_t fd;
    int16_t events;
    int16_t revents;
} lc_pollfd;

_Static_assert(sizeof(lc_pollfd) == 8, "lc_pollfd must be 8 bytes");

/*
 * Wait until one of the count descriptors of fds is ready, as ppoll does,
 * and write to each entry's revents what the kernel found on its fd.
 * Returns how many entries have a revents other than 0, or 0 when timeout
 * ran out first.
 *
 * timeout is how long to wait, on CLOCK_MONOTONIC: NULL waits with no
 * limit, and 0 looks once without waiting. Linux writes what is left of it
 * back to *timeout as the call returns, 0 once it has run out, which is why
 * it is not const; a timeout of 0 stays 0. <lightc/event.h>'s lc_poll takes
 * a deadline instead and computes the timeout for each call.
 *
 * mask, unless NULL, is the thread's signal mask for the wait alone, a
 * 64-bit bitmask of which bit n - 1 is signal n, and mask_size its size,
 * 8: the kernel sets it as the wait starts and puts the thread's own back
 * as it ends, in one step each, so a signal that the thread blocks and
 * mask does not is taken during the wait only, and one already pending
 * ends the wait at once, unless a descriptor is ready. Another mask_size
 * gives -EINVAL.
 *
 * A handled signal ends the wait with -EINTR, also from a handler
 * installed with SA_RESTART: the kernel never restarts a poll. A count
 * above RLIMIT_NOFILE gives -EINVAL, and so does a timeout with negative
 * seconds or nanoseconds outside 0 to 999999999.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_ppoll(lc_pollfd *fds, uint32_t count, lc_timespec *timeout,
                                                     const uint64_t *mask, size_t mask_size) {
    return lc_syscall5(SYS_ppoll, (int64_t)fds, (int64_t)count, (int64_t)timeout, (int64_t)mask,
                       (int64_t)mask_size);
}

/* --- Terminals: modes, window size and pseudo-terminals ---
 *
 * The requests that lc_kernel_device_control makes on a terminal, the two
 * structures they read and write, and the bits of the modes that a raw
 * mode changes, under the kernel's names. x86_64 and aarch64 both take
 * them from the kernel's asm-generic/ioctls.h and asm-generic/termbits.h,
 * so each value and layout is the same on both arches. A request on an fd
 * that is no terminal gives -ENOTTY, so TCGETS tells whether an fd is one.
 *
 * A pseudo-terminal, a pty, is a pair of ends: the master, which each open
 * of /dev/ptmx makes anew, and its peer, the terminal a program runs on,
 * which shows in /dev/pts. What one end writes, the other reads, through
 * the peer's modes. The peer starts locked, and opening it gives -EIO
 * until TIOCSPTLCK unlocks it. TIOCGPTPEER (Linux 4.13, older than
 * lightc's floor of 5.10) then opens it from the master's fd, by no path,
 * so that nothing put at a path in /dev/pts can stand in for it.
 */

/*
 * The requests, as lc_kernel_device_control(fd, request, arg) makes them:
 *
 *   TCGETS       writes the terminal's modes to the lc_termios at arg.
 *   TCSETS       sets them from the lc_termios at arg, at once, as
 *                tcsetattr's TCSANOW does: it neither waits for output to
 *                drain nor drops input.
 *   TIOCGWINSZ   writes the terminal's window size to the lc_winsize at arg.
 *   TIOCSWINSZ   sets it from the lc_winsize at arg. A change sends SIGWINCH
 *                to the terminal's foreground process group. The two ends
 *                of a pty share one size, which either end sets, and a
 *                change sends SIGWINCH to the peer's foreground group.
 *   TIOCSCTTY    makes the terminal the controlling terminal of the caller's
 *                session, and the caller's process group its foreground
 *                one. arg is no pointer but 0, or 1 to take the terminal
 *                from another session that has it, which needs
 *                CAP_SYS_ADMIN. The caller must lead its session, as
 *                lc_kernel_create_session makes it, and the session must
 *                have no controlling terminal yet: -EPERM otherwise, and
 *                for a terminal that another session has. A session that
 *                has this terminal already gets 0.
 *   TIOCSPTLCK   on a master, locks its peer when the int32_t at arg is
 *                other than 0, and unlocks it when it is 0.
 *   TIOCGPTPEER  on a master, opens its peer and returns the new fd. arg is
 *                no pointer but the open's flags: O_RDWR, O_NOCTTY, which
 *                keeps the peer from becoming the controlling terminal of
 *                a session leader that has none, and O_CLOEXEC. -EIO on a
 *                terminal that is no master, and while the peer is
 *                locked: that failed open also makes the fds already open
 *                on the peer give -EIO, until an open of it succeeds.
 */
#define TCGETS       0x5401
#define TCSETS       0x5402
#define TIOCSCTTY    0x540E
#define TIOCGWINSZ   0x5413
#define TIOCSWINSZ   0x5414
#define TIOCSPTLCK   0x40045431
#define TIOCGPTPEER  0x5441

/*
 * The bits of an lc_termios's modes that a raw mode clears, as cfmakeraw
 * does, so that the terminal hands each byte on as it comes, and CS8,
 * which it sets.
 *
 * input_flags: IGNBRK ignores a break, and BRKINT makes one send SIGINT;
 * PARMRK marks a byte that has a parity or framing error; ISTRIP clears
 * the eighth bit of each byte; INLCR turns NL into CR, IGNCR drops CR, and
 * ICRNL turns CR into NL; IXON stops output at the STOP character, ^S,
 * until the START character, ^Q.
 *
 * output_flags: OPOST processes output, as ONLCR's NL into CR NL does.
 *
 * control_flags: CSIZE masks the size of a character, which CS8 makes 8
 * bits, and PARENB adds a parity bit to each.
 *
 * local_flags: ISIG makes the INTR, QUIT and SUSP characters send SIGINT,
 * SIGQUIT and SIGTSTP; ICANON, canonical mode, reads by lines, which the
 * ERASE and KILL characters edit; ECHO echoes each byte read; ECHONL, in
 * canonical mode, echoes NL even without ECHO; IEXTEN makes the
 * characters of the extensions, such as LNEXT and WERASE, special.
 */
#define IGNBRK  0x001
#define BRKINT  0x002
#define PARMRK  0x008
#define ISTRIP  0x020
#define INLCR   0x040
#define IGNCR   0x080
#define ICRNL   0x100
#define IXON    0x400
#define OPOST   0x01
#define CSIZE   0x00000030
#define CS8     0x00000030
#define PARENB  0x00000100
#define ISIG    0x00001
#define ICANON  0x00002
#define ECHO    0x00008
#define ECHONL  0x00040
#define IEXTEN  0x08000

/* Two indexes of an lc_termios's control_characters, and its length. In
 * non-canonical mode, without ICANON, a read waits for VMIN bytes, and
 * VTIME is a timer in tenths of a second: VMIN 1 and VTIME 0, a raw
 * mode's, make a read return as soon as there is one byte. */
#define VTIME  5
#define VMIN   6
#define NCCS   19

/*
 * A terminal's modes, the kernel's struct termios as TCGETS and TCSETS
 * take it: 36 bytes on both arches. It is not glibc's struct termios,
 * which has 32 control characters and two speeds after them, 60 bytes in
 * all, and of which the kernel reads and writes only the first 36.
 * input_flags, output_flags, control_flags and local_flags hold the bits
 * above, and others lightc does not name, such as the line speed in
 * control_flags. line_discipline is 0, N_TTY, for every terminal but one
 * that a program has set another on. control_characters holds the special
 * characters, such as INTR and EOF, by their V* indexes, and VMIN and
 * VTIME. Change a terminal's modes by reading them with TCGETS, changing
 * the bits and characters wanted, and setting them with TCSETS, so that
 * the rest stay as they were.
 */
typedef struct {
    uint32_t input_flags;
    uint32_t output_flags;
    uint32_t control_flags;
    uint32_t local_flags;
    uint8_t  line_discipline;
    uint8_t  control_characters[NCCS];
} lc_termios;

_Static_assert(sizeof(lc_termios) == 36, "lc_termios must be 36 bytes");

/*
 * A terminal's window size, the kernel's struct winsize as TIOCGWINSZ and
 * TIOCSWINSZ take it: 8 bytes on both arches. rows and columns count
 * characters, and width_pixels and height_pixels are the window's size in
 * pixels, 0 where nobody set them. A pty keeps the size for programs to
 * read and does nothing else with it; a new pty's is all 0.
 */
typedef struct {
    uint16_t rows;
    uint16_t columns;
    uint16_t width_pixels;
    uint16_t height_pixels;
} lc_winsize;

_Static_assert(sizeof(lc_winsize) == 8, "lc_winsize must be 8 bytes");

/* --- Filesystem --- */

/* mount flags */
#define MS_RDONLY       1
#define MS_NOSUID       2
#define MS_NODEV        4
#define MS_NOEXEC       8
#define MS_REMOUNT      32
#define MS_BIND         4096
#define MS_REC          16384
#define MS_PRIVATE      (1 << 18)
#define MS_SLAVE        (1 << 19)

/* umount flags */
#define MNT_DETACH  2

/* unlinkat flags */
#define AT_REMOVEDIR  0x200

/* fchownat / fchmodat flags */
#define AT_SYMLINK_NOFOLLOW  0x100

/* faccessat2 flags */
#define AT_EACCESS  0x200

/* access modes */
#define F_OK  0
#define R_OK  4
#define W_OK  2
#define X_OK  1

/*
 * Mount `source` on `target`, as mount(2) does.
 *
 * It needs CAP_SYS_ADMIN in the user namespace that owns the caller's mount
 * namespace. So the first process of new user and mount namespaces, which
 * has every capability in them, can mount a tmpfs, make bind mounts and
 * change propagation, MS_PRIVATE among it, with no privilege outside. The
 * mounts that a mount namespace made in a new user namespace copied from
 * its parent are locked: see lc_kernel_umount.
 */
static inline lc_sysret lc_kernel_mount(const char *source, const char *target,
                                         const char *fstype, uint64_t flags, const void *data) {
    return lc_syscall5(SYS_mount, (int64_t)source, (int64_t)target,
                       (int64_t)fstype, (int64_t)flags, (int64_t)data);
}

/*
 * Unmount `target`.
 *
 * Of umount2's flags this header names MNT_DETACH. A busy mount gives
 * -EBUSY, but MNT_DETACH takes it from the tree at once, and the kernel
 * frees it when its last user is done. A mount that a mount namespace made
 * in a new user namespace copied from its parent is locked to the mount
 * above it and gives -EINVAL, so that the new user namespace cannot uncover
 * what the mount hides.
 */
static inline lc_sysret lc_kernel_umount(const char *target, int32_t flags) {
    return lc_syscall2(SYS_umount2, (int64_t)target, flags);
}

/*
 * Make `new_root` the root mount, and move the old one to `put_old`.
 *
 * new_root must be a mount point, and put_old a directory at or below it;
 * pivot_root(2) gives the rest of the rules. A container's setup then
 * changes directory to "/" and detaches the old root with
 * lc_kernel_umount(put_old, MNT_DETACH).
 */
static inline lc_sysret lc_kernel_pivot_root(const char *new_root, const char *put_old) {
    return lc_syscall2(SYS_pivot_root, (int64_t)new_root, (int64_t)put_old);
}

/* Change the current directory to `path`. */
static inline lc_sysret lc_kernel_chdir(const char *path) {
    return lc_syscall1(SYS_chdir, (int64_t)path);
}

/* Create the directory `path`, relative to `dirfd`. */
static inline lc_sysret lc_kernel_mkdirat(int32_t dirfd, const char *path, int32_t mode) {
    return lc_syscall3(SYS_mkdirat, dirfd, (int64_t)path, mode);
}

/*
 * Create the file node `path`, relative to `dirfd`: a FIFO, a device or the like.
 *
 * mode holds the file type, such as S_IFIFO (0010000) or S_IFCHR (0020000),
 * and the permission bits; dev is the device number, as the kernel's
 * new_encode_dev packs it: (minor & 0xff) | major << 8 | (minor & ~0xff) << 12.
 * A character or block device needs CAP_MKNOD in the initial user namespace,
 * so a process in a user namespace of its own gets -EPERM for one, except
 * for a whiteout, the character device 0:0, which overlayfs takes for a
 * deleted file. A FIFO needs no privilege.
 */
static inline lc_sysret lc_kernel_mknodat(int32_t dirfd, const char *path, int32_t mode, uint64_t dev) {
    return lc_syscall4(SYS_mknodat, dirfd, (int64_t)path, mode, (int64_t)dev);
}

/* Create the symlink `linkpath`, relative to `dirfd`, pointing at `target`. */
static inline lc_sysret lc_kernel_symlinkat(const char *target, int32_t dirfd, const char *linkpath) {
    return lc_syscall3(SYS_symlinkat, (int64_t)target, dirfd, (int64_t)linkpath);
}

/* Remove `path`, relative to `dirfd`: a directory with AT_REMOVEDIR. */
static inline lc_sysret lc_kernel_unlinkat(int32_t dirfd, const char *path, int32_t flags) {
    return lc_syscall3(SYS_unlinkat, dirfd, (int64_t)path, flags);
}

/* Read the target of the symlink `path` into `buf`. Returns its length, with no NUL. */
static inline lc_sysret lc_kernel_readlinkat(int32_t dirfd, const char *path, char *buf, size_t bufsiz) {
    return lc_syscall4(SYS_readlinkat, dirfd, (int64_t)path, (int64_t)buf, (int64_t)bufsiz);
}

/* Change the owner of `path`, relative to `dirfd`. */
static inline lc_sysret lc_kernel_fchownat(int32_t dirfd, const char *path,
                                            uint32_t uid, uint32_t gid, int32_t flags) {
    return lc_syscall5(SYS_fchownat, dirfd, (int64_t)path, uid, gid, flags);
}

/*
 * Change the mode of path, relative to dirfd. With flags 0 this is fchmodat,
 * which follows a symlink to its target. The kernel's fchmodat has no flags
 * argument, so non-zero flags such as AT_SYMLINK_NOFOLLOW go to fchmodat2,
 * which needs Linux 6.6. Older kernels return -ENOSYS for it, which this
 * returns as -EOPNOTSUPP. The call never falls back to fchmodat: that would
 * drop the flags and change the mode of the symlink's target. Linux has no
 * symlink modes, so AT_SYMLINK_NOFOLLOW on a symlink gives -EOPNOTSUPP on
 * every kernel.
 *
 * To refuse symlinks before 6.6, do what glibc does: open path with
 * O_PATH | O_NOFOLLOW | O_CLOEXEC, fstat the fd and stop with -EOPNOTSUPP if
 * it is a symlink, otherwise chmod "/proc/self/fd/<fd>" with flags 0 (needs
 * /proc mounted). O_PATH is above, and lc_file_stat_fd (<lightc/io.h>) gives
 * the type of the file an fd holds.
 */
static inline lc_sysret lc_kernel_fchmodat(int32_t dirfd, const char *path, int32_t mode, int32_t flags) {
    if (flags == 0) return lc_syscall3(SYS_fchmodat, dirfd, (int64_t)path, mode);
    lc_sysret ret = lc_syscall4(SYS_fchmodat2, dirfd, (int64_t)path, mode, flags);
    return ret == -LC_ERR_NOSYS ? -LC_ERR_OPNOTSUPP : ret;
}

/* Check whether `path`, relative to `dirfd`, allows `mode`. */
static inline lc_sysret lc_kernel_faccessat2(int32_t dirfd, const char *path, int32_t mode, int32_t flags) {
    return lc_syscall4(SYS_faccessat2, dirfd, (int64_t)path, mode, flags);
}

/* renameat2 flags: fail with -EEXIST where new_path exists; swap the two
 * paths, which must both exist; leave a whiteout, overlayfs's mark of a
 * removed file, at old_path, which needs CAP_MKNOD */
#define RENAME_NOREPLACE  1
#define RENAME_EXCHANGE   2
#define RENAME_WHITEOUT   4

/*
 * Rename old_path, relative to old_dirfd, to new_path, relative to
 * new_dirfd, as renameat2 does.
 *
 * With flags 0 it is renameat: a file at new_path is replaced in one step,
 * so a process that opens new_path finds the old file or the new one, and
 * never neither. A symlink at new_path is replaced itself, never followed.
 * A directory replaces only an empty directory, with -ENOTEMPTY for one
 * that is not and -ENOTDIR for anything else, and anything else replaces
 * only what is no directory, with -EISDIR for one. Both paths must be on
 * one mount, or it gives -EXDEV. The rename is durable only once
 * lc_kernel_sync_file has flushed the directory that holds new_path, and
 * the one that held old_path where they differ. The RENAME_* flags above
 * change what it does; one that the filesystem does not take gives
 * -EINVAL.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_renameat2(int32_t old_dirfd, const char *old_path,
                                                         int32_t new_dirfd, const char *new_path,
                                                         uint32_t flags) {
    return lc_syscall5(SYS_renameat2, old_dirfd, (int64_t)old_path, new_dirfd, (int64_t)new_path, flags);
}

/* --- Files, paths and descriptors --- */

/*
 * The other flags of the *at calls. AT_SYMLINK_FOLLOW has linkat follow a
 * symlink at the end of old_path. AT_NO_AUTOMOUNT keeps statx and open_tree
 * from mounting what an automount point at the end of path would.
 * AT_EMPTY_PATH, with path "", makes the call act on the file dirfd is open
 * on, which may be an O_PATH one: execveat runs it, statx and utimensat
 * read and set its status. AT_STATX_SYNC_TYPE masks statx's choice of how
 * to keep in step with a network filesystem's server: as stat does
 * (AT_STATX_SYNC_AS_STAT, 0), asking it first (AT_STATX_FORCE_SYNC), or
 * not at all (AT_STATX_DONT_SYNC). AT_RECURSIVE has open_tree and
 * mount_setattr take the whole tree of mounts at path.
 */
#define AT_SYMLINK_FOLLOW      0x400
#define AT_NO_AUTOMOUNT        0x800
#define AT_EMPTY_PATH          0x1000
#define AT_STATX_SYNC_TYPE     0x6000
#define AT_STATX_SYNC_AS_STAT  0x0000
#define AT_STATX_FORCE_SYNC    0x2000
#define AT_STATX_DONT_SYNC     0x4000
#define AT_RECURSIVE           0x8000

/*
 * fcntl's commands that take an integer, or nothing, as lc_kernel_fcntl
 * passes them. F_DUPFD and F_DUPFD_CLOEXEC make a copy of the fd at the
 * lowest free number from the argument up, the second with FD_CLOEXEC.
 * F_GETFD and F_SETFD read and set the fd's flags, FD_CLOEXEC. F_GETFL and
 * F_SETFL read the open's flags, which the copies of an fd share, and set
 * O_APPEND, O_NONBLOCK, O_DIRECT and O_NOATIME of them, leaving the rest.
 * F_GETPIPE_SZ and F_SETPIPE_SZ read and set a pipe's capacity in bytes,
 * which F_SETPIPE_SZ rounds up to a power of two pages, and gives back.
 * F_ADD_SEALS adds the F_SEAL_* bits of the argument to a memfd's seals,
 * and F_GET_SEALS reads them.
 */
#define F_DUPFD          0
#define F_GETFD          1
#define F_SETFD          2
#define F_GETFL          3
#define F_SETFL          4
#define F_DUPFD_CLOEXEC  1030
#define F_SETPIPE_SZ     1031
#define F_GETPIPE_SZ     1032
#define F_ADD_SEALS      1033
#define F_GET_SEALS      1034

/* F_GETFD's and F_SETFD's flag: the fd is closed at an exec */
#define FD_CLOEXEC  1

/*
 * fcntl's commands for record locks, locks of a range of bytes, each of
 * which takes an lc_flock through lc_kernel_fcntl_pointer. F_SETLK takes a
 * lock, or drops one with F_UNLCK, and gives -EAGAIN where another holds a
 * lock in the way; F_SETLKW waits for it instead, and a signal ends the
 * wait with -EINTR. F_GETLK writes the first lock in the way of the one
 * described into the lc_flock, or only sets its type to F_UNLCK where none
 * is. The F_OFD_ forms take locks that belong to the open file, as flock's
 * do: two opens of one file conflict, in one process too, and the lock goes
 * with the last fd of its open. The others belong to the process: its own
 * locks never conflict with each other, and any close of a fd of the file
 * by the process drops them all. The two kinds conflict with each other,
 * and not with flock's locks.
 */
#define F_GETLK       5
#define F_SETLK       6
#define F_SETLKW      7
#define F_OFD_GETLK   36
#define F_OFD_SETLK   37
#define F_OFD_SETLKW  38

/* An lc_flock's type: a read lock, which others' read locks may share; a
 * write lock, which no other lock may overlap; or no lock */
#define F_RDLCK  0
#define F_WRLCK  1
#define F_UNLCK  2

/*
 * A memfd's seals, which F_ADD_SEALS adds and F_GET_SEALS reads, and which
 * stay for the file's life. F_SEAL_SEAL forbids more seals. F_SEAL_SHRINK
 * and F_SEAL_GROW forbid a change of size. F_SEAL_WRITE forbids every
 * write, with -EPERM, and an mmap that could write; adding it while a
 * shared mapping can write the file gives -EBUSY. F_SEAL_FUTURE_WRITE
 * (Linux 5.1) forbids writes but through shared mappings made before it.
 * F_SEAL_EXEC (6.3) forbids a change of the execute bits. A seal added
 * where it is forbidden gives -EPERM.
 */
#define F_SEAL_SEAL          0x0001
#define F_SEAL_SHRINK        0x0002
#define F_SEAL_GROW          0x0004
#define F_SEAL_WRITE         0x0008
#define F_SEAL_FUTURE_WRITE  0x0010
#define F_SEAL_EXEC          0x0020

/*
 * A record lock, the kernel's struct flock: 32 bytes on both arches. type
 * is F_RDLCK, F_WRLCK or F_UNLCK. The lock covers length bytes from start,
 * counted from whence, which is SEEK_SET, SEEK_CUR or SEEK_END, and a
 * length of 0 runs to the end of the file, however far it grows. F_GETLK
 * and F_OFD_GETLK set pid to the process that holds the lock in the way, or
 * to -1 for one of F_OFD_SETLK; the F_OFD_ commands take only pid 0.
 */
typedef struct {
    int16_t type;
    int16_t whence;
    int64_t start;
    int64_t length;
    int32_t pid;
} lc_flock;

/* flock's operations: take a shared lock, take an exclusive one, or drop
 * the lock; LOCK_NB, or'd into either of the first two, gives -EWOULDBLOCK
 * (-EAGAIN) at once where the lock has to wait */
#define LOCK_SH  1
#define LOCK_EX  2
#define LOCK_NB  4
#define LOCK_UN  8

/*
 * memfd_create's flags. MFD_CLOEXEC sets FD_CLOEXEC on the fd. Without
 * MFD_ALLOW_SEALING, the file starts with F_SEAL_SEAL, so it takes no seal.
 * MFD_HUGETLB keeps the file in huge pages. MFD_NOEXEC_SEAL makes the file
 * not executable, its mode 0666, with F_SEAL_EXEC and without F_SEAL_SEAL,
 * and MFD_EXEC makes it executable, mode 0777, whatever the sysctl
 * vm.memfd_noexec says. The last two came in Linux 6.3: an older kernel
 * gives -EINVAL for either.
 */
#define MFD_CLOEXEC        0x0001U
#define MFD_ALLOW_SEALING  0x0002U
#define MFD_HUGETLB        0x0004U
#define MFD_NOEXEC_SEAL    0x0008U
#define MFD_EXEC           0x0010U

/* utimensat's stand-ins for a time, in the place of its nanoseconds: set
 * the time to now, or leave it as it is (the kernel's include/linux/stat.h) */
#define UTIME_NOW   ((1L << 30) - 1)
#define UTIME_OMIT  ((1L << 30) - 2)

/*
 * lc_statfs's flags: how the filesystem at the path is mounted (the
 * kernel's include/linux/statfs.h). ST_VALID is set by every kernel lightc
 * runs on. ST_RDONLY, ST_NOSUID, ST_NODEV, ST_NOEXEC, ST_SYNCHRONOUS,
 * ST_MANDLOCK, ST_NOATIME and ST_NODIRATIME have the values of the MS_
 * flags of mount for the same; ST_RELATIME and ST_NOSYMFOLLOW do not. A
 * mount has ST_RELATIME unless it was made with MS_NOATIME or
 * MS_STRICTATIME.
 */
#define ST_RDONLY       0x0001
#define ST_NOSUID       0x0002
#define ST_NODEV        0x0004
#define ST_NOEXEC       0x0008
#define ST_SYNCHRONOUS  0x0010
#define ST_VALID        0x0020
#define ST_MANDLOCK     0x0040
#define ST_NOATIME      0x0400
#define ST_NODIRATIME   0x0800
#define ST_RELATIME     0x1000
#define ST_NOSYMFOLLOW  0x2000

/* mount's flags for access times, which statfs gives back as ST_NOATIME,
 * ST_NODIRATIME and ST_RELATIME: none; none for directories; only when the
 * file changed since, or a day has passed, which a mount gets when it
 * names none of MS_NOATIME and MS_STRICTATIME; and every one */
#define MS_NOATIME      1024
#define MS_NODIRATIME   2048
#define MS_RELATIME     (1 << 21)
#define MS_STRICTATIME  (1 << 24)

/* lc_statfs's type for the two cgroup filesystems: a hierarchy of cgroup
 * v1, and cgroup v2 (<linux/magic.h>) */
#define CGROUP_SUPER_MAGIC   0x27e0eb
#define CGROUP2_SUPER_MAGIC  0x63677270

/*
 * A filesystem's statistics, the kernel's struct statfs as statfs and
 * fstatfs fill it: 120 bytes on both arches. type is the filesystem's
 * magic number, such as CGROUP2_SUPER_MAGIC. block_size is the size of I/O
 * it prefers, and fragment_size the unit that blocks, blocks_free and
 * blocks_available count in, the last only what a process without
 * privilege may take. files and files_free count inodes. fsid tells
 * filesystems apart, or is 0. name_max is the longest name, in bytes, a
 * directory of it takes. flags holds its ST_* bits. A count that the
 * filesystem does not keep is 0.
 */
typedef struct {
    uint64_t type;
    uint64_t block_size;
    uint64_t blocks;
    uint64_t blocks_free;
    uint64_t blocks_available;
    uint64_t files;
    uint64_t files_free;
    int32_t  fsid[2];
    uint64_t name_max;
    uint64_t fragment_size;
    uint64_t flags;
    uint64_t spare[4];
} lc_statfs;

/* Change the permission bits of the file that fd is open on to mode, as
 * fchmod does. Only the file's owner, or a process with CAP_FOWNER, may
 * (-EPERM), and a memfd with F_SEAL_EXEC keeps its execute bits (-EPERM).
 * fd must be open to read or write: one opened with O_PATH gives -EBADF. */
[[nodiscard]] static inline lc_sysret lc_kernel_fchmod(int32_t fd, int32_t mode) {
    return lc_syscall2(SYS_fchmod, fd, mode);
}

/* Make the directory that fd is open on the current directory, as fchdir
 * does. fd may be opened with O_PATH, and needs search permission. Any
 * other file gives -ENOTDIR. The threads that lc_thread_create starts share
 * the current directory, so it changes theirs too. */
[[nodiscard]] static inline lc_sysret lc_kernel_fchdir(int32_t fd) {
    return lc_syscall1(SYS_fchdir, fd);
}

/*
 * Make the directory at path the process's root, as chroot does. The root
 * is where "/" and every absolute path resolve from, and what ".." does
 * not leave. It needs CAP_SYS_CHROOT in the caller's user namespace, so the
 * first process of a new user namespace may, and others get -EPERM. The
 * current directory stays where it was, outside the new root too, so a
 * container's setup makes three calls: lc_kernel_fchdir to the new root,
 * lc_kernel_chroot("."), then lc_kernel_chdir("/"). The threads that
 * lc_thread_create starts share the root, so it changes theirs too.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_chroot(const char *path) {
    return lc_syscall1(SYS_chroot, (int64_t)path);
}

/*
 * Give the file at old_path, relative to old_dirfd, a second name, new_path,
 * relative to new_dirfd, as linkat does. A symlink at the end of old_path
 * gets the name itself, unless flags has AT_SYMLINK_FOLLOW, which links its
 * target. A file opened with O_TMPFILE, whose fd is N, gets its first name
 * from old_path "/proc/self/fd/N" with AT_SYMLINK_FOLLOW. AT_EMPTY_PATH,
 * with old_path "", links the file old_dirfd is open on; before Linux 6.10
 * only with CAP_DAC_READ_SEARCH, and from 6.10 also where the caller's
 * credentials opened old_dirfd, or it gives -ENOENT. new_path must not
 * exist (-EEXIST), and both paths must be on one mount (-EXDEV).
 */
[[nodiscard]] static inline lc_sysret lc_kernel_linkat(int32_t old_dirfd, const char *old_path,
                                                      int32_t new_dirfd, const char *new_path,
                                                      int32_t flags) {
    return lc_syscall5(SYS_linkat, old_dirfd, (int64_t)old_path, new_dirfd, (int64_t)new_path, flags);
}

/*
 * Set the access and modification times of the file at path, relative to
 * dirfd, as utimensat does. times[0] is the access time and times[1] the
 * modification time, in seconds and nanoseconds from the Unix epoch, as
 * lc_timespec, the kernel's struct __kernel_timespec, holds them. A time
 * whose nanoseconds are UTIME_NOW is set to now, and one whose nanoseconds
 * are UTIME_OMIT is left as it is. times NULL sets both to now. path NULL,
 * or "" with AT_EMPTY_PATH in flags, sets those of the file dirfd is open
 * on, and AT_SYMLINK_NOFOLLOW sets a symlink's own. A time other than now
 * needs the file's owner (-EPERM); now needs write permission or the owner.
 * Nanoseconds that are none of these and not below 1000000000 give -EINVAL.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_utimensat(int32_t dirfd, const char *path,
                                                         const lc_timespec times[2], int32_t flags) {
    return lc_syscall4(SYS_utimensat, dirfd, (int64_t)path, (int64_t)times, flags);
}

/*
 * Set the mask of the permission bits that a new file's mode does without
 * to mask & 0777, as umask does, and return the mask it had. It cannot
 * fail. An open with O_CREAT, mkdirat, mknodat and the like take its bits
 * out of the mode they are given, but in a directory with a default ACL,
 * which takes its place. The threads that lc_thread_create starts
 * share the mask, so it changes theirs too.
 */
static inline lc_sysret lc_kernel_umask(int32_t mask) {
    return lc_syscall1(SYS_umask, mask);
}

/*
 * Take or drop a lock of the whole file that fd is open on, as flock does.
 * operation is LOCK_SH, LOCK_EX or LOCK_UN, with LOCK_NB or'd into either
 * of the first two to fail at once rather than wait. A lock belongs to the
 * open file, not to the fd or the process: the copies of the fd that dup or
 * fork make hold it too, a second open of the file conflicts with it, in
 * one process too, and it goes with the last fd of its open. LOCK_SH over
 * an exclusive lock of the open, or LOCK_EX over a shared one, converts it,
 * not in one step. A wait gives -EINTR when a signal ends it, and without
 * LOCK_NB it waits for as long as the lock in the way is held.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_flock(int32_t fd, int32_t operation) {
    return lc_syscall2(SYS_flock, fd, operation);
}

/*
 * Run fcntl's command on fd with an integer argument, or none, as fcntl
 * does. These are the commands F_DUPFD to F_GET_SEALS above, for which the
 * kernel reads the argument as its unsigned long, the integer itself, or
 * reads none. Returns the new fd for F_DUPFD and F_DUPFD_CLOEXEC, the flags
 * for F_GETFD and F_GETFL, the capacity for F_GETPIPE_SZ and F_SETPIPE_SZ,
 * the seals for F_GET_SEALS, and 0 for the others. A command fd's file does
 * not take, such as F_GET_SEALS on a file that is no memfd, gives -EINVAL.
 * lc_kernel_fcntl_pointer passes a pointer instead.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_fcntl(int32_t fd, int32_t command,
                                                     uint64_t argument) {
    return lc_syscall3(SYS_fcntl, fd, command, (int64_t)argument);
}

/* Run fcntl's command on fd with a pointer argument, as fcntl does. These
 * are the record locks' F_GETLK, F_SETLK and F_SETLKW and their F_OFD_
 * forms, each of which takes an lc_flock. The same system call as
 * lc_kernel_fcntl, but the argument is the pointer's address. */
[[nodiscard]] static inline lc_sysret lc_kernel_fcntl_pointer(int32_t fd, int32_t command,
                                                             void *argument) {
    return lc_syscall3(SYS_fcntl, fd, command, (int64_t)argument);
}

/* Fill *info with the statistics of the filesystem that holds path, as
 * statfs does, following a symlink at the end of path. */
[[nodiscard]] static inline lc_sysret lc_kernel_statfs(const char *path, lc_statfs *info) {
    return lc_syscall2(SYS_statfs, (int64_t)path, (int64_t)info);
}

/* Fill *info with the statistics of the filesystem that holds the file fd
 * is open on, as fstatfs does. fd may be opened with O_PATH, or be a tree of
 * mounts that open_tree made. */
[[nodiscard]] static inline lc_sysret lc_kernel_fstatfs(int32_t fd, lc_statfs *info) {
    return lc_syscall2(SYS_fstatfs, fd, (int64_t)info);
}

/*
 * Create a file in memory, as memfd_create does, and return an fd open on
 * it to read and write. The file is empty, and lives until its last fd and
 * mapping are gone. name, at most 249 bytes, only shows in the fd's link
 * in /proc/self/fd, as "memfd:name": two files of one name are two files.
 * flags are MFD_*. With neither MFD_EXEC nor MFD_NOEXEC_SEAL, a kernel from
 * 6.3 on makes the file as the sysctl vm.memfd_noexec says: executable at
 * 0, the default, and as with MFD_NOEXEC_SEAL at 1 and 2; at 2, MFD_EXEC
 * gives -EACCES. A copy of a program for lc_kernel_execveat takes MFD_EXEC,
 * and on -EINVAL, from a kernel before 6.3, is made again without it.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_memfd_create(const char *name, uint32_t flags) {
    return lc_syscall2(SYS_memfd_create, (int64_t)name, flags);
}

/*
 * Replace the process image with the program at path, relative to dirfd,
 * as execveat does. Returns only on an error. argv and envp are as
 * lc_kernel_execute takes them. With AT_EMPTY_PATH and path "", it runs
 * the file dirfd is open on, such as a memfd that a copy of a program was
 * written into and sealed, so that nothing can change it. With
 * AT_SYMLINK_NOFOLLOW a symlink at the end of path gives -ELOOP. A program
 * the kernel hands to an interpreter, a script or, through binfmt_misc, a
 * binary of another arch for qemu-user, gives -ENOENT when it is named by
 * an fd with FD_CLOEXEC, as the interpreter could not open it after the
 * exec: such an fd must stay open across the exec.
 */
static inline lc_sysret lc_kernel_execveat(int32_t dirfd, const char *path, char *const argv[],
                                           char *const envp[], int32_t flags) {
    return lc_syscall5(SYS_execveat, dirfd, (int64_t)path, (int64_t)argv, (int64_t)envp, flags);
}

/* --- Extended attributes --- */

/*
 * An extended attribute is a name and a value of bytes that a file holds
 * beside its contents. The name starts with its namespace: "user." for any
 * process, on regular files and directories only; "trusted." for one with
 * CAP_SYS_ADMIN; "security." for the security modules and a file's
 * capabilities; "system." for its ACLs. A name of no namespace, or of one
 * the filesystem does not keep, as tmpfs kept no "user." before Linux 6.6,
 * gives -EOPNOTSUPP. The calls below are the fd forms: fd may be open to
 * read, write or both, as the permission is the file's, but one opened
 * with O_PATH gives -EBADF. Setting or removing a "user." attribute needs
 * write permission on the file (-EACCES), and -EPERM on anything but a
 * regular file or directory, or on a sticky directory of another's;
 * reading one needs read permission, and gives -ENODATA on anything but a
 * regular file or directory.
 */

/* fsetxattr's flags: XATTR_CREATE makes the attribute, and gives -EEXIST
 * where the file has it already; XATTR_REPLACE replaces its value, and
 * gives -ENODATA where the file has none. With neither, the call does
 * whichever is needed. */
#define XATTR_CREATE   0x1
#define XATTR_REPLACE  0x2

/*
 * The kernel's limits (<linux/limits.h>). A name is at most XATTR_NAME_MAX
 * bytes, its namespace's included and its NUL not; a longer one, or "",
 * gives -ERANGE. A value is at most XATTR_SIZE_MAX bytes, and a list of a
 * file's names at most XATTR_LIST_MAX, so a buffer of that size reads any.
 * A filesystem may hold less: ext4 keeps a file's attributes in its inode
 * and one block, and gives -ENOSPC past that.
 */
#define XATTR_NAME_MAX  255
#define XATTR_SIZE_MAX  65536
#define XATTR_LIST_MAX  65536

/*
 * Set the extended attribute name of the file fd is open on to the size
 * bytes at value, as fsetxattr does. flags is 0, XATTR_CREATE or
 * XATTR_REPLACE; any other bit gives -EINVAL. A size of 0 sets an empty
 * value, and value may then be NULL. A size above XATTR_SIZE_MAX gives
 * -E2BIG, before the kernel reads value.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_fsetxattr(int32_t fd, const char *name,
                                                         const void *value, size_t size,
                                                         int32_t flags) {
    return lc_syscall5(SYS_fsetxattr, fd, (int64_t)name, (int64_t)value, (int64_t)size, flags);
}

/*
 * Read the value of the extended attribute name of the file fd is open on
 * into the size bytes at value, as fgetxattr does, and return its length.
 * With size 0 it reads nothing, value may be NULL, and it returns the
 * length the value has: the size of the buffer to read it with. A buffer
 * too small for the value gives -ERANGE, and a name the file has not
 * -ENODATA. The value can change between the two calls, so a caller that
 * sizes its buffer so tries again on -ERANGE, or reads with a buffer of
 * XATTR_SIZE_MAX, which takes any value. A value is bytes, with no NUL
 * added.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_fgetxattr(int32_t fd, const char *name,
                                                         void *value, size_t size) {
    return lc_syscall4(SYS_fgetxattr, fd, (int64_t)name, (int64_t)value, (int64_t)size);
}

/*
 * Write the names of the extended attributes of the file fd is open on
 * into the size bytes at list, as flistxattr does, and return the list's
 * length. The names follow each other, each with its NUL, in no set order,
 * and only those the caller may see: "trusted." ones need CAP_SYS_ADMIN.
 * With size 0 it writes nothing, list may be NULL, and it returns the
 * length the list has: the size of the buffer to read it with. A buffer
 * too small gives -ERANGE, so a caller that sizes its buffer so tries again
 * then, or reads with a buffer of XATTR_LIST_MAX. A file with no
 * attributes, or on a filesystem that keeps none, gives 0.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_flistxattr(int32_t fd, char *list, size_t size) {
    return lc_syscall3(SYS_flistxattr, fd, (int64_t)list, (int64_t)size);
}

/* Remove the extended attribute name from the file fd is open on, as
 * fremovexattr does. A name the file has not gives -ENODATA. */
[[nodiscard]] static inline lc_sysret lc_kernel_fremovexattr(int32_t fd, const char *name) {
    return lc_syscall2(SYS_fremovexattr, fd, (int64_t)name);
}

/* --- Opening a path with openat2 --- */

/*
 * openat2's resolve flags, which say how the path is looked up
 * (<linux/openat2.h>). RESOLVE_NO_XDEV fails with -EXDEV where the lookup
 * would cross a mount point, a bind mount's too. RESOLVE_NO_MAGICLINKS
 * fails with -ELOOP at a magic link, such as /proc/self/exe or
 * /proc/self/fd/N, which leads to a file whatever its path.
 * RESOLVE_NO_SYMLINKS fails with -ELOOP at any symlink, as O_NOFOLLOW at
 * every component would. RESOLVE_BENEATH fails with -EXDEV where the
 * lookup would leave dirfd: an absolute path, an absolute symlink or a
 * ".." above it. RESOLVE_IN_ROOT looks the path up as if dirfd were the
 * root of the process: "/", an absolute symlink and a ".." at the top lead
 * to dirfd, never above it. RESOLVE_CACHED (Linux 5.12) fails with -EAGAIN
 * unless the kernel's caches alone can look the path up. With
 * RESOLVE_BENEATH or RESOLVE_IN_ROOT, a lookup that meets a ".." while a
 * rename or a mount is made anywhere on the machine fails with -EAGAIN, as
 * the kernel cannot then be sure that the ".." stayed below dirfd: the
 * caller tries again.
 */
#define RESOLVE_NO_XDEV        0x01
#define RESOLVE_NO_MAGICLINKS  0x02
#define RESOLVE_NO_SYMLINKS    0x04
#define RESOLVE_BENEATH        0x08
#define RESOLVE_IN_ROOT        0x10
#define RESOLVE_CACHED         0x20

/*
 * The kernel's struct open_how, 24 bytes on both arches: how openat2
 * opens. flags are the open flags, O_* as openat takes them, but openat2
 * refuses a flag it does not know with -EINVAL, where openat ignores it.
 * mode is the permission bits of a file that O_CREAT or O_TMPFILE makes,
 * and must be 0 otherwise, or -EINVAL. resolve holds RESOLVE_* flags. A
 * later kernel may add fields after these three: openat2 takes the
 * struct's size, and a struct larger than the kernel's only when its
 * bytes past the kernel's fields are 0, or it gives -E2BIG.
 */
typedef struct {
    uint64_t flags;
    uint64_t mode;
    uint64_t resolve;
} lc_open_how;

_Static_assert(sizeof(lc_open_how) == 24, "lc_open_how must be 24 bytes");

/*
 * Open path, relative to dirfd, as openat2 does: with how->flags and
 * how->mode, as openat takes them, and looked up as how->resolve says.
 * Returns the fd. size is the size of *how: sizeof(lc_open_how), 24, which
 * every kernel with openat2 takes; one below 24 gives -EINVAL. openat2 is
 * from Linux 5.6, and a seccomp filter can take it away, with -ENOSYS or
 * -EPERM: lc_probe_kernel(LC_KFEAT_OPENAT2) tells. lc_openat_in, in
 * <lightc/io.h>, opens a path confined to a root with it.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_openat2(int32_t dirfd, const char *path,
                                                       const lc_open_how *how, size_t size) {
    return lc_syscall4(SYS_openat2, dirfd, (int64_t)path, (int64_t)how, (int64_t)size);
}

/* --- Namespaces / Containers --- */

/* clone flags for namespaces */
#define CLONE_NEWNS     0x00020000
#define CLONE_NEWUTS    0x04000000
#define CLONE_NEWIPC    0x08000000
#define CLONE_NEWUSER   0x10000000
#define CLONE_NEWPID    0x20000000
#define CLONE_NEWNET    0x40000000

/*
 * The cgroup and time namespaces. CLONE_NEWCGROUP (Linux 4.6) makes a
 * cgroup namespace whose root is the caller's cgroup, so that
 * /proc/self/cgroup then shows that cgroup as "/". lc_kernel_clone and
 * lc_kernel_unshare take it, and lc_kernel_setns takes it to join a cgroup
 * namespace.
 *
 * CLONE_NEWTIME (Linux 5.6, with CONFIG_TIME_NS: -EINVAL without) makes a
 * time namespace, which adds an offset to CLOCK_MONOTONIC and
 * CLOCK_BOOTTIME. Its bit is in the low byte, which clone(2) reads as the
 * exit signal, so lc_kernel_clone must not be given it, as there it makes
 * no namespace and changes the signal: lc_kernel_unshare and
 * lc_kernel_setns take it. lc_kernel_unshare(CLONE_NEWTIME) leaves the
 * caller in its time namespace and puts the children it makes after it in
 * the new one: /proc/self/ns/time_for_children shows that one, and
 * /proc/self/ns/time the caller's. Until the first of them starts, a line
 * such as "monotonic 3600 0" (seconds, nanoseconds) written to
 * /proc/self/timens_offsets sets an offset, which needs CAP_SYS_TIME in
 * the caller's user namespace; after that the write gives -EACCES.
 * lc_kernel_setns with an fd of a time namespace moves the caller itself
 * in, and its later children, and takes a process of one thread only
 * (-EUSERS).
 *
 * Each needs CAP_SYS_ADMIN in the caller's user namespace, as the other
 * CLONE_NEW* flags but CLONE_NEWUSER do, so a process in a user namespace
 * of its own may make both.
 */
#define CLONE_NEWCGROUP  0x02000000
#define CLONE_NEWTIME    0x00000080

/* Move the caller into new namespaces, as `flags` names. */
static inline lc_sysret lc_kernel_unshare(int32_t flags) {
    return lc_syscall1(SYS_unshare, flags);
}

/* Join the namespace that `fd` refers to. */
static inline lc_sysret lc_kernel_setns(int32_t fd, int32_t nstype) {
    return lc_syscall2(SYS_setns, fd, nstype);
}

/*
 * Set the host name of the UTS namespace.
 *
 * It takes `len` bytes of `name`, which need no NUL, and at most 64: a
 * longer name gives -EINVAL. It needs CAP_SYS_ADMIN in the user namespace
 * that owns the UTS namespace, so a process in new user and UTS namespaces
 * can name its own.
 */
static inline lc_sysret lc_kernel_sethostname(const char *name, size_t len) {
    return lc_syscall2(SYS_sethostname, (int64_t)name, (int64_t)len);
}

/* Operate on the process, as prctl(2) does with `option`. */
static inline lc_sysret lc_kernel_prctl(int32_t option, uint64_t arg2, uint64_t arg3,
                                         uint64_t arg4, uint64_t arg5) {
    return lc_syscall5(SYS_prctl, option, (int64_t)arg2, (int64_t)arg3,
                       (int64_t)arg4, (int64_t)arg5);
}

/* Operate on the process's seccomp state, as seccomp(2) does with `op`. */
static inline lc_sysret lc_kernel_seccomp(uint32_t op, uint32_t flags, void *args) {
    return lc_syscall3(SYS_seccomp, op, flags, (int64_t)args);
}

/* --- The mount API: open_tree, move_mount and mount_setattr ---
 *
 * open_tree copies a mount into a tree attached nowhere, mount_setattr
 * changes the attributes of a mount, and move_mount attaches a tree, or
 * moves a mount. Together they make what mount(2) cannot: an idmapped
 * mount, whose files show the ids of a user namespace, and attributes
 * that change on a whole tree of mounts at once.
 *
 * open_tree and move_mount came in Linux 5.2, and mount_setattr in 5.12,
 * above lightc's 5.10. A kernel without them answers -ENOSYS, as does a
 * seccomp filter that takes them away, and each wrapper returns that as
 * it is, with nothing done. So a program asks lc_probe_kernel of
 * <lightc/probe.h> first: LC_KFEAT_MOUNT_API for open_tree and move_mount,
 * LC_KFEAT_MOUNT_SETATTR for mount_setattr, which 5.10 and 5.11 lack while
 * they have the rest. Where a feature is absent, it falls back to
 * lc_kernel_mount: MS_BIND, with MS_REC for a whole tree, in place of
 * open_tree's copy and move_mount, and MS_REMOUNT | MS_BIND with the MS_
 * flags of the attributes in place of mount_setattr on one mount. An
 * idmapped mount has no such fallback. A filter installed after the probe
 * can still take a call away, so -ENOSYS from a call means the same.
 *
 * open_tree with OPEN_TREE_CLONE, move_mount and mount_setattr need
 * CAP_SYS_ADMIN in the user namespace that owns the caller's mount
 * namespace, as mount(2) does, so the first process of new user and mount
 * namespaces may make them.
 */

/*
 * open_tree's own flags. OPEN_TREE_CLONE makes a copy of the mount at the
 * path, attached nowhere, as a bind mount would be before it is placed;
 * with AT_RECURSIVE it copies the mounts below that one too, as MS_BIND |
 * MS_REC does. OPEN_TREE_CLOEXEC sets FD_CLOEXEC on the fd.
 */
#define OPEN_TREE_CLONE    1
#define OPEN_TREE_CLOEXEC  O_CLOEXEC

/*
 * move_mount's flags, which say how each path is looked up: F_ for the
 * mount moved, from_path, and T_ for where it goes, to_path. *_EMPTY_PATH
 * takes the fd itself when the path is "", as the fd of a tree that
 * open_tree copied. *_SYMLINKS follows a symlink at the end of the path,
 * which is otherwise not followed, and *_AUTOMOUNTS mounts what an
 * automount point at the end of it would. Linux 5.15's
 * MOVE_MOUNT_SET_GROUP (0x100) and 6.5's MOVE_MOUNT_BENEATH (0x200) are
 * not named here; an older kernel gives -EINVAL for either.
 */
#define MOVE_MOUNT_F_SYMLINKS    0x00000001
#define MOVE_MOUNT_F_AUTOMOUNTS  0x00000002
#define MOVE_MOUNT_F_EMPTY_PATH  0x00000004
#define MOVE_MOUNT_T_SYMLINKS    0x00000010
#define MOVE_MOUNT_T_AUTOMOUNTS  0x00000020
#define MOVE_MOUNT_T_EMPTY_PATH  0x00000040

/*
 * The attributes of a mount, for lc_mount_attr's set and clear. RDONLY,
 * NOSUID, NODEV, NOEXEC and NODIRATIME are those of the MS_ flags of
 * mount(2). NOSYMFOLLOW (Linux 5.14: -EINVAL before) has no symlink on the
 * mount followed. How access times are kept is one of three values in the
 * bits of MOUNT_ATTR__ATIME, not three flags: MOUNT_ATTR_RELATIME (0),
 * MOUNT_ATTR_NOATIME or MOUNT_ATTR_STRICTATIME. To change it, clear has
 * all of MOUNT_ATTR__ATIME and set the new value; a clear with some of
 * those bits only, or a set with any and a clear with none, gives
 * -EINVAL. MOUNT_ATTR_IDMAP makes the mount idmapped, with the user
 * namespace of lc_mount_attr's userns_fd.
 */
#define MOUNT_ATTR_RDONLY       0x00000001
#define MOUNT_ATTR_NOSUID       0x00000002
#define MOUNT_ATTR_NODEV        0x00000004
#define MOUNT_ATTR_NOEXEC       0x00000008
#define MOUNT_ATTR__ATIME       0x00000070
#define MOUNT_ATTR_RELATIME     0x00000000
#define MOUNT_ATTR_NOATIME      0x00000010
#define MOUNT_ATTR_STRICTATIME  0x00000020
#define MOUNT_ATTR_NODIRATIME   0x00000080
#define MOUNT_ATTR_IDMAP        0x00100000
#define MOUNT_ATTR_NOSYMFOLLOW  0x00200000

/* The size of the first struct mount_attr, Linux 5.12's, and lc_mount_attr's. */
#define MOUNT_ATTR_SIZE_VER0    32

/*
 * What lc_kernel_mount_setattr changes: the kernel's struct mount_attr, 32
 * bytes on both arches.
 *
 * set and clear are MOUNT_ATTR_* bits: those in set are set, those in
 * clear cleared, and the others left as they are; a bit the kernel does
 * not know gives -EINVAL. propagation is 0 to leave the mount's
 * propagation as it is, or one of MS_PRIVATE, MS_SLAVE, MS_SHARED
 * (1 << 20) and MS_UNBINDABLE (1 << 17); anything else gives -EINVAL.
 *
 * userns_fd is read only with MOUNT_ATTR_IDMAP in set: an fd of a user
 * namespace, as opening /proc/PID/ns/user gives one, which the caller may
 * close after the call. Through an idmapped mount, a file whose owner is
 * id N, as the user namespace that owns the filesystem numbers ids, shows
 * as owner the id that N of userns_fd's namespace is outside it: so the
 * files of uid 0 on a disk of the host, idmapped with a container's user
 * namespace, are the container's root's. Where that namespace has no id
 * N, the file shows the overflow id, 65534 by default, and a capability
 * gives no access past the file's mode. A file made through the mount is
 * owned by the id its maker has in that namespace, taken as an id of the
 * filesystem's; where either namespace has no such id, the call fails
 * with -EOVERFLOW. Groups map the same way. The kernel idmaps a mount only
 * when:
 *
 *   - it is a copy that open_tree made with OPEN_TREE_CLONE and that is
 *     attached nowhere yet (-EINVAL), and is not idmapped already (-EPERM);
 *   - its filesystem takes idmapped mounts (-EINVAL), as tmpfs does from
 *     Linux 6.3, and ext4 and xfs from 5.12;
 *   - the caller has CAP_SYS_ADMIN in the user namespace that owns the
 *     filesystem, and in userns_fd's (-EPERM): so a process in a user
 *     namespace of its own can idmap a filesystem it mounted there with a
 *     user namespace it made from there;
 *   - userns_fd's namespace is not the one that owns the filesystem
 *     (-EINVAL), nor the first one, the host's (-EPERM);
 *   - userns_fd is an open fd, not one opened with O_PATH (-EBADF for
 *     either), of a user namespace (-EINVAL), and at most INT32_MAX
 *     (-EINVAL).
 *
 * MOUNT_ATTR_IDMAP in clear gives -EINVAL: an idmapped mount stays so.
 *
 * The struct is versioned by its size, which lc_kernel_mount_setattr takes
 * beside it: a caller passes sizeof(lc_mount_attr). A kernel reads that
 * many bytes, at least MOUNT_ATTR_SIZE_VER0 (-EINVAL below) and at most a
 * page (-E2BIG above). One whose own struct is larger, a newer one, takes
 * the fields past the size as 0. One whose struct is smaller, an older
 * one, takes the size only when every byte past its own struct is 0, and
 * gives -E2BIG otherwise. So a later lightc that adds a field works on an
 * older kernel while that field is 0. Every kernel so far has the struct
 * of MOUNT_ATTR_SIZE_VER0.
 */
typedef struct {
    uint64_t set;
    uint64_t clear;
    uint64_t propagation;
    uint64_t userns_fd;
} lc_mount_attr;

/*
 * Open the mount at path, relative to dirfd, as open_tree does: return an
 * fd of it, opened as with O_PATH.
 *
 * Without OPEN_TREE_CLONE the fd is of the mount where it is, which needs
 * no privilege. With OPEN_TREE_CLONE it is of a copy of that mount,
 * attached nowhere, as a bind mount makes, which needs CAP_SYS_ADMIN
 * (-EPERM): lc_kernel_mount_setattr changes the copy, and
 * lc_kernel_move_mount attaches it. A copy is unmounted when its last fd
 * is closed, unless it was attached. AT_RECURSIVE copies the mounts below
 * the one at path too, and without OPEN_TREE_CLONE gives -EINVAL. A copy
 * without it of a mount that has locked mounts on it, as the mounts that a
 * mount namespace made in a new user namespace copied from its parent
 * are, gives -EINVAL: lc_kernel_umount says why they are locked. flags
 * are those and OPEN_TREE_CLOEXEC, AT_EMPTY_PATH, AT_NO_AUTOMOUNT and
 * AT_SYMLINK_NOFOLLOW; any other bit gives -EINVAL. Linux 5.2: before,
 * and under a filter that takes it away, -ENOSYS.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_open_tree(int32_t dirfd, const char *path, uint32_t flags) {
    return lc_syscall3(SYS_open_tree, dirfd, (int64_t)path, flags);
}

/*
 * Move the mount at from_path, relative to from_dirfd, onto to_path,
 * relative to to_dirfd, as move_mount does.
 *
 * The mount is a tree that lc_kernel_open_tree copied, which it attaches
 * there, to stay when the tree's fd is closed, or a mount already
 * attached, which it moves, as mount(2)'s MS_MOVE does. The fd of a tree
 * names it with MOVE_MOUNT_F_EMPTY_PATH and from_path "". flags are
 * MOVE_MOUNT_*. It needs CAP_SYS_ADMIN, and checks that first: a caller
 * without it gets -EPERM, whatever the arguments. Then a flag it does not
 * know gives -EINVAL. Linux 5.2: before, and under a filter that takes it
 * away, -ENOSYS.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_move_mount(int32_t from_dirfd, const char *from_path,
                                                          int32_t to_dirfd, const char *to_path,
                                                          uint32_t flags) {
    return lc_syscall5(SYS_move_mount, from_dirfd, (int64_t)from_path, to_dirfd, (int64_t)to_path,
                       flags);
}

/*
 * Change the attributes of the mount at path, relative to dirfd, as attr
 * says, as mount_setattr does.
 *
 * size is the size of *attr: sizeof(lc_mount_attr), as lc_mount_attr
 * says. The mount is an attached one, or the tree that an fd of
 * lc_kernel_open_tree names, with AT_EMPTY_PATH and path "". With
 * AT_RECURSIVE every mount of the tree below path changes, or none does.
 * flags are those, AT_SYMLINK_NOFOLLOW and AT_NO_AUTOMOUNT; any other bit
 * gives -EINVAL. The kernel checks the flags, then the size, then
 * CAP_SYS_ADMIN (-EPERM), and only then reads *attr. Linux 5.12: before,
 * and under a filter that takes it away, -ENOSYS.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_mount_setattr(int32_t dirfd, const char *path, uint32_t flags,
                                                             const lc_mount_attr *attr, size_t size) {
    return lc_syscall5(SYS_mount_setattr, dirfd, (int64_t)path, flags, (int64_t)attr, (int64_t)size);
}

/* --- Credentials --- */

/* The real user id of the caller. */
static inline uint32_t lc_kernel_getuid(void) {
    return (uint32_t)lc_syscall0(SYS_getuid);
}

/* Set the user id of the caller. */
static inline lc_sysret lc_kernel_setuid(uint32_t uid) {
    return lc_syscall1(SYS_setuid, uid);
}

/* Set the group id of the caller. */
static inline lc_sysret lc_kernel_setgid(uint32_t gid) {
    return lc_syscall1(SYS_setgid, gid);
}

/* Set the supplementary groups of the caller. */
static inline lc_sysret lc_kernel_setgroups(size_t size, const uint32_t *list) {
    return lc_syscall2(SYS_setgroups, (int64_t)size, (int64_t)list);
}

/*
 * Set the real, effective and saved group ids of the caller. An id of
 * (uint32_t)-1 leaves that one as it is.
 *
 * Each id must be mapped in the caller's user namespace, or the call fails
 * with -EINVAL. Without CAP_SETGID, each must be one of the caller's three
 * group ids, or it fails with -EPERM. To drop privileges, call
 * lc_kernel_setgroups, then this, then lc_kernel_setresuid: the first two
 * need CAP_SETGID, which the process loses when lc_kernel_setresuid leaves
 * none of its user ids 0.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_setresgid(uint32_t rgid, uint32_t egid, uint32_t sgid) {
    return lc_syscall3(SYS_setresgid, rgid, egid, sgid);
}

/*
 * Set the real, effective and saved user ids of the caller. An id of
 * (uint32_t)-1 leaves that one as it is.
 *
 * Each id must be mapped in the caller's user namespace, or the call fails
 * with -EINVAL. Without CAP_SETUID, each must be one of the caller's three
 * user ids, or it fails with -EPERM. A call that leaves none of the three
 * 0, where one was, clears the process's effective and permitted
 * capabilities, or only the effective ones after PR_SET_KEEPCAPS, so in a
 * privilege drop it comes last, after lc_kernel_setgroups and
 * lc_kernel_setresgid.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_setresuid(uint32_t ruid, uint32_t euid, uint32_t suid) {
    return lc_syscall3(SYS_setresuid, ruid, euid, suid);
}

/* --- Identity, capabilities and prctl's privilege options --- */

/*
 * The ids beside lc_kernel_getuid's. Each is as the caller's user namespace
 * sees it: an id that namespace does not map reads as the overflow id,
 * 65534. The kernel never fails these calls; a seccomp filter that answers
 * one with an errno makes it read as 4294967296 less that errno.
 */

/* The effective user id of the caller, the one the kernel checks access by. */
static inline uint32_t lc_kernel_geteuid(void) {
    return (uint32_t)lc_syscall0(SYS_geteuid);
}

/* The real group id of the caller. */
static inline uint32_t lc_kernel_getgid(void) {
    return (uint32_t)lc_syscall0(SYS_getgid);
}

/* The effective group id of the caller, the one the kernel checks access by. */
static inline uint32_t lc_kernel_getegid(void) {
    return (uint32_t)lc_syscall0(SYS_getegid);
}

/*
 * The capabilities, by the kernel's names and numbers (<linux/capability.h>),
 * the same on both arches. Each thread has five sets of them: effective,
 * the ones the kernel checks; permitted, the most the effective set may
 * hold; inheritable and ambient, what an execve passes on; and bounding,
 * the most an execve can grant. lc_kernel_capget and lc_kernel_capset read
 * and write the first three, and lc_kernel_prctl the other two, with the
 * PR_* options below.
 *
 * CAP_LAST_CAP is the last capability lightc names, CAP_CHECKPOINT_RESTORE,
 * from Linux 5.9, so every kernel lightc runs on knows it. A later kernel
 * may know more: /proc/sys/kernel/cap_last_cap gives its last, and
 * PR_CAPBSET_READ answers -EINVAL past it.
 */
#define CAP_CHOWN               0
#define CAP_DAC_OVERRIDE        1
#define CAP_DAC_READ_SEARCH     2
#define CAP_FOWNER              3
#define CAP_FSETID              4
#define CAP_KILL                5
#define CAP_SETGID              6
#define CAP_SETUID              7
#define CAP_SETPCAP             8
#define CAP_LINUX_IMMUTABLE     9
#define CAP_NET_BIND_SERVICE    10
#define CAP_NET_BROADCAST       11
#define CAP_NET_ADMIN           12
#define CAP_NET_RAW             13
#define CAP_IPC_LOCK            14
#define CAP_IPC_OWNER           15
#define CAP_SYS_MODULE          16
#define CAP_SYS_RAWIO           17
#define CAP_SYS_CHROOT          18
#define CAP_SYS_PTRACE          19
#define CAP_SYS_PACCT           20
#define CAP_SYS_ADMIN           21
#define CAP_SYS_BOOT            22
#define CAP_SYS_NICE            23
#define CAP_SYS_RESOURCE        24
#define CAP_SYS_TIME            25
#define CAP_SYS_TTY_CONFIG      26
#define CAP_MKNOD               27
#define CAP_LEASE               28
#define CAP_AUDIT_WRITE         29
#define CAP_AUDIT_CONTROL       30
#define CAP_SETFCAP             31
#define CAP_MAC_OVERRIDE        32
#define CAP_MAC_ADMIN           33
#define CAP_SYSLOG              34
#define CAP_WAKE_ALARM          35
#define CAP_BLOCK_SUSPEND       36
#define CAP_AUDIT_READ          37
#define CAP_PERFMON             38
#define CAP_BPF                 39
#define CAP_CHECKPOINT_RESTORE  40
#define CAP_LAST_CAP            CAP_CHECKPOINT_RESTORE

/* Where capability cap is in an array of lc_cap_data: in its element
 * CAP_TO_INDEX(cap), 0 for 0 to 31 and 1 for 32 to 63, as the bit
 * CAP_TO_MASK(cap) of each of its three sets. */
#define CAP_TO_INDEX(cap)  ((cap) >> 5)
#define CAP_TO_MASK(cap)   (1U << ((cap) & 31))

/* The version of lc_cap_header that lightc's types are, the kernel's
 * _LINUX_CAPABILITY_VERSION_3, and the number of lc_cap_data it reads and
 * writes, _LINUX_CAPABILITY_U32S_3. */
#define LC_CAPABILITY_VERSION_3  0x20080522
#define LC_CAPABILITY_U32S_3     2

/* The kernel's struct __user_cap_header_struct, 8 bytes on both arches:
 * the version of the data that goes with it, and the thread whose
 * capabilities they are, by its id, or 0 for the calling thread. */
typedef struct {
    uint32_t version;
    int32_t  pid;
} lc_cap_header;

_Static_assert(sizeof(lc_cap_header) == 8, "lc_cap_header must be 8 bytes");

/* The kernel's struct __user_cap_data_struct, 12 bytes on both arches: 32
 * capabilities of each of the three sets. Version 3 takes an array of
 * LC_CAPABILITY_U32S_3, the first for capabilities 0 to 31 and the second
 * for 32 to 63, as CAP_TO_INDEX and CAP_TO_MASK place them. */
typedef struct {
    uint32_t effective;
    uint32_t permitted;
    uint32_t inheritable;
} lc_cap_data;

_Static_assert(sizeof(lc_cap_data) == 12, "lc_cap_data must be 12 bytes");

/*
 * Read the effective, permitted and inheritable capabilities of the thread
 * header->pid names into data, as capget does. header->version is
 * LC_CAPABILITY_VERSION_3 and data has room for LC_CAPABILITY_U32S_3
 * lc_cap_data. header->pid is 0 for the calling thread, or the id of any
 * thread: -ESRCH when none has it, -EINVAL below 0. Returns 0.
 *
 * A version the kernel does not know gives -EINVAL, and the kernel writes
 * the one it prefers, LC_CAPABILITY_VERSION_3, to header->version; with
 * data NULL it does only that and returns 0, so a call with version 0 and
 * NULL asks the kernel which version it prefers.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_capget(lc_cap_header *header, lc_cap_data *data) {
    return lc_syscall2(SYS_capget, (int64_t)header, (int64_t)data);
}

/*
 * Set the calling thread's effective, permitted and inheritable
 * capabilities to those of data, as capset does. header is as for
 * lc_kernel_capget, but its pid must be 0 or the caller's own thread id
 * (-EPERM for another), and data holds LC_CAPABILITY_U32S_3 lc_cap_data.
 * Returns 0.
 *
 * The sets can shrink but not grow: -EPERM, with nothing changed, when the
 * new permitted set holds a capability the old one lacks, when the new
 * effective set holds one the new permitted set lacks, or when the new
 * inheritable set adds one that the bounding set lacks or, without
 * CAP_SETPCAP in the effective set, one the old permitted set lacks. Each
 * capability that leaves the permitted or the inheritable set leaves the
 * ambient set too. Only the calling thread's sets change: a thread made
 * after starts with its maker's, but those made before keep theirs.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_capset(lc_cap_header *header, const lc_cap_data *data) {
    return lc_syscall2(SYS_capset, (int64_t)header, (int64_t)data);
}

/*
 * The options of lc_kernel_prctl that a process sets its privileges with,
 * by the kernel's names and numbers (<linux/prctl.h>), the same on both
 * arches. Each takes its value in arg2; the arguments after it that an
 * option does not use are 0, as some give -EINVAL for any other value.
 * The settings are the calling thread's, which a thread or process it
 * makes after starts with, but for the dumpable flag, which is the whole
 * process's.
 *
 * PR_SET_DUMPABLE: arg2 0 makes the process not dumpable, so that a crash
 * dumps no core and only a process with CAP_SYS_PTRACE may trace it or
 * read most of its /proc/PID files; 1 makes it dumpable. A change of its
 * effective or filesystem ids, or new permitted capabilities, sets it to
 * the sysctl fs.suid_dumpable, 0 by default, and an execve to 1, or to
 * that for a set-user-id program or one the process may not read.
 * PR_GET_DUMPABLE gives it.
 */
#define PR_GET_DUMPABLE  3
#define PR_SET_DUMPABLE  4

/* PR_SET_KEEPCAPS: arg2 1 keeps the permitted capabilities when a
 * setresuid leaves none of the user ids 0, which otherwise empties them
 * with the effective ones; 0, as after an execve, does not.
 * PR_GET_KEEPCAPS gives it. */
#define PR_GET_KEEPCAPS  7
#define PR_SET_KEEPCAPS  8

/* PR_SET_NAME: arg2 points at a name for the calling thread, of which the
 * kernel keeps the first 15 bytes, as /proc/thread-self/comm shows it.
 * PR_GET_NAME writes it, and a NUL, to the 16 bytes at arg2. */
#define PR_SET_NAME      15
#define PR_GET_NAME      16

/*
 * PR_SET_SECCOMP: arg2 SECCOMP_MODE_FILTER, with arg3 pointing at the
 * kernel's struct sock_fprog of a BPF program, adds a seccomp filter to
 * the calling thread, as seccomp(2)'s SECCOMP_SET_MODE_FILTER with no
 * flags does. A filter needs PR_SET_NO_NEW_PRIVS first, or CAP_SYS_ADMIN,
 * or gives -EACCES. arg2 SECCOMP_MODE_STRICT lets the thread make no
 * system call after but read, write, exit and rt_sigreturn: any other
 * kills it. PR_GET_SECCOMP gives the thread's mode, SECCOMP_MODE_DISABLED
 * or SECCOMP_MODE_FILTER, as strict mode kills a thread that asks.
 */
#define PR_GET_SECCOMP   21
#define PR_SET_SECCOMP   22
#define SECCOMP_MODE_DISABLED  0
#define SECCOMP_MODE_STRICT    1
#define SECCOMP_MODE_FILTER    2

/*
 * PR_CAPBSET_READ: arg2 a capability; 1 when the calling thread's bounding
 * set holds it, 0 when not. PR_CAPBSET_DROP takes it out of that set, for
 * good, which needs CAP_SETPCAP (-EPERM). The bounding set limits the
 * permitted set an execve grants and what capset may add to the
 * inheritable set; a drop leaves the effective and permitted sets as they
 * are. Both give -EINVAL for a capability past the kernel's last, so a
 * loop from 0 up stops there.
 */
#define PR_CAPBSET_READ  23
#define PR_CAPBSET_DROP  24

/* PR_SET_NO_NEW_PRIVS: arg2 1, and arg3 to arg5 0, makes an execve grant
 * no privilege: set-user-id and set-group-id bits and file capabilities
 * do nothing. It cannot be cleared, and it is kept across an execve.
 * PR_GET_NO_NEW_PRIVS gives it. */
#define PR_SET_NO_NEW_PRIVS  38
#define PR_GET_NO_NEW_PRIVS  39

/*
 * PR_CAP_AMBIENT: arg2 one of the four operations below, on the calling
 * thread's ambient set, the capabilities an execve of a program without
 * file capabilities keeps in its permitted and effective sets; arg3 is a
 * capability, and arg4 and arg5 are 0. PR_CAP_AMBIENT_IS_SET gives 1 when
 * the set holds arg3 and 0 when not; PR_CAP_AMBIENT_RAISE adds it, which
 * needs it in both the permitted and the inheritable set (-EPERM);
 * PR_CAP_AMBIENT_LOWER takes it out; PR_CAP_AMBIENT_CLEAR_ALL, with arg3
 * 0, empties the set. A capability past the kernel's last gives -EINVAL.
 */
#define PR_CAP_AMBIENT            47
#define PR_CAP_AMBIENT_IS_SET     1
#define PR_CAP_AMBIENT_RAISE      2
#define PR_CAP_AMBIENT_LOWER      3
#define PR_CAP_AMBIENT_CLEAR_ALL  4

/* --- Random bytes --- */

/* getrandom's flags, the kernel's GRND_*. The third, GRND_RANDOM, has done
 * nothing of its own since Linux 5.6, and lightc leaves it out. */
#define LC_GRND_NONBLOCK  0x0001   /* fail with -EAGAIN rather than wait for the pool */
#define LC_GRND_INSECURE  0x0004   /* never wait: before the pool is ready, bytes not for keys */

/*
 * Fill buf with up to len random bytes from the kernel's pool, as getrandom
 * does, and return how many it wrote. With flags 0 a call waits until the
 * pool is first initialized, early in boot, and never after that:
 * LC_GRND_NONBLOCK makes that wait -EAGAIN instead, and LC_GRND_INSECURE
 * makes none, and gives bytes that are not for keys while the pool is not
 * ready. Once it is, a call of up to 256 bytes writes them all. A larger
 * one can write fewer: a handled signal ends it early, and older kernels,
 * 5.10 among them, write at most 33,554,431 bytes a call. A handled signal
 * that comes before the call has written anything, as during the wait,
 * gives -EINTR, unless the handler's SA_RESTART restarts the call. A flag
 * it does not know gives -EINVAL, and a buf it cannot write -EFAULT.
 * lc_random_bytes of <lightc/random.h> calls it until the whole buffer is
 * filled.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_get_random(void *buf, size_t len, uint32_t flags) {
    return lc_syscall3(SYS_getrandom, (int64_t)buf, (int64_t)len, flags);
}

/* --- CPU affinity and the CPU a thread runs on ---
 *
 * A thread's affinity mask is the set of CPUs it may run on, a bit for
 * each, by the CPU's number: CPU n is bit n % 64 of mask[n / 64]. taskset
 * sets it, and a cgroup's cpuset, as a container's, narrows it. A thread
 * or process starts with the mask of the thread that made it.
 * lc_cpu_count_available, in <lightc/cpu.h>, counts the calling thread's.
 */

/*
 * Write the affinity mask of the thread `pid` names to the len bytes at
 * mask, as sched_getaffinity does, and return how many bytes it wrote.
 *
 * pid 0 is the calling thread, and any other a thread id, of any process
 * (-ESRCH when no thread has it). The mask holds the CPUs the thread may
 * run on that are online. The kernel writes as many bytes as its own masks
 * take, a multiple of 8, or len when that is less, and leaves the rest of
 * the buffer as it was. len must be a multiple of 8 and give a bit to each
 * CPU the kernel could bring online, its nr_cpu_ids, which is one more
 * than the last number of /sys/devices/system/cpu/possible: else -EINVAL.
 * 1024 bytes, 8192 CPUs, is never too few on x86_64 or arm64, as the most
 * CPUs either lets a kernel be built for, its CONFIG_NR_CPUS, is 8192.
 * -EFAULT when it cannot write the mask.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_sched_getaffinity(int32_t pid, uint32_t len, uint64_t *mask) {
    return lc_syscall3(SYS_sched_getaffinity, pid, len, (int64_t)mask);
}

/*
 * Set the affinity mask of the thread `pid` names to the CPUs of the len
 * bytes at mask, as sched_setaffinity does. Returns 0.
 *
 * pid 0 is the calling thread, which by the time the call returns runs on
 * a CPU of the new mask; any other is a thread id (-ESRCH when no thread
 * has it), and a thread of another user needs CAP_SYS_NICE (-EPERM). The
 * kernel reads the bits past len as 0 and ignores those past its own
 * masks' size, so len need not cover every CPU; a multiple of 8 is best,
 * as qemu-user refuses any other with -EINVAL. The thread keeps the CPUs
 * of the mask that its cpuset allows, and when none of them is online the
 * call fails with -EINVAL and changes nothing. Threads and processes that
 * the thread makes after start with its new mask; those made before keep
 * theirs. -EFAULT when it cannot read the mask.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_sched_setaffinity(int32_t pid, uint32_t len, const uint64_t *mask) {
    return lc_syscall3(SYS_sched_setaffinity, pid, len, (int64_t)mask);
}

/*
 * Store the number of the CPU the calling thread runs on in *cpu, and the
 * NUMA node of that CPU in *node, as getcpu does. Returns 0.
 *
 * Either pointer may be NULL, for nothing stored there. cache is unused
 * since Linux 2.6.24: pass NULL. The thread may run on another CPU as soon
 * as the call returns, unless its affinity mask holds only the one.
 * -EFAULT when it cannot write cpu or node.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_getcpu(uint32_t *cpu, uint32_t *node, void *cache) {
    return lc_syscall3(SYS_getcpu, (int64_t)cpu, (int64_t)node, (int64_t)cache);
}

/* --- eBPF programs: bpf, for cgroup device programs ---
 *
 * bpf loads an eBPF program, which the kernel's verifier checks first, and
 * attaches it where the kernel runs it. lightc gives what a container
 * runtime needs for a cgroup device program: the call, the two parts of
 * the kernel's union bpf_attr that load and attach one, the program's
 * context and the encoding of its instructions, under the kernel's names
 * (<linux/bpf.h>, <linux/bpf_common.h>), each the same on both arches.
 *
 * A device program, of type BPF_PROG_TYPE_CGROUP_DEVICE, attached to a
 * cgroup with BPF_CGROUP_DEVICE, runs whenever a process of that cgroup,
 * or of a cgroup below it, opens a block or character device or makes one
 * with mknod, a process of root's too. It returns 1 to allow the access
 * and 0 to refuse it, and a refused open or mknod fails with -EPERM; an fd
 * already open keeps working. Which devices a program allows is the
 * caller's policy.
 *
 * Load and attach as root: loading a device program needs CAP_BPF or
 * CAP_SYS_ADMIN in the initial user namespace, which the root of a user
 * namespace does not have, and without them BPF_PROG_LOAD gives -EPERM,
 * whatever the sysctl kernel.unprivileged_bpf_disabled says. A kernel
 * without CONFIG_BPF_SYSCALL gives -ENOSYS, and so does qemu-user.
 *
 * <linux/bpf.h> declares BPF_PROG_LOAD, BPF_PROG_ATTACH,
 * BPF_PROG_TYPE_CGROUP_DEVICE, BPF_CGROUP_DEVICE and the BPF_DEVCG_
 * values as enumerators, which these macros would turn into numbers: a
 * program that includes it includes it before <lightc/syscall.h>. The
 * other macros are spelled as <linux/bpf_common.h> and <linux/bpf.h> spell
 * them, so <linux/filter.h>, which a seccomp filter takes, may come before
 * or after.
 */

/* bpf's commands: load a program, and attach one. */
#define BPF_PROG_LOAD   5
#define BPF_PROG_ATTACH 8

/* The type of a device program, which lc_bpf_prog_load's program_type
 * takes, and where it is attached, which lc_bpf_prog_attach's attach_type
 * takes. */
#define BPF_PROG_TYPE_CGROUP_DEVICE 15
#define BPF_CGROUP_DEVICE           6

/* The size of lc_bpf_prog_load's name, its NUL included. */
#define BPF_OBJ_NAME_LEN 16U

/*
 * lc_bpf_prog_attach's flags, which say what the cgroups below may do. With
 * 0, the program is the cgroup's only one of its attach type, attaching
 * another with 0 replaces it, and no cgroup below may attach one (-EPERM).
 * With BPF_F_ALLOW_OVERRIDE a cgroup below may attach one, which then runs
 * there instead. With BPF_F_ALLOW_MULTI the cgroup may hold several, a
 * cgroup below may attach its own, and the cgroup's run there beside them:
 * an access is allowed only when each program allows it. A cgroup with no
 * program of its own runs the nearest one above it.
 */
#define BPF_F_ALLOW_OVERRIDE	(1U << 0)
#define BPF_F_ALLOW_MULTI	(1U << 1)

/*
 * What a device program is given, at r1 when it starts: the kernel's
 * struct bpf_cgroup_dev_ctx, 12 bytes on both arches. access_type holds
 * the access asked for, BPF_DEVCG_ACC_MKNOD, BPF_DEVCG_ACC_READ and
 * BPF_DEVCG_ACC_WRITE, in its high 16 bits, and the kind of device,
 * BPF_DEVCG_DEV_BLOCK or BPF_DEVCG_DEV_CHAR, in its low 16; major and
 * minor are the device's numbers. The program reads each field with a
 * 32-bit load, BPF_LDX | BPF_MEM | BPF_W from r1 at the field's offset;
 * the verifier refuses a write, and a load of major or minor of another
 * size.
 */
typedef struct {
    uint32_t access_type;
    uint32_t major;
    uint32_t minor;
} lc_bpf_cgroup_dev_ctx;

_Static_assert(sizeof(lc_bpf_cgroup_dev_ctx) == 12, "lc_bpf_cgroup_dev_ctx must be 12 bytes");

#define BPF_DEVCG_ACC_MKNOD  1
#define BPF_DEVCG_ACC_READ   2
#define BPF_DEVCG_ACC_WRITE  4
#define BPF_DEVCG_DEV_BLOCK  1
#define BPF_DEVCG_DEV_CHAR   2

/*
 * An instruction's opcode: a class, its low 3 bits, with the fields of
 * that class or'd in.
 *
 * BPF_LD, BPF_LDX, BPF_ST and BPF_STX load and store, with a size, BPF_W
 * (32 bits), BPF_H (16), BPF_B (8) or BPF_DW (64), and a mode. BPF_MEM is
 * memory at a register plus the offset: BPF_LDX | BPF_MEM loads from src +
 * offset into dst, BPF_STX | BPF_MEM stores src at dst + offset, and
 * BPF_ST | BPF_MEM stores the immediate there. BPF_LD | BPF_IMM | BPF_DW
 * loads a 64-bit immediate into dst and takes two instructions: the low
 * 32 bits in the first's immediate, and the high in the second's, whose
 * other fields are 0. BPF_ABS and BPF_IND are the packet loads of the
 * programs that read packets, such as socket filters; a device program
 * may not use them.
 *
 * BPF_ALU64 computes on all 64 bits of dst, and BPF_ALU on its low 32,
 * which zeroes the high 32: an operation, BPF_ADD, BPF_SUB, BPF_MUL,
 * BPF_DIV, BPF_OR, BPF_AND, BPF_LSH, BPF_RSH, BPF_NEG, BPF_MOD, BPF_XOR,
 * BPF_MOV or BPF_ARSH, with a source, BPF_K for the immediate or BPF_X for
 * src: dst = dst op source, but for BPF_MOV, dst = source, and BPF_NEG,
 * dst = -dst. BPF_DIV and BPF_MOD are unsigned, BPF_RSH shifts in zeros
 * and BPF_ARSH the sign. BPF_ALU | BPF_END converts the low bits of dst,
 * 16, 32 or 64 as the immediate says, to little-endian with BPF_TO_LE in
 * the source's place, or to big-endian with BPF_TO_BE.
 *
 * BPF_JMP compares all 64 bits of dst with the source, and BPF_JMP32 its
 * low 32, and jumps when the comparison holds: BPF_JEQ, BPF_JNE, BPF_JGT,
 * BPF_JGE, BPF_JLT and BPF_JLE unsigned, BPF_JSGT, BPF_JSGE, BPF_JSLT and
 * BPF_JSLE signed, BPF_JSET when dst & source is not 0, and BPF_JMP |
 * BPF_JA always. A jump goes offset instructions on from the one after
 * it. BPF_JMP | BPF_CALL calls the kernel's helper number immediate, and
 * BPF_JMP | BPF_EXIT ends the program, which returns r0.
 *
 * An immediate is widened to 64 bits with its sign, so a BPF_JMP that
 * compares with 0xffffffff compares with -1. These are the instructions
 * every kernel from lightc's floor, 5.10, takes: those later kernels
 * added, such as BPF_MEMSX, are left out, and so are classic BPF's
 * BPF_RET and BPF_MISC, the classes of a seccomp filter, whose numbers, 6
 * and 7, eBPF gives BPF_JMP32 and BPF_ALU64. BPF_CLASS, BPF_SIZE,
 * BPF_MODE, BPF_OP and BPF_SRC take each field out of an opcode.
 */
#define BPF_CLASS(code) ((code) & 0x07)
#define BPF_LD		0x00
#define BPF_LDX		0x01
#define BPF_ST		0x02
#define BPF_STX		0x03
#define BPF_ALU		0x04
#define BPF_JMP		0x05
#define BPF_JMP32	0x06
#define BPF_ALU64	0x07

#define BPF_SIZE(code)  ((code) & 0x18)
#define BPF_W		0x00
#define BPF_H		0x08
#define BPF_B		0x10
#define BPF_DW		0x18

#define BPF_MODE(code)  ((code) & 0xe0)
#define BPF_IMM		0x00
#define BPF_ABS		0x20
#define BPF_IND		0x40
#define BPF_MEM		0x60

#define BPF_OP(code)    ((code) & 0xf0)
#define BPF_ADD		0x00
#define BPF_SUB		0x10
#define BPF_MUL		0x20
#define BPF_DIV		0x30
#define BPF_OR		0x40
#define BPF_AND		0x50
#define BPF_LSH		0x60
#define BPF_RSH		0x70
#define BPF_NEG		0x80
#define BPF_MOD		0x90
#define BPF_XOR		0xa0
#define BPF_MOV		0xb0
#define BPF_ARSH	0xc0
#define BPF_END		0xd0
#define BPF_TO_LE	0x00
#define BPF_TO_BE	0x08

#define BPF_JA		0x00
#define BPF_JEQ		0x10
#define BPF_JGT		0x20
#define BPF_JGE		0x30
#define BPF_JSET        0x40
#define BPF_JNE		0x50
#define BPF_JSGT	0x60
#define BPF_JSGE	0x70
#define BPF_CALL	0x80
#define BPF_EXIT	0x90
#define BPF_JLT		0xa0
#define BPF_JLE		0xb0
#define BPF_JSLT	0xc0
#define BPF_JSLE	0xd0

#define BPF_SRC(code)   ((code) & 0x08)
#define BPF_K		0x00
#define BPF_X		0x08

/*
 * An eBPF instruction, the kernel's struct bpf_insn: 8 bytes on both
 * arches. code is the opcode. registers holds the two registers, each r0
 * to r10, as LC_BPF_REGISTERS(dst, src) makes it: the destination in its
 * low 4 bits and the source in its high 4, where the kernel's bit-fields
 * dst_reg and src_reg put them on a little-endian arch, as both of
 * lightc's are. offset is the signed offset of a load, a store or a jump,
 * and immediate the signed 32-bit constant.
 *
 * r0 holds what the program returns, and a helper's result; r1 to r5 a
 * helper's arguments, which a call clobbers, and at the start r1 holds the
 * context, an lc_bpf_cgroup_dev_ctx for a device program; r6 to r9
 * outlive a call; r10, which the program cannot write, points just past
 * its 512 bytes of stack. The verifier refuses a program that reads a
 * register it has not written, or ends without setting r0.
 */
typedef struct {
    uint8_t code;
    uint8_t registers;
    int16_t offset;
    int32_t immediate;
} lc_bpf_insn;

_Static_assert(sizeof(lc_bpf_insn) == 8, "lc_bpf_insn must be 8 bytes");

/* lc_bpf_insn's registers for destination dst and source src. */
#define LC_BPF_REGISTERS(dst, src) ((uint8_t)(((dst) & 0x0f) | (((src) & 0x0f) << 4)))

/*
 * union bpf_attr as BPF_PROG_LOAD reads it, to the program's name: 64
 * bytes on both arches, the fields of Linux 4.15. The union is versioned
 * by its size: a caller passes sizeof(lc_bpf_prog_load), and the kernel
 * reads the fields it has past those as 0, which is what a device program
 * needs, so every kernel from lightc's floor, 5.10, takes it.
 *
 * program_type is BPF_PROG_TYPE_CGROUP_DEVICE for a device program, and
 * instructions points at instruction_count lc_bpf_insn: 0 or more than
 * 1,000,000 gives -E2BIG. license points at a string with a NUL, such as
 * "GPL", which lets the program call the helpers the kernel gives only to
 * GPL programs; a device program that calls none may give "". With
 * log_level 1 the verifier writes its log, text with a NUL, to the
 * log_size bytes at log_buffer: for a program it refuses, the
 * instructions it walked and why it stopped. Give it at least 128 bytes,
 * as 5.10 refuses fewer with -EINVAL; a log that does not fit gives
 * -ENOSPC. With log_level 0, log_size and log_buffer are 0 too.
 * kernel_version and flags are 0: the first was read only for kprobe
 * programs, before Linux 5.0, and the second takes BPF_F_ flags of a load,
 * such as BPF_F_STRICT_ALIGNMENT, which lightc does not name. name, which
 * bpftool shows, is up to 15 letters, digits, '_' and '.' and a NUL, or
 * all 0: -EINVAL otherwise.
 */
typedef struct {
    uint32_t           program_type;
    uint32_t           instruction_count;
    const lc_bpf_insn *instructions;
    const char        *license;
    uint32_t           log_level;
    uint32_t           log_size;
    char              *log_buffer;
    uint32_t           kernel_version;
    uint32_t           flags;
    char               name[BPF_OBJ_NAME_LEN];
} lc_bpf_prog_load;

_Static_assert(sizeof(lc_bpf_prog_load) == 64, "lc_bpf_prog_load must be 64 bytes");

/*
 * union bpf_attr as BPF_PROG_ATTACH reads it, to its flags: 16 bytes on
 * both arches, the fields of Linux 4.10, versioned by its size as
 * lc_bpf_prog_load is. target_fd is where the program goes, for a device
 * program an fd of the cgroup's directory, opened with O_RDONLY |
 * O_DIRECTORY; program_fd is the program's, from BPF_PROG_LOAD;
 * attach_type is BPF_CGROUP_DEVICE for a device program; and flags is 0,
 * BPF_F_ALLOW_OVERRIDE or BPF_F_ALLOW_MULTI.
 */
typedef struct {
    int32_t  target_fd;
    int32_t  program_fd;
    uint32_t attach_type;
    uint32_t flags;
} lc_bpf_prog_attach;

_Static_assert(sizeof(lc_bpf_prog_attach) == 16, "lc_bpf_prog_attach must be 16 bytes");

/*
 * Run the eBPF command cmd, as bpf(2) does, on the size bytes of union
 * bpf_attr at attr.
 *
 * With BPF_PROG_LOAD and an lc_bpf_prog_load, it loads the program, once
 * the verifier has taken it, and returns its fd, which is close-on-exec. A
 * program the verifier refuses gives -EACCES or -EINVAL, and its log says
 * why. With BPF_PROG_ATTACH and an lc_bpf_prog_attach, it attaches the
 * program and returns 0: the cgroup then holds the program, whose fd may
 * be closed, until the cgroup is removed. -EBADF where target_fd is not
 * open or is no cgroup's directory, and -EINVAL where program_fd is no
 * program of the attach type's. size is sizeof the struct; a size larger
 * than the kernel's union gives -E2BIG unless each byte past it is 0.
 * -EPERM without the privilege the command needs, and -ENOSYS without
 * bpf: lc_kernel_bpf(BPF_PROG_LOAD, NULL, 0), which the kernel refuses
 * before it does anything, gives -ENOSYS only where there is no bpf.
 */
[[nodiscard]] static inline lc_sysret lc_kernel_bpf(int32_t cmd, void *attr, uint32_t size) {
    return lc_syscall3(SYS_bpf, cmd, (int64_t)attr, size);
}

/* --- Async I/O --- */

/* Create an io_uring of `entries` entries. Returns its fd. */
static inline lc_sysret lc_kernel_io_ring_setup(uint32_t entries, void *params) {
    return lc_syscall2(SYS_io_uring_setup, entries, (int64_t)params);
}

/* Submit `to_submit` entries to the io_uring `fd`, and wait for `min_complete` completions. */
static inline lc_sysret lc_kernel_io_ring_enter(int32_t fd, uint32_t to_submit,
                                                 uint32_t min_complete, uint32_t flags) {
    return lc_syscall6(SYS_io_uring_enter, fd, to_submit, min_complete, flags,
                       0 /* sig */, 0 /* sigsz */);
}

#endif /* LIGHTC_SYSCALL_H */
