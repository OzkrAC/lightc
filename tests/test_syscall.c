/*
 * test_syscall.c — tests for lightc's typed kernel wrappers (syscall.h).
 */

#include "test.h"
#include <lightc/io.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

/* ===== lc_kernel_mount =====
 *
 * A forked child unshares a user and a mount namespace, which needs no
 * privileges and keeps the mount away from the host, then mounts tmpfs over
 * a directory that holds a marker file. The mount must return 0 and hide the
 * marker. With a wrong SYS_mount (x86_64 once used 40, which is sendfile) the
 * call returns -EBADF or -EFAULT instead.
 *
 * Where unprivileged user namespaces are unavailable (some containers and
 * sandboxes, qemu-user), unshare fails: the child prints SKIP: and the test
 * passes without checking the mount. Ubuntu 23.10+ with AppArmor's
 * kernel.apparmor_restrict_unprivileged_userns=1 (its default) lets unshare
 * succeed but gives the namespace no capabilities, so the mount fails with
 * -EPERM: the child skips then too. -EPERM with that sysctl off or absent is
 * a failure, so CI (which sets it to 0) cannot quietly skip.
 */
#define MOUNT_DIR     "build/test_syscall_mnt"
#define MOUNT_MARKER  MOUNT_DIR "/marker"
#define CHILD_SKIPPED 77
#define APPARMOR_USERNS_SYSCTL "/proc/sys/kernel/apparmor_restrict_unprivileged_userns"

typedef struct {
    lc_sysret mount;    /* lc_kernel_mount of tmpfs on MOUNT_DIR */
    lc_sysret marker;   /* opening MOUNT_MARKER after the mount */
} mount_results;

/* True when APPARMOR_USERNS_SYSCTL exists and reads 1. */
static bool apparmor_restricts_userns(void) {
    lc_sysret fd = lc_kernel_open_file(APPARMOR_USERNS_SYSCTL, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    char value = 0;
    lc_sysret n = lc_kernel_read_bytes((int32_t)fd, &value, 1);
    lc_kernel_close_file((int32_t)fd);
    return n == 1 && value == '1';
}

static void test_mount_tmpfs(void) {
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, MOUNT_DIR, 0755);
    TEST_ASSERT(made == 0 || made == -LC_ERR_EXIST);
    TEST_ASSERT_OK(lc_file_write_all(MOUNT_MARKER, "x", 1));

    /* The child reports its results through a shared page. */
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_ASSERT(page != MAP_FAILED);
    if (page == MAP_FAILED) return;
    volatile mount_results *res = (volatile mount_results *)page;
    res->mount  = 1;
    res->marker = 1;

    lc_sysret pid = lc_kernel_fork();
    TEST_ASSERT(pid >= 0);
    if (pid == 0) {
        lc_sysret ret = lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWNS);
        if (ret < 0) {
            _test_print_text("SKIP: user namespaces not available, unshare(CLONE_NEWUSER | CLONE_NEWNS) = ");
            lc_print_signed(TEST_FD, ret);
            lc_print_newline(TEST_FD);
            lc_kernel_exit(CHILD_SKIPPED);
        }
        res->mount = lc_kernel_mount("tmpfs", MOUNT_DIR, "tmpfs", 0, NULL);
        if (res->mount == -LC_ERR_PERM && apparmor_restricts_userns()) {
            _test_print_text("SKIP: mount denied in the user namespace (-1), "
                             "kernel.apparmor_restrict_unprivileged_userns=1\n");
            lc_kernel_exit(CHILD_SKIPPED);
        }
        lc_sysret fd = lc_kernel_open_file(MOUNT_MARKER, O_RDONLY | O_CLOEXEC, 0);
        if (fd >= 0) lc_kernel_close_file((int32_t)fd);
        res->marker = fd;
        lc_kernel_exit(0);
    }

    int32_t status = 0;
    lc_kernel_wait_for_child((int32_t)pid, &status, 0);

    if (status != (CHILD_SKIPPED << 8)) {
        _test_print_text("  lc_kernel_mount(\"tmpfs\", " MOUNT_DIR ", \"tmpfs\") = ");
        lc_print_signed(TEST_FD, res->mount);
        lc_print_newline(TEST_FD);

        TEST_ASSERT_EQ(status, 0);                     /* child exited normally */
        TEST_ASSERT_EQ(res->mount, 0);
        TEST_ASSERT_EQ(res->marker, -LC_ERR_NOENT);    /* tmpfs hides the marker */
    }

    /* The mount stayed in the child's namespace: the marker is still here. */
    lc_sysret fd = lc_kernel_open_file(MOUNT_MARKER, O_RDONLY | O_CLOEXEC, 0);
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);

    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, MOUNT_MARKER, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, MOUNT_DIR, AT_REMOVEDIR), 0);
    lc_kernel_unmap_memory(page, 4096);
}

/* ===== lc_kernel_fchmodat =====
 *
 * The kernel's fchmodat takes no flags. The wrapper used to pass flags to it
 * anyway, so AT_SYMLINK_NOFOLLOW was dropped and the symlink's target got the
 * new mode. Now non-zero flags go to fchmodat2. Linux has no symlink modes, so
 * on 6.6+ fchmodat2 returns -EOPNOTSUPP for a symlink with AT_SYMLINK_NOFOLLOW,
 * and on older kernels the wrapper maps fchmodat2's -ENOSYS to -EOPNOTSUPP:
 * -95 on every kernel, target untouched. With flags 0 the call follows the
 * link and changes the target's mode.
 *
 * The target is created 0644 (less umask), so CHMOD_MODE, which has an execute
 * bit, always differs from its starting mode.
 */
#define CHMOD_TARGET "build/test_syscall_chmod_target"
#define CHMOD_LINK   "build/test_syscall_chmod_link"
#define CHMOD_MODE   0700

/* The head of struct statx, up to stx_mode; the kernel writes all 256 bytes. */
typedef struct {
    uint32_t mask;
    uint32_t blksize;
    uint64_t attributes;
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
    uint16_t mode;
    uint8_t  _pad[226];
} test_statx;
_Static_assert(sizeof(test_statx) == 256, "test_statx must be 256 bytes (struct statx)");

#define STATX_MODE 0x2

/* Permission bits of path (following symlinks), or a negative errno. */
static lc_sysret file_mode(const char *path) {
    test_statx stx = {0};
    lc_sysret ret = lc_syscall5(SYS_statx, AT_FDCWD, (int64_t)path, 0, STATX_MODE, (int64_t)&stx);
    if (ret < 0) return ret;
    return stx.mode & 07777;
}

/*
 * Kernels before 6.6 have no fchmodat2, and CI runs newer ones. So a forked
 * child stands in for an old kernel: a seccomp filter makes SYS_fchmodat2
 * fail with ENOSYS, and the child repeats the AT_SYMLINK_NOFOLLOW call. That
 * checks the -ENOSYS mapping, and that the wrapper does not fall back to
 * fchmodat, on every kernel. The child makes only native syscalls, so the
 * filter skips the usual arch check. Where seccomp filters are unavailable
 * (qemu-user refuses them), the child prints SKIP:.
 */
#define PR_SET_NO_NEW_PRIVS     38
#define SECCOMP_SET_MODE_FILTER 1
#define SECCOMP_RET_ERRNO       0x00050000u
#define SECCOMP_RET_ALLOW       0x7fff0000u
#define BPF_LD_W_ABS            0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K               0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K               0x06    /* BPF_RET | BPF_K */

/* struct sock_filter and struct sock_fprog (linux/filter.h). */
typedef struct {
    uint16_t code;
    uint8_t  jt;
    uint8_t  jf;
    uint32_t k;
} test_sock_filter;

typedef struct {
    uint16_t len;
    const test_sock_filter *filter;
} test_sock_fprog;
_Static_assert(sizeof(test_sock_filter) == 8, "test_sock_filter must be 8 bytes (struct sock_filter)");
_Static_assert(sizeof(test_sock_fprog) == 16, "test_sock_fprog must be 16 bytes (struct sock_fprog)");

static void fchmodat_without_fchmodat2(void) {
    lc_sysret pid = lc_kernel_fork();
    TEST_ASSERT(pid >= 0);
    if (pid < 0) return;
    if (pid == 0) {
        static const test_sock_filter filter[] = {
            { BPF_LD_W_ABS, 0, 0, 0 },                      /* seccomp_data.nr */
            { BPF_JEQ_K,    0, 1, SYS_fchmodat2 },
            { BPF_RET_K,    0, 0, SECCOMP_RET_ERRNO | LC_ERR_NOSYS },
            { BPF_RET_K,    0, 0, SECCOMP_RET_ALLOW },
        };
        test_sock_fprog prog = { sizeof filter / sizeof filter[0], filter };
        lc_sysret ret = lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        if (ret == 0) ret = lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &prog);
        if (ret < 0) {
            _test_print_text("SKIP: seccomp filters not available, cannot fail fchmodat2 with ENOSYS: ");
            lc_print_signed(TEST_FD, ret);
            lc_print_newline(TEST_FD);
            lc_kernel_exit(CHILD_SKIPPED);
        }
        ret = lc_kernel_fchmodat(AT_FDCWD, CHMOD_LINK, CHMOD_MODE, AT_SYMLINK_NOFOLLOW);
        _test_print_text("  ... with fchmodat2 failing with ENOSYS (before Linux 6.6) = ");
        lc_print_signed(TEST_FD, ret);
        lc_print_newline(TEST_FD);
        lc_kernel_exit(ret == -LC_ERR_OPNOTSUPP ? 0 : 1);
    }

    int32_t status = 0;
    lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    if (status != (CHILD_SKIPPED << 8)) {
        TEST_ASSERT_EQ(status, 0);      /* the child got -EOPNOTSUPP */
    }
}

static void test_fchmodat_symlink_nofollow(void) {
    /* Start clean: O_TRUNC keeps the mode of a target left by an aborted run. */
    (void)lc_kernel_unlinkat(AT_FDCWD, CHMOD_LINK, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, CHMOD_TARGET, 0);
    TEST_ASSERT_OK(lc_file_write_all(CHMOD_TARGET, "x", 1));
    /* A relative symlink target resolves from the link's directory (build/). */
    TEST_ASSERT_EQ(lc_kernel_symlinkat("test_syscall_chmod_target", AT_FDCWD, CHMOD_LINK), 0);

    lc_sysret before = file_mode(CHMOD_TARGET);
    TEST_ASSERT(before >= 0);
    TEST_ASSERT_NEQ(before, CHMOD_MODE);

    lc_sysret ret = lc_kernel_fchmodat(AT_FDCWD, CHMOD_LINK, CHMOD_MODE, AT_SYMLINK_NOFOLLOW);
    _test_print_text("  lc_kernel_fchmodat(link, 0700, AT_SYMLINK_NOFOLLOW) = ");
    lc_print_signed(TEST_FD, ret);
    lc_print_newline(TEST_FD);
    TEST_ASSERT_EQ(ret, -LC_ERR_OPNOTSUPP);
    TEST_ASSERT_EQ(file_mode(CHMOD_TARGET), before);   /* target untouched */

    fchmodat_without_fchmodat2();
    TEST_ASSERT_EQ(file_mode(CHMOD_TARGET), before);   /* still untouched */

    TEST_ASSERT_EQ(lc_kernel_fchmodat(AT_FDCWD, CHMOD_LINK, CHMOD_MODE, 0), 0);
    TEST_ASSERT_EQ(file_mode(CHMOD_TARGET), CHMOD_MODE);   /* followed the link */

    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, CHMOD_LINK, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, CHMOD_TARGET, 0), 0);
}

/* lc_kernel_clock_sleep: a deadline that has passed returns at once, one
 * 20 ms ahead returns once it has passed, a duration sleeps, and a clock
 * that does not exist is refused. */
static void test_clock_sleep(void) {
    lc_timespec now;
    TEST_REQUIRE(lc_kernel_get_clock(LC_CLOCK_MONOTONIC, &now) == 0);
    TEST_ASSERT_EQ(lc_kernel_clock_sleep(LC_CLOCK_MONOTONIC, LC_TIMER_ABSTIME, &now, NULL), 0);

    lc_timespec deadline = now;
    deadline.nanoseconds += 20000000;
    if (deadline.nanoseconds >= 1000000000) {
        deadline.seconds++;
        deadline.nanoseconds -= 1000000000;
    }
    TEST_ASSERT_EQ(lc_kernel_clock_sleep(LC_CLOCK_MONOTONIC, LC_TIMER_ABSTIME, &deadline, NULL), 0);
    lc_timespec after;
    TEST_REQUIRE(lc_kernel_get_clock(LC_CLOCK_MONOTONIC, &after) == 0);
    TEST_ASSERT(after.seconds > deadline.seconds ||
                (after.seconds == deadline.seconds && after.nanoseconds >= deadline.nanoseconds));

    lc_timespec duration = { 0, 1000000 }, remaining = { 7, 7 };
    TEST_ASSERT_EQ(lc_kernel_clock_sleep(LC_CLOCK_MONOTONIC, 0, &duration, &remaining), 0);
    TEST_ASSERT_EQ(lc_kernel_clock_sleep(9999, 0, &duration, NULL), -(lc_sysret)LC_ERR_INVAL);
}

/* lc_kernel_read_all, lc_kernel_read_retry and lc_kernel_write_all go on
 * after a handled signal interrupts them, where the other wrappers return
 * -EINTR. Each blocks on a pipe, a SIGALRM comes at 20 ms, and a child
 * gives the data, or makes room, at 60 ms. */
#define ITIMER_REAL 0
#define F_GETFL     3
#define F_SETFL     4

static volatile int32_t eintr_alarms;
static void count_eintr_alarm(int signo) { (void)signo; eintr_alarms++; }

static void alarm_at_20_ms(void) {
    int64_t timer[4] = { 0, 0, 0, 20000 };   /* struct itimerval: 20 ms, once */
    (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)timer, 0);
}

static void test_read_write_retry_eintr(void) {
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGALRM, count_eintr_alarm));
    int32_t pipe_fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe_fds, 0), 0);

    eintr_alarms = 0;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        lc_time_sleep_milliseconds(60);
        lc_kernel_exit(lc_kernel_write_all(pipe_fds[1], "DATA", 4) == 4 ? 0 : 1);
    }
    TEST_REQUIRE(pid > 0);
    alarm_at_20_ms();
    char got[4];
    TEST_ASSERT_EQ(lc_kernel_read_all(pipe_fds[0], got, sizeof got), (lc_sysret)4);
    TEST_ASSERT_STR_EQ(got, 4, "DATA", 4);
    TEST_ASSERT_EQ(eintr_alarms, 1);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);

    /* lc_kernel_read_retry: one read, made again after the signal. */
    pid = lc_kernel_fork();
    if (pid == 0) {
        lc_time_sleep_milliseconds(60);
        lc_kernel_exit(lc_kernel_write_all(pipe_fds[1], "R", 1) == 1 ? 0 : 1);
    }
    TEST_REQUIRE(pid > 0);
    alarm_at_20_ms();
    TEST_ASSERT_EQ(lc_kernel_read_retry(pipe_fds[0], got, sizeof got), (lc_sysret)1);
    TEST_ASSERT_EQ(got[0], 'R');
    TEST_ASSERT_EQ(eintr_alarms, 2);
    status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);

    /* Fill the pipe, so that the next write waits for room. */
    static char block[4096];
    int64_t flags = lc_syscall3(SYS_fcntl, pipe_fds[1], F_GETFL, 0);
    TEST_REQUIRE(flags >= 0);
    TEST_REQUIRE_EQ(lc_syscall3(SYS_fcntl, pipe_fds[1], F_SETFL, flags | O_NONBLOCK), 0);
    size_t filled = 0;
    for (;;) {
        lc_sysret n = lc_kernel_write_bytes(pipe_fds[1], block, sizeof block);
        if (n <= 0) break;
        filled += (size_t)n;
    }
    TEST_REQUIRE_EQ(lc_syscall3(SYS_fcntl, pipe_fds[1], F_SETFL, flags), 0);

    size_t total = filled + sizeof block;
    pid = lc_kernel_fork();
    if (pid == 0) {
        lc_kernel_close_file(pipe_fds[1]);   /* so a write cut short ends the drain */
        lc_time_sleep_milliseconds(60);
        size_t drained = 0;
        while (drained < total) {
            lc_sysret n = lc_kernel_read_bytes(pipe_fds[0], block, sizeof block);
            if (n <= 0) break;
            drained += (size_t)n;
        }
        lc_kernel_exit(drained == total ? 0 : 1);
    }
    TEST_REQUIRE(pid > 0);
    alarm_at_20_ms();
    TEST_ASSERT_EQ(lc_kernel_write_all(pipe_fds[1], block, sizeof block), (lc_sysret)sizeof block);
    TEST_ASSERT_EQ(eintr_alarms, 3);
    lc_kernel_close_file(pipe_fds[1]);
    status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status, 0);
    lc_kernel_close_file(pipe_fds[0]);
    TEST_ASSERT_OK(lc_signal_reset(LC_SIGALRM));
}

/* ===== Files, paths and descriptors =====
 *
 * The wrappers of fchmod, fchdir, chroot, linkat, utimensat, umask, flock,
 * fcntl, statfs, fstatfs, memfd_create and execveat: each does what its
 * comment says, and an error shows that its arguments reach the kernel in
 * their places. Each test runs in a child of its own, as TEST_RUN gives it,
 * so the umask, current directory, root and namespaces a test changes go
 * with that child. The files are in build/, under names of each test's own,
 * which a test removes before it makes them, in case a run before it
 * stopped halfway.
 */

/* The decimal digits of value, with a NUL, at text, which has room for 21. */
static void decimal_text(char *text, uint64_t value) {
    char digits[20];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    for (size_t i = 0; i < count; i++) text[i] = digits[count - 1 - i];
    text[count] = '\0';
}

/* Make the file at path hold text, removing whatever was there. */
static bool fresh_file(const char *path, const char *text) {
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
    return lc_file_write_all(path, text, lc_string_length(text)).error == 0;
}

/* The permission bits of the file fd holds, or -1. */
static int32_t fd_mode(int32_t fd) {
    lc_file_info info;
    if (lc_file_stat_fd(fd, &info).error) return -1;
    return info.mode;
}

/* ===== lc_kernel_flock: two opens of one file conflict =====
 *
 * A lock belongs to the open file: a second open conflicts with it, in this
 * process too, a copy of the fd shares it, and it goes with the last fd of
 * its open. A child of a fork waits in LOCK_EX for a lock the parent holds,
 * on an open of its own, until the parent drops it. */
#define FLOCK_FILE "build/test_syscall_flock"

static void test_flock_two_opens_conflict(void) {
    TEST_REQUIRE(fresh_file(FLOCK_FILE, "lock"));
    int32_t first = (int32_t)lc_kernel_open_file(FLOCK_FILE, O_RDONLY | O_CLOEXEC, 0);
    int32_t second = (int32_t)lc_kernel_open_file(FLOCK_FILE, O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(first >= 0 && second >= 0);

    TEST_ASSERT_EQ(lc_kernel_flock(first, LOCK_EX | LOCK_NB), 0);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_EX | LOCK_NB), -(lc_sysret)LC_ERR_WOULDBLOCK);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_SH | LOCK_NB), -(lc_sysret)LC_ERR_WOULDBLOCK);

    /* A copy of first is the same open: it holds the lock, and keeps it once
     * first is closed. Closing the copy, the open's last fd, drops it. */
    lc_sysret copy = lc_kernel_fcntl(first, F_DUPFD_CLOEXEC, 0);
    TEST_REQUIRE(copy >= 0);
    TEST_ASSERT_EQ(lc_kernel_flock((int32_t)copy, LOCK_EX | LOCK_NB), 0);
    lc_kernel_close_file(first);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_EX | LOCK_NB), -(lc_sysret)LC_ERR_WOULDBLOCK);
    lc_kernel_close_file((int32_t)copy);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_EX | LOCK_NB), 0);

    /* Shared locks share; an exclusive one waits for them. */
    int32_t third = (int32_t)lc_kernel_open_file(FLOCK_FILE, O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(third >= 0);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_SH | LOCK_NB), 0);
    TEST_ASSERT_EQ(lc_kernel_flock(third, LOCK_SH | LOCK_NB), 0);
    TEST_ASSERT_EQ(lc_kernel_flock(third, LOCK_EX | LOCK_NB), -(lc_sysret)LC_ERR_WOULDBLOCK);
    TEST_ASSERT_EQ(lc_kernel_flock(third, LOCK_UN), 0);
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_EX), 0);

    /* The child opens the file again, so its LOCK_EX waits for second's. */
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_sysret fd = lc_kernel_open_file(FLOCK_FILE, O_RDONLY | O_CLOEXEC, 0);
        if (fd < 0) lc_kernel_exit(2);
        lc_kernel_exit(lc_kernel_flock((int32_t)fd, LOCK_EX) == 0 ? 0 : 1);
    }
    lc_time_sleep_milliseconds(50);
    int32_t status = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG), 0);   /* still waiting */
    TEST_ASSERT_EQ(lc_kernel_flock(second, LOCK_UN), 0);
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    TEST_ASSERT_EQ(status, 0);

    TEST_ASSERT_EQ(lc_kernel_flock(-1, LOCK_SH), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_flock(second, 0), -(lc_sysret)LC_ERR_INVAL);
    lc_kernel_close_file(second);
    lc_kernel_close_file(third);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, FLOCK_FILE, 0), 0);
}

/* ===== lc_kernel_fcntl: the commands that take an integer ===== */
static void test_fcntl_integer_commands(void) {
    int32_t fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(fds, 0), 0);

    /* The fd's flags */
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GETFD, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_SETFD, FD_CLOEXEC), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GETFD, 0), FD_CLOEXEC);

    /* The open's flags: the access mode, and O_NONBLOCK set and cleared */
    lc_sysret flags = lc_kernel_fcntl(fds[1], F_GETFL, 0);
    TEST_REQUIRE(flags >= 0);
    TEST_ASSERT_EQ(flags & O_ACCMODE, O_WRONLY);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GETFL, 0) & O_ACCMODE, O_RDONLY);
    TEST_ASSERT_EQ(flags & O_NONBLOCK, 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_SETFL, O_NONBLOCK), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GETFL, 0) & O_NONBLOCK, O_NONBLOCK);
    char byte;
    TEST_ASSERT_EQ(lc_kernel_read_bytes(fds[0], &byte, 1), -(lc_sysret)LC_ERR_AGAIN);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_SETFL, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GETFL, 0) & O_NONBLOCK, 0);

    /* Copies at the lowest free fd from the argument up, the second with
     * FD_CLOEXEC; the copy shares the open's flags but not the fd's. */
    lc_sysret copy = lc_kernel_fcntl(fds[1], F_DUPFD, 50);
    TEST_ASSERT(copy >= 50);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)copy, F_GETFD, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)copy, F_GETFL, 0), flags);
    lc_sysret copy_cloexec = lc_kernel_fcntl(fds[1], F_DUPFD_CLOEXEC, 60);
    TEST_ASSERT(copy_cloexec >= 60);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)copy_cloexec, F_GETFD, 0), FD_CLOEXEC);
    TEST_ASSERT_EQ(lc_kernel_write_bytes((int32_t)copy_cloexec, "z", 1), 1);
    TEST_ASSERT_EQ(lc_kernel_read_bytes(fds[0], &byte, 1), 1);
    TEST_ASSERT_EQ(byte, 'z');

    /* A pipe's capacity: a power of two pages, at least what was asked */
    TEST_ASSERT(lc_kernel_fcntl(fds[0], F_GETPIPE_SZ, 0) > 0);
    lc_sysret size = lc_kernel_fcntl(fds[0], F_SETPIPE_SZ, 3 * 4096);
    TEST_ASSERT(size >= 3 * 4096);
    TEST_ASSERT_EQ(size & (size - 1), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[1], F_GETPIPE_SZ, 0), size);

    /* An open to read and write, and the errors */
    lc_sysret memfd = lc_kernel_memfd_create("test_syscall_fcntl", MFD_CLOEXEC);
    TEST_REQUIRE(memfd >= 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)memfd, F_GETFL, 0) & O_ACCMODE, O_RDWR);
    TEST_ASSERT_EQ(lc_kernel_fcntl(-1, F_GETFD, 0), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], 9999, 0), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[0], F_GET_SEALS, 0), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fds[1], F_ADD_SEALS, F_SEAL_SEAL), -(lc_sysret)LC_ERR_INVAL);
}

/* ===== lc_kernel_fcntl_pointer: record locks =====
 *
 * The F_OFD_ locks of two opens of one file conflict in one process; the
 * locks of the process do not, but a child sees them, with the parent's
 * pid. Each passes an lc_flock, so its fields must be where the kernel
 * reads and writes them. */
#define RECORD_LOCK_FILE "build/test_syscall_record_lock"

static void test_fcntl_record_locks(void) {
    TEST_REQUIRE(fresh_file(RECORD_LOCK_FILE, "0123456789abcdefghij"));
    int32_t first = (int32_t)lc_kernel_open_file(RECORD_LOCK_FILE, O_RDWR | O_CLOEXEC, 0);
    int32_t second = (int32_t)lc_kernel_open_file(RECORD_LOCK_FILE, O_RDWR | O_CLOEXEC, 0);
    TEST_REQUIRE(first >= 0 && second >= 0);

    /* first write-locks the bytes from 4 on; second's read lock of 0 to 9
     * is in the way, and F_OFD_GETLK describes the lock that is */
    lc_flock lock = { .type = F_WRLCK, .whence = SEEK_SET, .start = 4, .length = 0 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(first, F_OFD_SETLK, &lock), 0);
    lc_flock read_lock = { .type = F_RDLCK, .whence = SEEK_SET, .start = 0, .length = 10 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_OFD_SETLK, &read_lock), -(lc_sysret)LC_ERR_AGAIN);
    lc_flock probe = { .type = F_RDLCK, .whence = SEEK_SET, .start = 0, .length = 10 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_OFD_GETLK, &probe), 0);
    TEST_ASSERT_EQ(probe.type, F_WRLCK);
    TEST_ASSERT_EQ(probe.whence, SEEK_SET);
    TEST_ASSERT_EQ(probe.start, 4);
    TEST_ASSERT_EQ(probe.length, 0);
    TEST_ASSERT_EQ(probe.pid, -1);

    /* Bytes 0 to 3 are free, and once first drops its lock, all are */
    read_lock.length = 4;
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_OFD_SETLK, &read_lock), 0);
    lock.type = F_UNLCK;
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(first, F_OFD_SETLK, &lock), 0);
    probe = (lc_flock){ .type = F_WRLCK, .whence = SEEK_SET, .start = 4, .length = 0 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_OFD_GETLK, &probe), 0);
    TEST_ASSERT_EQ(probe.type, F_UNLCK);
    read_lock.type = F_UNLCK;
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_OFD_SETLK, &read_lock), 0);

    /* The process's own locks: the second does not conflict with the first,
     * and the process sees none in its way */
    lock = (lc_flock){ .type = F_WRLCK, .whence = SEEK_SET, .start = 0, .length = 0 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(first, F_SETLK, &lock), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(second, F_SETLK, &lock), 0);
    probe = (lc_flock){ .type = F_WRLCK, .whence = SEEK_SET, .start = 7, .length = 1 };
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(first, F_GETLK, &probe), 0);
    TEST_ASSERT_EQ(probe.type, F_UNLCK);

    /* A child is another process: the lock is in its way, and is the
     * parent's. It reports what F_GETLK gave through its exit status. */
    int32_t parent = lc_kernel_get_process_id();
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_flock seen = { .type = F_RDLCK, .whence = SEEK_SET, .start = 7, .length = 1 };
        if (lc_kernel_fcntl_pointer(first, F_GETLK, &seen) != 0) lc_kernel_exit(1);
        if (seen.type != F_WRLCK || seen.start != 0 || seen.length != 0) lc_kernel_exit(2);
        if (seen.pid != parent) lc_kernel_exit(3);
        lc_flock mine = { .type = F_RDLCK, .whence = SEEK_SET, .start = 7, .length = 1 };
        lc_kernel_exit(lc_kernel_fcntl_pointer(first, F_SETLK, &mine) == -LC_ERR_AGAIN ? 0 : 4);
    }
    int32_t status = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    TEST_ASSERT_EQ(status, 0);

    /* Any close of the file by the process drops its locks */
    lc_kernel_close_file(second);
    pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_flock seen = { .type = F_WRLCK, .whence = SEEK_SET, .start = 0, .length = 0 };
        if (lc_kernel_fcntl_pointer(first, F_GETLK, &seen) != 0) lc_kernel_exit(1);
        lc_kernel_exit(seen.type == F_UNLCK ? 0 : 2);
    }
    status = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    TEST_ASSERT_EQ(status, 0);

    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(-1, F_OFD_GETLK, &probe), -(lc_sysret)LC_ERR_BADF);
    probe.pid = 1;   /* the F_OFD_ commands take only pid 0 */
    TEST_ASSERT_EQ(lc_kernel_fcntl_pointer(first, F_OFD_GETLK, &probe), -(lc_sysret)LC_ERR_INVAL);
    lc_kernel_close_file(first);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, RECORD_LOCK_FILE, 0), 0);
}

/* ===== lc_kernel_memfd_create: seals =====
 *
 * A memfd sealed with F_SEAL_WRITE refuses a write and a mapping that could
 * write, and keeps what it held; the seal cannot be added while such a
 * mapping is there. One made without MFD_ALLOW_SEALING starts with
 * F_SEAL_SEAL, and F_SEAL_SEAL forbids more seals. */
static void test_memfd_seal_write_refuses_write(void) {
    lc_sysret fd = lc_kernel_memfd_create("test_syscall_seal", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    TEST_REQUIRE(fd >= 0);
    int32_t memfd = (int32_t)fd;
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GETFD, 0), FD_CLOEXEC);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GET_SEALS, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_write_bytes(memfd, "sealed", 6), 6);

    void *shared = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0);
    TEST_REQUIRE(shared != MAP_FAILED);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_ADD_SEALS, F_SEAL_WRITE), -(lc_sysret)LC_ERR_BUSY);
    TEST_ASSERT_EQ(lc_kernel_unmap_memory(shared, 4096), 0);

    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_ADD_SEALS, F_SEAL_WRITE), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GET_SEALS, 0), F_SEAL_WRITE);
    TEST_ASSERT_EQ(lc_kernel_write_bytes(memfd, "more", 4), -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_seek_position(memfd, 0, SEEK_SET), 0);
    TEST_ASSERT_EQ(lc_kernel_write_bytes(memfd, "X", 1), -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT(lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0) == MAP_FAILED);
    char text[8];
    TEST_ASSERT_EQ(lc_kernel_read_bytes(memfd, text, sizeof text), 6);
    TEST_ASSERT_STR_EQ(text, 6, "sealed", 6);
    void *readable = lc_kernel_map_memory(NULL, 4096, PROT_READ, MAP_SHARED, memfd, 0);
    TEST_ASSERT(readable != MAP_FAILED);

    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_ADD_SEALS, F_SEAL_SEAL), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_ADD_SEALS, F_SEAL_GROW), -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GET_SEALS, 0), F_SEAL_WRITE | F_SEAL_SEAL);

    lc_sysret plain = lc_kernel_memfd_create("test_syscall_plain", 0);
    TEST_REQUIRE(plain >= 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)plain, F_GETFD, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)plain, F_GET_SEALS, 0), F_SEAL_SEAL);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)plain, F_ADD_SEALS, F_SEAL_WRITE), -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_write_bytes((int32_t)plain, "free", 4), 4);

    TEST_ASSERT_EQ(lc_kernel_memfd_create("test_syscall_bad", 0x80000000u), -(lc_sysret)LC_ERR_INVAL);
}

/* ===== lc_kernel_memfd_create: MFD_NOEXEC_SEAL and MFD_EXEC (Linux 6.3) =====
 *
 * A memfd of MFD_NOEXEC_SEAL has mode 0666 and F_SEAL_EXEC, which keeps
 * lc_kernel_fchmod from setting an execute bit but not from changing the
 * others; one of MFD_EXEC has mode 0777. A kernel before 6.3 refuses both
 * flags, which the test then checks instead. */
static void test_memfd_exec_flags(void) {
    lc_sysret noexec = lc_kernel_memfd_create("test_syscall_noexec", MFD_CLOEXEC | MFD_NOEXEC_SEAL);
    if (noexec == -LC_ERR_INVAL) {
        _test_print_text("  MFD_NOEXEC_SEAL = -EINVAL: a kernel before 6.3\n");
        TEST_ASSERT_EQ(lc_kernel_memfd_create("test_syscall_exec", MFD_CLOEXEC | MFD_EXEC),
                       -(lc_sysret)LC_ERR_INVAL);
        return;
    }
    TEST_REQUIRE(noexec >= 0);
    int32_t fd = (int32_t)noexec;
    TEST_ASSERT_EQ(lc_kernel_fcntl(fd, F_GET_SEALS, 0), F_SEAL_EXEC);
    TEST_ASSERT_EQ(fd_mode(fd), 0666);
    TEST_ASSERT_EQ(lc_kernel_fchmod(fd, 0755), -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_fchmod(fd, 0600), 0);
    TEST_ASSERT_EQ(fd_mode(fd), 0600);
    TEST_ASSERT_EQ(lc_kernel_fcntl(fd, F_ADD_SEALS, F_SEAL_GROW), 0);   /* no F_SEAL_SEAL */

    lc_sysret exec = lc_kernel_memfd_create("test_syscall_exec", MFD_CLOEXEC | MFD_EXEC);
    if (exec == -LC_ERR_ACCES) {
        _test_print_text("  MFD_EXEC = -EACCES: vm.memfd_noexec is 2\n");
    } else {
        TEST_REQUIRE(exec >= 0);
        TEST_ASSERT_EQ(fd_mode((int32_t)exec), 0777);
        TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)exec, F_GET_SEALS, 0), F_SEAL_SEAL);
    }
    TEST_ASSERT_EQ(lc_kernel_memfd_create("test_syscall_both", MFD_EXEC | MFD_NOEXEC_SEAL),
                   -(lc_sysret)LC_ERR_INVAL);
}

/* ===== lc_kernel_execveat: run a copy of this suite from a memfd =====
 *
 * The test copies the suite's own binary, a static program, which it opens
 * as /proc/self/exe, into a memfd of MFD_EXEC, seals it as lightbox seals
 * the copy of itself that it runs, and has a forked child run it with
 * execveat and AT_EMPTY_PATH. main runs nothing but checks argv[1] and the
 * environment the copy was given, and exits with MEMFD_EXEC_STATUS when
 * both are those of the call. The memfd stays open across the exec, without
 * FD_CLOEXEC: under qemu-user, binfmt_misc hands the aarch64 copy to qemu,
 * which could not open it by an fd that closed at the exec (-ENOENT). Where
 * no binfmt_misc handler takes an aarch64 binary, as under qemu-user on a
 * machine without one, execveat gives -ENOEXEC and the test skips; CI's
 * qemu job has one, so the test runs there. */
#define MEMFD_EXEC_MODE    "--exit-from-memfd"
#define MEMFD_EXEC_MARK    "LIGHTC_TEST_SYSCALL_MEMFD=1"
#define MEMFD_EXEC_STATUS  42
#define MEMFD_EXEC_LINK    "build/test_syscall_exec_link"

/* main of the copy, whose argv[1] is MEMFD_EXEC_MODE: whether the
 * environment holds the call's mark */
static int memfd_exec_child(char **envp) {
    size_t mark_length = lc_string_length(MEMFD_EXEC_MARK);
    for (char **entry = envp; *entry != NULL; entry++)
        if (lc_string_equal(*entry, lc_string_length(*entry), MEMFD_EXEC_MARK, mark_length))
            return MEMFD_EXEC_STATUS;
    return 3;
}

static void test_execveat_memfd_copy(void) {
    lc_sysret self = lc_kernel_open_file("/proc/self/exe", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(self >= 0);
    lc_sysret copy = lc_kernel_memfd_create("test_syscall", MFD_ALLOW_SEALING | MFD_EXEC);
    if (copy == -LC_ERR_INVAL)   /* before Linux 6.3 */
        copy = lc_kernel_memfd_create("test_syscall", MFD_ALLOW_SEALING);
    if (copy == -LC_ERR_ACCES)
        TEST_SKIP("vm.memfd_noexec is 2, which forbids an executable memfd");
    TEST_REQUIRE(copy >= 0);
    int32_t memfd = (int32_t)copy;

    static uint8_t block[65536];
    size_t total = 0;
    for (;;) {
        lc_sysret n = lc_kernel_read_retry((int32_t)self, block, sizeof block);
        TEST_REQUIRE(n >= 0);
        if (n == 0) break;
        TEST_REQUIRE_EQ(lc_kernel_write_all(memfd, block, (size_t)n), n);
        total += (size_t)n;
    }
    lc_file_info info;
    TEST_REQUIRE_OK(lc_file_stat_fd((int32_t)self, &info));
    TEST_ASSERT_EQ(total, info.size);
    lc_kernel_close_file((int32_t)self);

    uint64_t seals = F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL;
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_ADD_SEALS, seals), 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GET_SEALS, 0), (lc_sysret)seals);
    TEST_ASSERT_EQ(lc_kernel_fcntl(memfd, F_GETFD, 0), 0);

    char *argv[] = { "test_syscall", MEMFD_EXEC_MODE, NULL };
    char *envp[] = { MEMFD_EXEC_MARK, NULL };
    /* Refused before anything runs: no fd, and "" without AT_EMPTY_PATH */
    TEST_ASSERT_EQ(lc_kernel_execveat(-1, "", argv, envp, AT_EMPTY_PATH), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_execveat(memfd, "", argv, envp, 0), -(lc_sysret)LC_ERR_NOENT);
    (void)lc_kernel_unlinkat(AT_FDCWD, MEMFD_EXEC_LINK, 0);
    TEST_ASSERT_EQ(lc_kernel_symlinkat("test_syscall", AT_FDCWD, MEMFD_EXEC_LINK), 0);
    TEST_ASSERT_EQ(lc_kernel_execveat(AT_FDCWD, MEMFD_EXEC_LINK, argv, envp, AT_SYMLINK_NOFOLLOW),
                   -(lc_sysret)LC_ERR_LOOP);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, MEMFD_EXEC_LINK, 0), 0);

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_sysret ret = lc_kernel_execveat(memfd, "", argv, envp, AT_EMPTY_PATH);
        if (ret == -LC_ERR_NOEXEC) lc_kernel_exit(CHILD_SKIPPED);
        _test_print_text("  lc_kernel_execveat(memfd, \"\", ..., AT_EMPTY_PATH) = ");
        lc_print_signed(TEST_FD, ret);
        lc_print_newline(TEST_FD);
        lc_kernel_exit(127);
    }
    int32_t status = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    if (status == CHILD_SKIPPED << 8)
        TEST_SKIP("execveat of the suite's copy = -8 (ENOEXEC): no binfmt_misc handler "
                  "for this arch, as under qemu-user without one");
    TEST_ASSERT_EQ(status, MEMFD_EXEC_STATUS << 8);
    lc_kernel_close_file(memfd);
}

/* ===== lc_kernel_umask and lc_kernel_fchmod =====
 *
 * umask gives back the mask it had and takes its bits out of a new file's
 * mode; fchmod sets the mode of what an fd holds, but not through an O_PATH
 * fd, which only holds the file. */
#define MODE_FILE "build/test_syscall_mode"

static void test_fchmod_and_umask(void) {
    (void)lc_kernel_umask(022);
    TEST_ASSERT_EQ(lc_kernel_umask(077), 022);
    TEST_ASSERT_EQ(lc_kernel_umask(0777 | 07000), 077);   /* only 0777 is kept */
    TEST_ASSERT_EQ(lc_kernel_umask(027), 0777);

    (void)lc_kernel_unlinkat(AT_FDCWD, MODE_FILE, 0);
    lc_sysret fd = lc_kernel_open_file(MODE_FILE, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(fd_mode((int32_t)fd), 0640);

    TEST_ASSERT_EQ(lc_kernel_fchmod((int32_t)fd, 0604), 0);
    TEST_ASSERT_EQ(fd_mode((int32_t)fd), 0604);
    TEST_ASSERT_EQ(lc_kernel_fchmod((int32_t)fd, S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP), 0);
    TEST_ASSERT_EQ(fd_mode((int32_t)fd), 0740);
    TEST_ASSERT_EQ(lc_kernel_fchmod(-1, 0600), -(lc_sysret)LC_ERR_BADF);

    lc_sysret path_fd = lc_kernel_open_file(MODE_FILE, O_PATH | O_CLOEXEC, 0);
    TEST_REQUIRE(path_fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_fchmod((int32_t)path_fd, 0600), -(lc_sysret)LC_ERR_BADF);
    char byte;
    TEST_ASSERT_EQ(lc_kernel_read_bytes((int32_t)path_fd, &byte, 1), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(fd_mode((int32_t)path_fd), 0740);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)path_fd, F_GETFL, 0) & O_PATH, O_PATH);

    lc_kernel_close_file((int32_t)path_fd);
    lc_kernel_close_file((int32_t)fd);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, MODE_FILE, 0), 0);
}

/* ===== lc_kernel_fchdir =====
 *
 * A directory's O_PATH fd becomes the current directory, from which a
 * relative path then resolves; an fd of another file gives -ENOTDIR. */
#define FCHDIR_DIR    "build/test_syscall_fchdir"
#define FCHDIR_MARKER FCHDIR_DIR "/marker"

static void test_fchdir(void) {
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, FCHDIR_DIR, 0755);
    TEST_ASSERT(made == 0 || made == -LC_ERR_EXIST);
    TEST_REQUIRE(fresh_file(FCHDIR_MARKER, "here"));
    lc_sysret back = lc_kernel_open_file(".", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    lc_sysret dir = lc_kernel_open_file(FCHDIR_DIR, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    lc_sysret file = lc_kernel_open_file(FCHDIR_MARKER, O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(back >= 0 && dir >= 0 && file >= 0);

    TEST_ASSERT_EQ(lc_kernel_fchdir((int32_t)dir), 0);
    lc_sysret marker = lc_kernel_open_file("marker", O_RDONLY | O_CLOEXEC, 0);
    TEST_ASSERT(marker >= 0);
    if (marker >= 0) lc_kernel_close_file((int32_t)marker);
    TEST_ASSERT_EQ(lc_kernel_fchdir((int32_t)file), -(lc_sysret)LC_ERR_NOTDIR);
    TEST_ASSERT_EQ(lc_kernel_fchdir(-1), -(lc_sysret)LC_ERR_BADF);

    TEST_ASSERT_EQ(lc_kernel_fchdir((int32_t)back), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, FCHDIR_MARKER, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, FCHDIR_DIR, AT_REMOVEDIR), 0);
}

/* ===== lc_kernel_chroot: -EPERM without CAP_SYS_CHROOT =====
 *
 * A process outside a user namespace of its own, not root, has no
 * CAP_SYS_CHROOT. The path is looked up before the capability is checked,
 * so a missing directory gives -ENOENT and a file -ENOTDIR first. */
static void test_chroot_needs_privilege(void) {
    lc_sysret ret = lc_kernel_chroot("/");
    if (lc_kernel_getuid() == 0)
        TEST_ASSERT(ret == 0 || ret == -LC_ERR_PERM);
    else
        TEST_ASSERT_EQ(ret, -(lc_sysret)LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_chroot("/nonexistent-lightc"), -(lc_sysret)LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_kernel_chroot("/proc/self/exe"), -(lc_sysret)LC_ERR_NOTDIR);
}

/* ===== lc_kernel_chroot in a user namespace =====
 *
 * The first process of a new user namespace has CAP_SYS_CHROOT there. It
 * does what lightbox does: lc_kernel_fchdir to the new root,
 * lc_kernel_chroot("."), then lc_kernel_chdir("/"). Then "/" is the
 * directory, ".." does not leave it, and what is outside it is not found.
 * Where a user namespace cannot be made, as under qemu-user, whose threads
 * keep unshare(CLONE_NEWUSER) from working, or where AppArmor gives it no
 * capabilities, the test skips, as test_mount_tmpfs does. */
#define CHROOT_DIR    "build/test_syscall_chroot"
#define CHROOT_MARKER CHROOT_DIR "/inside"

static void test_chroot_in_user_namespace(void) {
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, CHROOT_DIR, 0755);
    TEST_ASSERT(made == 0 || made == -LC_ERR_EXIST);
    TEST_REQUIRE(fresh_file(CHROOT_MARKER, "inside"));
    lc_sysret build = lc_kernel_open_file("build", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    lc_sysret root = lc_kernel_open_file(CHROOT_DIR, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(build >= 0 && root >= 0);

    lc_sysret ret = lc_kernel_unshare(CLONE_NEWUSER);
    if (ret < 0) {
        TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, CHROOT_MARKER, 0), 0);
        TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, CHROOT_DIR, AT_REMOVEDIR), 0);
        TEST_SKIP("user namespaces not available: unshare(CLONE_NEWUSER) failed");
    }
    TEST_ASSERT_EQ(lc_kernel_fchdir((int32_t)root), 0);
    ret = lc_kernel_chroot(".");
    if (ret == -LC_ERR_PERM && apparmor_restricts_userns()) {
        TEST_ASSERT_EQ(lc_kernel_unlinkat((int32_t)build, "test_syscall_chroot/inside", 0), 0);
        TEST_ASSERT_EQ(lc_kernel_unlinkat((int32_t)build, "test_syscall_chroot", AT_REMOVEDIR), 0);
        TEST_SKIP("chroot denied in the user namespace (-1), "
                  "kernel.apparmor_restrict_unprivileged_userns=1");
    }
    TEST_ASSERT_EQ(ret, 0);
    TEST_ASSERT_EQ(lc_kernel_chdir("/"), 0);

    char text[8];
    lc_sysret fd = lc_kernel_open_file("/inside", O_RDONLY | O_CLOEXEC, 0);
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) {
        TEST_ASSERT_EQ(lc_kernel_read_bytes((int32_t)fd, text, sizeof text), 6);
        TEST_ASSERT_STR_EQ(text, 6, "inside", 6);
        lc_kernel_close_file((int32_t)fd);
    }
    TEST_ASSERT_EQ(lc_kernel_faccessat2(AT_FDCWD, "/../../inside", F_OK, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_faccessat2(AT_FDCWD, "/build", F_OK, 0), -(lc_sysret)LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_kernel_faccessat2(AT_FDCWD, "/proc", F_OK, 0), -(lc_sysret)LC_ERR_NOENT);

    /* An fd opened before still reaches outside: the directory goes so. */
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, "/inside", 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat((int32_t)build, "test_syscall_chroot", AT_REMOVEDIR), 0);
}

/* ===== lc_kernel_linkat =====
 *
 * A second name for a file; a symlink linked itself, or its target with
 * AT_SYMLINK_FOLLOW; names relative to a directory's fd; and an O_TMPFILE
 * file, which has no name, named through /proc/self/fd. */
#define LINK_A        "build/test_syscall_link_a"
#define LINK_B        "build/test_syscall_link_b"
#define LINK_SYMLINK  "build/test_syscall_link_s"
#define LINK_OF_LINK  "build/test_syscall_link_c"
#define LINK_FOLLOWED "build/test_syscall_link_d"
#define LINK_AT       "build/test_syscall_link_e"
#define LINK_TMPFILE  "build/test_syscall_link_t"

static void test_linkat(void) {
    const char *const names[] = { LINK_B, LINK_SYMLINK, LINK_OF_LINK, LINK_FOLLOWED, LINK_AT, LINK_TMPFILE };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        (void)lc_kernel_unlinkat(AT_FDCWD, names[i], 0);
    TEST_REQUIRE(fresh_file(LINK_A, "linked"));
    lc_file_info a, other;
    TEST_REQUIRE_OK(lc_file_stat(LINK_A, &a));

    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_A, AT_FDCWD, LINK_B, 0), 0);
    TEST_ASSERT_OK(lc_file_stat(LINK_B, &other));
    TEST_ASSERT_EQ(other.inode, a.inode);
    TEST_ASSERT_EQ(other.links, 2);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_A, AT_FDCWD, LINK_B, 0), -(lc_sysret)LC_ERR_EXIST);

    /* A symlink gets the name itself, unless AT_SYMLINK_FOLLOW */
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("test_syscall_link_a", AT_FDCWD, LINK_SYMLINK), 0);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_SYMLINK, AT_FDCWD, LINK_OF_LINK, 0), 0);
    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, LINK_OF_LINK, AT_SYMLINK_NOFOLLOW, &other));
    TEST_ASSERT_EQ(other.type, LC_DT_LNK);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_SYMLINK, AT_FDCWD, LINK_FOLLOWED, AT_SYMLINK_FOLLOW), 0);
    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, LINK_FOLLOWED, AT_SYMLINK_NOFOLLOW, &other));
    TEST_ASSERT_EQ(other.type, LC_DT_REG);
    TEST_ASSERT_EQ(other.inode, a.inode);

    /* Both names relative to a directory's fd */
    lc_sysret build = lc_kernel_open_file("build", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(build >= 0);
    TEST_ASSERT_EQ(lc_kernel_linkat((int32_t)build, "test_syscall_link_a", (int32_t)build,
                                    "test_syscall_link_e", 0), 0);
    TEST_ASSERT_OK(lc_file_stat(LINK_AT, &other));
    TEST_ASSERT_EQ(other.inode, a.inode);
    TEST_ASSERT_EQ(other.links, 4);

    /* An O_TMPFILE file has no name until linkat gives it one */
    lc_sysret tmp = lc_kernel_open_file("build", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    TEST_REQUIRE(tmp >= 0);
    TEST_ASSERT_EQ(lc_kernel_write_bytes((int32_t)tmp, "unnamed", 7), 7);
    char proc_path[64] = "/proc/self/fd/";
    decimal_text(proc_path + lc_string_length(proc_path), (uint64_t)tmp);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, proc_path, AT_FDCWD, LINK_TMPFILE, AT_SYMLINK_FOLLOW), 0);
    uint8_t *data = NULL;
    size_t size = 0;
    TEST_ASSERT_OK(lc_file_read_all(LINK_TMPFILE, &data, &size));
    TEST_ASSERT_STR_EQ((const char *)data, size, "unnamed", 7);
    lc_kernel_close_file((int32_t)tmp);

    TEST_ASSERT_EQ(lc_kernel_linkat(-1, "x", AT_FDCWD, "y", 0), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_A, -1, "y", 0), -(lc_sysret)LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_linkat(AT_FDCWD, LINK_A, AT_FDCWD, LINK_B, 1), -(lc_sysret)LC_ERR_INVAL);

    lc_kernel_close_file((int32_t)build);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, LINK_A, 0), 0);
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, names[i], 0), 0);
}

/* ===== lc_kernel_utimensat =====
 *
 * The times of a memfd, a tmpfs file, which keeps nanoseconds, set exactly
 * through its fd, with path NULL and with "" and AT_EMPTY_PATH; UTIME_OMIT
 * and UTIME_NOW; times NULL; and a symlink's own times with
 * AT_SYMLINK_NOFOLLOW, by path, its target's left as they were. */
#define TIMES_FILE "build/test_syscall_times"
#define TIMES_LINK "build/test_syscall_times_link"

/* Whether *t is within a second of the span from *before to *after. */
static bool time_near(const lc_file_time *t, const lc_timespec *before, const lc_timespec *after) {
    return t->seconds >= before->seconds - 1 && t->seconds <= after->seconds + 1;
}

static void test_utimensat(void) {
    lc_sysret fd = lc_kernel_memfd_create("test_syscall_times", MFD_CLOEXEC);
    TEST_REQUIRE(fd >= 0);
    int32_t memfd = (int32_t)fd;
    lc_file_info info;

    lc_timespec times[2] = { { 1000000000, 123456789 }, { 1500000000, 987654321 } };
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, NULL, times, 0), 0);
    TEST_REQUIRE_OK(lc_file_stat_fd(memfd, &info));
    TEST_ASSERT_EQ(info.accessed.seconds, 1000000000);
    TEST_ASSERT_EQ(info.accessed.nanoseconds, 123456789);
    TEST_ASSERT_EQ(info.modified.seconds, 1500000000);
    TEST_ASSERT_EQ(info.modified.nanoseconds, 987654321);

    lc_timespec others[2] = { { 1100000000, 5 }, { 1600000000, 6 } };
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, "", others, AT_EMPTY_PATH), 0);
    TEST_REQUIRE_OK(lc_file_stat_fd(memfd, &info));
    TEST_ASSERT_EQ(info.accessed.seconds, 1100000000);
    TEST_ASSERT_EQ(info.accessed.nanoseconds, 5);
    TEST_ASSERT_EQ(info.modified.seconds, 1600000000);
    TEST_ASSERT_EQ(info.modified.nanoseconds, 6);

    /* UTIME_OMIT keeps the access time; UTIME_NOW sets the modification time */
    lc_timespec before, after;
    TEST_REQUIRE_EQ(lc_kernel_get_clock(LC_CLOCK_REALTIME, &before), 0);
    lc_timespec omit_now[2] = { { 0, UTIME_OMIT }, { 0, UTIME_NOW } };
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, NULL, omit_now, 0), 0);
    TEST_REQUIRE_EQ(lc_kernel_get_clock(LC_CLOCK_REALTIME, &after), 0);
    TEST_REQUIRE_OK(lc_file_stat_fd(memfd, &info));
    TEST_ASSERT_EQ(info.accessed.seconds, 1100000000);
    TEST_ASSERT_EQ(info.accessed.nanoseconds, 5);
    TEST_ASSERT(time_near(&info.modified, &before, &after));

    /* times NULL: both now */
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, NULL, times, 0), 0);
    TEST_REQUIRE_EQ(lc_kernel_get_clock(LC_CLOCK_REALTIME, &before), 0);
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, NULL, NULL, 0), 0);
    TEST_REQUIRE_EQ(lc_kernel_get_clock(LC_CLOCK_REALTIME, &after), 0);
    TEST_REQUIRE_OK(lc_file_stat_fd(memfd, &info));
    TEST_ASSERT(time_near(&info.accessed, &before, &after));
    TEST_ASSERT(time_near(&info.modified, &before, &after));

    /* By path, and a symlink's own times. Only the seconds are compared, as
     * a filesystem may keep less than nanoseconds. */
    TEST_REQUIRE(fresh_file(TIMES_FILE, "times"));
    (void)lc_kernel_unlinkat(AT_FDCWD, TIMES_LINK, 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("test_syscall_times", AT_FDCWD, TIMES_LINK), 0);
    TEST_ASSERT_EQ(lc_kernel_utimensat(AT_FDCWD, TIMES_FILE, times, 0), 0);
    lc_timespec link_times[2] = { { 1200000000, 0 }, { 1700000000, 0 } };
    TEST_ASSERT_EQ(lc_kernel_utimensat(AT_FDCWD, TIMES_LINK, link_times, AT_SYMLINK_NOFOLLOW), 0);
    TEST_ASSERT_OK(lc_file_stat_at(AT_FDCWD, TIMES_LINK, AT_SYMLINK_NOFOLLOW, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_LNK);
    TEST_ASSERT_EQ(info.accessed.seconds, 1200000000);
    TEST_ASSERT_EQ(info.modified.seconds, 1700000000);
    TEST_ASSERT_OK(lc_file_stat(TIMES_FILE, &info));
    TEST_ASSERT_EQ(info.accessed.seconds, 1000000000);
    TEST_ASSERT_EQ(info.modified.seconds, 1500000000);

    TEST_ASSERT_EQ(lc_kernel_utimensat(-1, "x", NULL, 0), -(lc_sysret)LC_ERR_BADF);
    lc_timespec bad[2] = { { 0, 1000000000 }, { 0, 0 } };
    TEST_ASSERT_EQ(lc_kernel_utimensat(memfd, NULL, bad, 0), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_utimensat(AT_FDCWD, TIMES_FILE, NULL, 0x1), -(lc_sysret)LC_ERR_INVAL);
    lc_kernel_close_file(memfd);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, TIMES_LINK, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, TIMES_FILE, 0), 0);
}

/* ===== lc_kernel_statfs and lc_kernel_fstatfs =====
 *
 * /proc is a proc filesystem, and an O_PATH fd of it gives the same; a
 * memfd's file is on tmpfs; /sys/fs/cgroup holds cgroup v2, or with cgroup
 * v1 a tmpfs of hierarchies. The magic numbers of proc and tmpfs are the
 * kernel's (<linux/magic.h>). */
#define TEST_PROC_SUPER_MAGIC  0x9fa0
#define TEST_TMPFS_MAGIC       0x01021994

static void test_statfs(void) {
    lc_statfs proc;
    lc_bytes_fill(&proc, 0xff, sizeof proc);
    TEST_ASSERT_EQ(lc_kernel_statfs("/proc", &proc), 0);
    TEST_ASSERT_EQ(proc.type, TEST_PROC_SUPER_MAGIC);
    TEST_ASSERT_EQ(proc.flags & ST_VALID, ST_VALID);
    TEST_ASSERT_EQ(proc.name_max, 255);
    TEST_ASSERT(proc.block_size > 0 && proc.block_size <= 1 << 20);

    lc_sysret fd = lc_kernel_open_file("/proc", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    lc_statfs same;
    TEST_ASSERT_EQ(lc_kernel_fstatfs((int32_t)fd, &same), 0);
    TEST_ASSERT_EQ(same.type, proc.type);
    TEST_ASSERT_EQ(same.fsid[0], proc.fsid[0]);
    TEST_ASSERT_EQ(same.fsid[1], proc.fsid[1]);
    TEST_ASSERT_EQ(same.flags, proc.flags);
    lc_kernel_close_file((int32_t)fd);

    lc_sysret memfd = lc_kernel_memfd_create("test_syscall_statfs", MFD_CLOEXEC);
    TEST_REQUIRE(memfd >= 0);
    lc_statfs memory;
    TEST_ASSERT_EQ(lc_kernel_fstatfs((int32_t)memfd, &memory), 0);
    TEST_ASSERT_EQ(memory.type, TEST_TMPFS_MAGIC);
    TEST_ASSERT_EQ(memory.flags & ST_VALID, ST_VALID);
    lc_kernel_close_file((int32_t)memfd);

    lc_statfs cgroup;
    lc_sysret ret = lc_kernel_statfs("/sys/fs/cgroup", &cgroup);
    if (ret == -LC_ERR_NOENT) {
        _test_print_text("  no /sys/fs/cgroup: the cgroup filesystems are not looked at\n");
    } else {
        TEST_ASSERT_EQ(ret, 0);
        if (cgroup.type == TEST_TMPFS_MAGIC) {   /* cgroup v1: a hierarchy in each directory */
            lc_statfs hierarchy;
            bool v1 = lc_kernel_statfs("/sys/fs/cgroup/systemd", &hierarchy) == 0 &&
                      hierarchy.type == CGROUP_SUPER_MAGIC;
            bool unified = lc_kernel_statfs("/sys/fs/cgroup/unified", &hierarchy) == 0 &&
                           hierarchy.type == CGROUP2_SUPER_MAGIC;
            TEST_ASSERT(v1 || unified);
        } else {
            TEST_ASSERT_EQ(cgroup.type, CGROUP2_SUPER_MAGIC);
        }
    }

    TEST_ASSERT_EQ(lc_kernel_statfs("/nonexistent-lightc", &cgroup), -(lc_sysret)LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_kernel_fstatfs(-1, &cgroup), -(lc_sysret)LC_ERR_BADF);
}

/* ===== lc_statfs's flags, of tmpfs mounts in a user namespace =====
 *
 * The first process of new user and mount namespaces mounts a tmpfs with
 * each set of mount flags lightbox reads back, and statfs gives the ST_*
 * bits of each: MS_RDONLY, MS_NOSUID, MS_NODEV, MS_NOEXEC and MS_NOATIME;
 * MS_NODIRATIME with MS_STRICTATIME, which drops the relatime a mount
 * gets by default; MS_RELATIME; and no flag. Where the namespaces cannot be
 * made, the test skips, as test_chroot_in_user_namespace does. */
#define STATFS_DIR "build/test_syscall_statfs"

static void test_statfs_flags_of_mounts(void) {
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, STATFS_DIR, 0755);
    TEST_ASSERT(made == 0 || made == -LC_ERR_EXIST);
    lc_sysret ret = lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWNS);
    if (ret < 0) {
        TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, STATFS_DIR, AT_REMOVEDIR), 0);
        TEST_SKIP("user namespaces not available: unshare(CLONE_NEWUSER | CLONE_NEWNS) failed");
    }

    static const struct { uint64_t mount; uint64_t statfs; } cases[] = {
        { MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOATIME,
          ST_RDONLY | ST_NOSUID | ST_NODEV | ST_NOEXEC | ST_NOATIME },
        { MS_NODIRATIME | MS_STRICTATIME, ST_NODIRATIME },
        { MS_RELATIME, ST_RELATIME },
        { 0, ST_RELATIME },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        ret = lc_kernel_mount("tmpfs", STATFS_DIR, "tmpfs", cases[i].mount, NULL);
        if (i == 0 && ret == -LC_ERR_PERM && apparmor_restricts_userns()) {
            TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, STATFS_DIR, AT_REMOVEDIR), 0);
            TEST_SKIP("mount denied in the user namespace (-1), "
                      "kernel.apparmor_restrict_unprivileged_userns=1");
        }
        TEST_ASSERT_EQ(ret, 0);
        lc_statfs info;
        TEST_ASSERT_EQ(lc_kernel_statfs(STATFS_DIR, &info), 0);
        TEST_ASSERT_EQ(info.type, TEST_TMPFS_MAGIC);
        TEST_ASSERT_EQ(info.flags, ST_VALID | cases[i].statfs);
        TEST_ASSERT_EQ(lc_kernel_umount(STATFS_DIR, 0), 0);
    }
    TEST_ASSERT_EQ(lc_kernel_unlinkat(AT_FDCWD, STATFS_DIR, AT_REMOVEDIR), 0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    /* The copy test_execveat_memfd_copy runs: it runs no test. */
    if (argc == 2 && lc_string_equal(argv[1], lc_string_length(argv[1]),
                                     MEMFD_EXEC_MODE, lc_string_length(MEMFD_EXEC_MODE)))
        return memfd_exec_child(envp);
    test_init(argc, argv);

    TEST_RUN(test_mount_tmpfs);
    TEST_RUN(test_fchmodat_symlink_nofollow);
    TEST_RUN(test_clock_sleep);
    TEST_RUN(test_read_write_retry_eintr);
    TEST_RUN(test_flock_two_opens_conflict);
    TEST_RUN(test_fcntl_integer_commands);
    TEST_RUN(test_fcntl_record_locks);
    TEST_RUN(test_memfd_seal_write_refuses_write);
    TEST_RUN(test_memfd_exec_flags);
    TEST_RUN(test_execveat_memfd_copy);
    TEST_RUN(test_fchmod_and_umask);
    TEST_RUN(test_fchdir);
    TEST_RUN(test_chroot_needs_privilege);
    TEST_RUN(test_chroot_in_user_namespace);
    TEST_RUN(test_linkat);
    TEST_RUN(test_utimensat);
    TEST_RUN(test_statfs);
    TEST_RUN(test_statfs_flags_of_mounts);

    return test_main();
}
