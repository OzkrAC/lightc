/*
 * test_process — the pidfds and waits of <lightc/process.h>, and the
 * pidfd_open, pidfd_send_signal and waitid wrappers of <lightc/syscall.h>.
 * And the waits of <lightc/event.h> until a deadline, lc_wait_fd and
 * lc_poll, on pidfds above all, with the ppoll wrapper they make.
 *
 * Each test forks the children it waits for. A child that is to wait reads
 * a pipe that only the test's process holds open, so it exits as soon as
 * the test closes that pipe, or ends, also when a check failed first. A
 * child that a signal kills is made not dumpable first, so that it dumps
 * no core whatever RLIMIT_CORE and kernel.core_pattern say, and gets an
 * RLIMIT_CORE of 0, for qemu-user. Only the test of core_dumped, which
 * compares it with the raw wait status of the same death, has a child
 * that may dump one, in a directory of its own beside the suite's binary,
 * which the test removes again.
 *
 * A seccomp filter stands in for a kernel without pidfds, or for a sandbox
 * that takes them, waitid, ppoll or the clock away, as in test_probe.
 * qemu-user runs no guest's filter, so there those four tests skip, as
 * ci/qemu-skips.txt counts.
 *
 * A test of a wait until a deadline checks that the wait ended at the
 * deadline or after it, never before, which the kernel holds to, and, of
 * one that is to end early, that it ended before a deadline seconds away,
 * so that no check depends on how fast a loaded machine runs.
 */

#include "test.h"
#include <lightc/event.h>
#include <lightc/io.h>
#include <lightc/probe.h>
#include <lightc/process.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

/* --- What the tests take from the UAPI headers --- */

#define TEST_SIGCONT         18      /* <asm/signal.h>, both arches */
#define TEST_SIGSTOP         19
#define PR_SET_DUMPABLE      4       /* <linux/prctl.h> */
#define PR_SET_NO_NEW_PRIVS  38
#define F_GETFD              1       /* <asm-generic/fcntl.h> */
#define F_GETFL              3
#define FD_CLOEXEC           1
#define ITIMER_REAL          0       /* <linux/time.h> */
#define RLIMIT_CORE          4       /* <asm-generic/resource.h>, both arches */
#define CLOCK_PROCESS_CPUTIME_ID 2

/* seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them */
#define SECCOMP_SET_MODE_FILTER  1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_ERRNO        0x00050000u
#define SECCOMP_RET_ALLOW        0x7fff0000u
#define BPF_LD_W_ABS             0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K                0x06    /* BPF_RET | BPF_K */

#if defined(__x86_64__)
#define AUDIT_ARCH_THIS 0xc000003eu
#elif defined(__aarch64__)
#define AUDIT_ARCH_THIS 0xc00000b7u
#endif

typedef struct {
    uint16_t code;
    uint8_t  jt;
    uint8_t  jf;
    uint32_t k;
} bpf_insn;

typedef struct {
    uint16_t        length;
    const bpf_insn *filter;
} bpf_program;

/* ===== Children ===== */

/* The write ends of the pipes that hold this process's waiting children.
 * Each child closes the ends of the others as it starts, so that this
 * process alone holds each. */
#define MAX_HELD 8
static int32_t held[MAX_HELD];
static int     held_count;

/* A child of this process that runs until released. */
typedef struct {
    int32_t pid;
    int32_t release;   /* close it to let the child exit with status 0 */
} waiting_child;

/* Close the fds of held[] in a new child. */
static void close_held(void) {
    for (int i = 0; i < held_count; i++) (void)lc_kernel_close_file(held[i]);
}

/* Fork a child that calls first(), unless it is NULL, then writes a byte
 * to the pipe *ready reads, unless ready is NULL, and waits until its
 * release is closed, to exit with status 0. The byte comes after first()
 * has done what it does, so a parent that has read it can count on that.
 * pid is -1 if the fork failed. */
static waiting_child fork_waiting_after(void (*first)(void), int32_t *ready) {
    waiting_child c = { -1, -1 };
    int32_t hold[2], told[2] = { -1, -1 };
    if (lc_kernel_create_pipe(hold, O_CLOEXEC) != 0) return c;
    if (ready && lc_kernel_create_pipe(told, O_CLOEXEC) != 0) {
        (void)lc_kernel_close_file(hold[0]);
        (void)lc_kernel_close_file(hold[1]);
        return c;
    }
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        (void)lc_kernel_close_file(hold[1]);
        close_held();
        if (first) first();
        if (ready) {
            (void)lc_kernel_close_file(told[0]);
            (void)lc_kernel_write_all(told[1], "r", 1);
            (void)lc_kernel_close_file(told[1]);
        }
        char byte;
        while (lc_kernel_read_bytes(hold[0], &byte, 1) == -LC_ERR_INTR) {
        }
        lc_kernel_exit(0);
    }
    (void)lc_kernel_close_file(hold[0]);
    if (ready) {
        (void)lc_kernel_close_file(told[1]);
        *ready = told[0];
    }
    if (pid < 0) {
        (void)lc_kernel_close_file(hold[1]);
        if (ready) (void)lc_kernel_close_file(told[0]);
        return c;
    }
    if (held_count < MAX_HELD) held[held_count++] = hold[1];
    c.pid = (int32_t)pid;
    c.release = hold[1];
    return c;
}

static waiting_child fork_waiting(void) {
    return fork_waiting_after(NULL, NULL);
}

/* Let the child go on, to exit with status 0. */
static void release(waiting_child *c) {
    for (int i = 0; i < held_count; i++) {
        if (held[i] == c->release) {
            held[i] = held[--held_count];
            break;
        }
    }
    if (c->release >= 0) (void)lc_kernel_close_file(c->release);
    c->release = -1;
}

/* Read the byte the child writes when it is ready: true if it came. */
static bool await_ready(int32_t ready) {
    char byte = 0;
    lc_sysret n = lc_kernel_read_retry(ready, &byte, 1);
    (void)lc_kernel_close_file(ready);
    return n == 1 && byte == 'r';
}

/* Fork a child that exits at once with status code. */
static int32_t fork_exit(int32_t code) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        close_held();
        lc_kernel_exit(code);
    }
    return (int32_t)pid;
}

/* Fork a child that kills itself with signal, as its default action does,
 * dumpable or not. A dumpable one runs in dir, unless it is NULL, where a
 * core_pattern that names a file puts its core. One that is not dumpable
 * also gets an RLIMIT_CORE of 0, as qemu-user 8.2 writes a core of its own
 * for the guest and heeds only that. */
static int32_t fork_die(int32_t signal, bool dumpable, const char *dir) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        close_held();
        if (!dumpable) {
            uint64_t none[2] = { 0, 0 };   /* struct rlimit: no core at all */
            (void)lc_syscall4(SYS_prlimit64, 0, RLIMIT_CORE, (int64_t)none, 0);
        }
        (void)lc_kernel_prctl(PR_SET_DUMPABLE, dumpable ? 1 : 0, 0, 0, 0);
        if (dir) (void)lc_kernel_chdir(dir);
        (void)lc_kernel_reset_signal(signal);
        uint64_t none = 0;
        (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &none, NULL);
        (void)lc_kernel_send_signal(lc_kernel_get_process_id(), signal);
        lc_kernel_exit(100);
    }
    return (int32_t)pid;
}

/* A pidfd of pid, or -1. */
static int32_t pidfd_of(int32_t pid) {
    lc_result fd = lc_pidfd_open(pid, 0);
    TEST_ASSERT_OK(fd);
    return lc_is_ok(fd) ? (int32_t)fd.value : -1;
}

/* Check that *s says the child exited with status code. */
static void expect_exited(const lc_wait_status *s, int32_t code) {
    TEST_ASSERT_EQ(s->state, LC_CHILD_EXITED);
    TEST_ASSERT_EQ(s->code, code);
    TEST_ASSERT_EQ(s->signal, 0);
    TEST_ASSERT_EQ(s->core_dumped, false);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(s), code);
}

/* Check that *s says signal killed the child, without a core. */
static void expect_killed(const lc_wait_status *s, int32_t signal) {
    TEST_ASSERT_EQ(s->state, LC_CHILD_KILLED);
    TEST_ASSERT_EQ(s->code, 0);
    TEST_ASSERT_EQ(s->signal, signal);
    TEST_ASSERT_EQ(s->core_dumped, false);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(s), 128 + signal);
}

/* ===== lc_pidfd_open ===== */

/* A pidfd is close-on-exec, and LC_PIDFD_NONBLOCK makes it non-blocking. */
static void test_pidfd_open_flags(void) {
    int32_t self = lc_kernel_get_process_id();
    lc_result plain = lc_pidfd_open(self, 0);
    TEST_REQUIRE_OK(plain);
    int32_t fd = (int32_t)plain.value;
    TEST_ASSERT_EQ(lc_syscall3(SYS_fcntl, fd, F_GETFD, 0), (lc_sysret)FD_CLOEXEC);
    TEST_ASSERT_EQ(lc_syscall3(SYS_fcntl, fd, F_GETFL, 0) & O_NONBLOCK, (lc_sysret)0);
    (void)lc_kernel_close_file(fd);

    lc_result nonblocking = lc_pidfd_open(self, LC_PIDFD_NONBLOCK);
    TEST_REQUIRE_OK(nonblocking);
    fd = (int32_t)nonblocking.value;
    TEST_ASSERT_EQ(lc_syscall3(SYS_fcntl, fd, F_GETFD, 0), (lc_sysret)FD_CLOEXEC);
    TEST_ASSERT_EQ(lc_syscall3(SYS_fcntl, fd, F_GETFL, 0) & O_NONBLOCK, (lc_sysret)O_NONBLOCK);
    (void)lc_kernel_close_file(fd);

    /* The kernel wrapper gives the same fd, or -errno. */
    lc_sysret raw = lc_kernel_pidfd_open(self, PIDFD_NONBLOCK);
    TEST_ASSERT(raw >= 0);
    if (raw >= 0) (void)lc_kernel_close_file((int32_t)raw);
}

/* The kernel refuses a pid of 0 or less, a flag it has not, and a pid no
 * process has: INT32_MAX is above every pid_max. */
static void test_pidfd_open_errors(void) {
    TEST_ASSERT_EQ(lc_pidfd_open(0, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_pidfd_open(-1, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_pidfd_open(lc_kernel_get_process_id(), 1).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_pidfd_open(INT32_MAX, 0).error, LC_ERR_SRCH);
    TEST_ASSERT_EQ(lc_kernel_pidfd_open(INT32_MAX, 0), -(lc_sysret)LC_ERR_SRCH);
}

/* ===== lc_process_wait: reaping through a pidfd ===== */

/* A child's exit status comes back whole, from 0 to 255, and the wait
 * reaps the child: a second wait has no child to wait for, and the pid is
 * gone, so a signal through the pidfd finds no process. */
static void test_wait_decodes_exit_codes(void) {
    static const int32_t codes[] = { 0, 1, 42, 255 };
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        int32_t pid = fork_exit(codes[i]);
        TEST_REQUIRE(pid > 0);
        int32_t fd = pidfd_of(pid);
        TEST_REQUIRE(fd >= 0);
        lc_wait_status s = { LC_CHILD_RUNNING, -1, -1, true };
        lc_result r = lc_process_wait(fd, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)pid);
        expect_exited(&s, codes[i]);

        TEST_ASSERT_EQ(lc_process_wait(fd, 0, &s).error, LC_ERR_CHILD);
        TEST_ASSERT_EQ(lc_pidfd_send_signal(fd, 0).error, LC_ERR_SRCH);
        (void)lc_kernel_close_file(fd);
    }
}

/* An exit status above 255 keeps its low 8 bits, as the kernel keeps them. */
static void test_wait_keeps_the_low_byte_of_an_exit(void) {
    int32_t pid = fork_exit(256 + 7);
    TEST_REQUIRE(pid > 0);
    int32_t fd = pidfd_of(pid);
    TEST_REQUIRE(fd >= 0);
    lc_wait_status s;
    TEST_ASSERT_OK(lc_process_wait(fd, 0, &s));
    expect_exited(&s, 7);
    (void)lc_kernel_close_file(fd);
}

/* A signal's death: the signal, no core from a child that is not
 * dumpable, and the shell's 128 plus the signal. */
static void test_wait_decodes_a_signal_death(void) {
    static const int32_t signals[] = { LC_SIGABRT, LC_SIGSEGV, SIGKILL, LC_SIGUSR1 };
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; i++) {
        int32_t pid = fork_die(signals[i], false, NULL);
        TEST_REQUIRE(pid > 0);
        int32_t fd = pidfd_of(pid);
        TEST_REQUIRE(fd >= 0);
        lc_wait_status s = { LC_CHILD_RUNNING, -1, -1, true };
        lc_result r = lc_process_wait(fd, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)pid);
        expect_killed(&s, signals[i]);
        (void)lc_kernel_close_file(fd);
    }
}

/* Where the suite's binary is, with the name of the directory a dumpable
 * child dies in after it. */
static char core_dir[4096];

static bool find_core_dir(void) {
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, "/proc/self/exe", core_dir, sizeof core_dir - 64);
    if (n <= 0) return false;
    size_t dir = 0;
    for (size_t i = 0; i < (size_t)n; i++)
        if (core_dir[i] == '/') dir = i + 1;
    static const char name[] = "test_process_core";
    lc_bytes_copy(core_dir + dir, name, sizeof name);
    return true;
}

/* Remove dir and what is in it: a core, if the child dumped one there. */
static void remove_core_dir(void) {
    lc_directory d;
    if (lc_is_ok(lc_directory_open(&d, core_dir))) {
        lc_directory_entry e;
        char path[4096 + 256];
        size_t n = lc_string_length(core_dir);
        while (lc_directory_next(&d, &e)) {
            size_t m = lc_string_length(e.name);
            if ((m == 1 && e.name[0] == '.') || (m == 2 && e.name[0] == '.' && e.name[1] == '.')) continue;
            if (n + 1 + m + 1 > sizeof path) continue;
            lc_bytes_copy(path, core_dir, n);
            path[n] = '/';
            lc_bytes_copy(path + n + 1, e.name, m + 1);
            (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
        }
        lc_directory_close(&d);
    }
    (void)lc_kernel_unlinkat(AT_FDCWD, core_dir, AT_REMOVEDIR);
}

/*
 * Whether a death dumped core depends on the machine: on RLIMIT_CORE, and
 * on kernel.core_pattern, which can pipe the core to a program, as on
 * CI's runners, where every death dumps one. So a dumpable child dies of
 * SIGQUIT, whose default action dumps core, and core_dumped must agree
 * with the core bit of the raw wait status of the same death, which
 * wait4 gives after a wait that leaves the child waitable. Run with
 * ulimit -c unlimited and a core_pattern that names a file, the child does
 * dump one, in core_dir.
 */
static void test_core_dumped_agrees_with_the_raw_status(void) {
    TEST_REQUIRE(find_core_dir());
    remove_core_dir();
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, core_dir, 0700), (lc_sysret)0);
    int32_t pid = fork_die(LC_SIGQUIT, true, core_dir);
    TEST_ASSERT(pid > 0);
    int32_t fd = pid > 0 ? pidfd_of(pid) : -1;
    if (fd >= 0) {
        lc_wait_status s = { LC_CHILD_RUNNING, -1, -1, false };
        TEST_ASSERT_OK(lc_process_wait(fd, LC_WAIT_NOWAIT, &s));
        int32_t raw = -1;
        TEST_ASSERT_EQ(lc_kernel_wait_for_child(pid, &raw, 0), (lc_sysret)pid);
        TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
        TEST_ASSERT_EQ(s.signal, LC_SIGQUIT);
        TEST_ASSERT_EQ(raw & 0x7f, LC_SIGQUIT);
        TEST_ASSERT_EQ(s.core_dumped, (raw & 0x80) != 0);
        TEST_ASSERT_EQ(lc_wait_status_exit_code(&s), 128 + LC_SIGQUIT);
        _test_print_text(s.core_dumped ? "  the child dumped core\n" : "  the child dumped no core\n");
        (void)lc_kernel_close_file(fd);
    }
    remove_core_dir();
}

/* With LC_WAIT_NOWAIT the child stays waitable, and the next wait reports
 * the same; status may be NULL, to reap without looking. */
static void test_wait_nowait_leaves_the_child(void) {
    int32_t pid = fork_exit(9);
    TEST_REQUIRE(pid > 0);
    int32_t fd = pidfd_of(pid);
    TEST_REQUIRE(fd >= 0);
    lc_wait_status s;
    for (int i = 0; i < 2; i++) {
        lc_result r = lc_process_wait(fd, LC_WAIT_NOWAIT, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)pid);
        expect_exited(&s, 9);
    }
    lc_result r = lc_process_wait(fd, 0, NULL);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)pid);
    TEST_ASSERT_EQ(lc_process_wait(fd, 0, NULL).error, LC_ERR_CHILD);
    (void)lc_kernel_close_file(fd);
}

/* LC_WAIT_NOHANG reports a child that has not changed state as running,
 * with value 0, and reaps nothing; a non-blocking pidfd gives LC_ERR_AGAIN
 * instead of waiting; then the child ends and is reaped. */
static void test_wait_nohang_and_nonblocking(void) {
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    lc_result opened = lc_pidfd_open(c.pid, LC_PIDFD_NONBLOCK);
    TEST_ASSERT_OK(opened);
    int32_t fd = lc_is_ok(opened) ? (int32_t)opened.value : -1;
    if (fd >= 0) {
        lc_wait_status s = { LC_CHILD_KILLED, -1, -1, true };
        lc_result r = lc_process_wait(fd, LC_WAIT_NOHANG, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)0);
        TEST_ASSERT_EQ(s.state, LC_CHILD_RUNNING);
        TEST_ASSERT_EQ(s.code, 0);
        TEST_ASSERT_EQ(s.signal, 0);
        TEST_ASSERT_EQ(s.core_dumped, false);
        TEST_ASSERT_EQ(lc_wait_status_exit_code(&s), -1);
        TEST_ASSERT_EQ(lc_process_wait(fd, 0, &s).error, LC_ERR_AGAIN);
    }
    release(&c);
    if (fd >= 0) {
        /* The non-blocking pidfd gives LC_ERR_AGAIN until the child has
         * ended, which it does soon. */
        lc_wait_status s;
        lc_result r = lc_err(LC_ERR_AGAIN);
        for (int i = 0; i < 2000 && r.error == LC_ERR_AGAIN; i++) {
            r = lc_process_wait(fd, 0, &s);
            if (r.error == LC_ERR_AGAIN) lc_time_sleep_milliseconds(1);
        }
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
        expect_exited(&s, 0);
        (void)lc_kernel_close_file(fd);
    } else {
        (void)lc_process_wait_pid(c.pid, 0, NULL);
    }
}

/* With LC_WAIT_STOPPED and LC_WAIT_CONTINUED a wait also reports a stop
 * and a continue, which reap nothing; without them it waits on through
 * both, for the end. */
static void test_wait_reports_stop_and_continue(void) {
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    if (fd < 0) {
        release(&c);
        (void)lc_process_wait_pid(c.pid, 0, NULL);
        return;
    }
    lc_wait_status s;
    TEST_ASSERT_OK(lc_pidfd_send_signal(fd, TEST_SIGSTOP));
    lc_result r = lc_process_wait(fd, LC_WAIT_STOPPED, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    TEST_ASSERT_EQ(s.state, LC_CHILD_STOPPED);
    TEST_ASSERT_EQ(s.signal, TEST_SIGSTOP);
    TEST_ASSERT_EQ(s.code, 0);
    TEST_ASSERT_EQ(s.core_dumped, false);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&s), 128 + TEST_SIGSTOP);
    /* A stop is reported once; a wait for the end only does not see it. */
    r = lc_process_wait(fd, LC_WAIT_NOHANG | LC_WAIT_STOPPED, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT_EQ(s.state, LC_CHILD_RUNNING);

    TEST_ASSERT_OK(lc_pidfd_send_signal(fd, TEST_SIGCONT));
    r = lc_process_wait(fd, LC_WAIT_CONTINUED, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    TEST_ASSERT_EQ(s.state, LC_CHILD_CONTINUED);
    TEST_ASSERT_EQ(s.signal, TEST_SIGCONT);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&s), -1);

    /* Stopped again, a wait without LC_WAIT_STOPPED waits on through the
     * stop and the continue, for the end. */
    TEST_ASSERT_OK(lc_pidfd_send_signal(fd, TEST_SIGSTOP));
    r = lc_process_wait(fd, LC_WAIT_STOPPED | LC_WAIT_NOWAIT, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(s.state, LC_CHILD_STOPPED);
    TEST_ASSERT_OK(lc_pidfd_send_signal(fd, TEST_SIGCONT));
    release(&c);
    r = lc_process_wait(fd, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    expect_exited(&s, 0);
    (void)lc_kernel_close_file(fd);
}

/* A flag that is no LC_WAIT_* is refused before any call; an fd that is
 * no pidfd, one below 0, and a pidfd of a process that is no child of the
 * caller's are the kernel's to refuse. */
static void test_wait_errors(void) {
    lc_wait_status s = { LC_CHILD_KILLED, 5, 6, true };
    int32_t self = pidfd_of(lc_kernel_get_process_id());
    TEST_REQUIRE(self >= 0);
    TEST_ASSERT_EQ(lc_process_wait(self, 0x4 /* WEXITED */, &s).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_process_wait(self, 0x80000000u, &s).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, 0x10, &s).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_process_wait(self, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
    TEST_ASSERT_EQ(lc_process_wait(-1, 0, &s).error, LC_ERR_INVAL);
    int32_t pipe[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe, O_CLOEXEC), (lc_sysret)0);
    TEST_ASSERT_EQ(lc_process_wait(pipe[0], LC_WAIT_NOHANG, &s).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_pidfd_send_signal(pipe[0], 0).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_pidfd_send_signal(-1, 0).error, LC_ERR_BADF);
    /* No error wrote *status. */
    TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
    TEST_ASSERT_EQ(s.code, 5);
    TEST_ASSERT_EQ(s.signal, 6);
    TEST_ASSERT_EQ(s.core_dumped, true);
    (void)lc_kernel_close_file(pipe[0]);
    (void)lc_kernel_close_file(pipe[1]);
    (void)lc_kernel_close_file(self);
}

/* ===== lc_pidfd_send_signal: stopping a child ===== */

/* SIGTERM through the pidfd ends a child that leaves it to its default
 * action, and signal 0 finds it there until then. */
static void test_sigterm_through_the_pidfd_ends_a_child(void) {
    /* The child keeps this process's handling: SIGTERM's default action. */
    TEST_REQUIRE_OK(lc_signal_reset(LC_SIGTERM));
    TEST_REQUIRE_OK(lc_signal_unblock(LC_SIGTERM));
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    if (fd >= 0) {
        TEST_ASSERT_OK(lc_pidfd_send_signal(fd, 0));
        TEST_ASSERT_OK(lc_pidfd_send_signal(fd, LC_SIGTERM));
        lc_wait_status s;
        lc_result r = lc_process_wait(fd, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
        expect_killed(&s, LC_SIGTERM);
        TEST_ASSERT_EQ(lc_wait_status_exit_code(&s), 143);
        TEST_ASSERT_EQ(lc_pidfd_send_signal(fd, LC_SIGTERM).error, LC_ERR_SRCH);
        (void)lc_kernel_close_file(fd);
    }
    release(&c);
    if (fd < 0) (void)lc_process_wait_pid(c.pid, 0, NULL);
}

/* A child that handles SIGTERM, as a container's init does, stops by
 * itself: it exits with status 0 from its handler. */
static void exit_on_term(int signo) {
    (void)signo;
    lc_kernel_exit(0);
}

static void handle_term(void) {
    if (lc_is_err(lc_signal_handle(LC_SIGTERM, exit_on_term))) lc_kernel_exit(1);
}

static void test_sigterm_through_the_pidfd_stops_a_child_gracefully(void) {
    int32_t ready = -1;
    waiting_child c = fork_waiting_after(handle_term, &ready);
    TEST_REQUIRE(c.pid > 0);
    bool set_up = await_ready(ready);
    TEST_ASSERT(set_up);
    int32_t fd = pidfd_of(c.pid);
    if (fd >= 0 && set_up) {
        TEST_ASSERT_OK(lc_pidfd_send_signal(fd, LC_SIGTERM));
        lc_wait_status s;
        lc_result r = lc_process_wait(fd, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
        expect_exited(&s, 0);
    }
    release(&c);
    if (fd >= 0) (void)lc_kernel_close_file(fd);
    (void)lc_process_wait_pid(c.pid, 0, NULL);
}

/* lc_kernel_pidfd_send_signal with an lc_queued_signal sends a value with
 * the signal, as a container's stop can send init the seconds it may take: the
 * child's handler sees SI_QUEUE, the sender's pid and uid, and the value,
 * and exits with the value if all three are as sent. */
static int32_t sender_pid;
static uint32_t sender_uid;

static void exit_with_value(int signo, const lc_signal_info *info, void *context) {
    (void)signo;
    (void)context;
    bool as_sent = info->code == SI_QUEUE && (int32_t)info->pid == sender_pid && info->uid == sender_uid &&
                   info->ptr_val == 42;
    lc_kernel_exit(as_sent ? info->int_val : 1);
}

static void act_on_term(void) {
    lc_signal_set none = { 0 };
    if (lc_is_err(lc_signal_action(LC_SIGTERM, exit_with_value, none, 0))) lc_kernel_exit(1);
}

static void test_queued_sigterm_carries_a_value(void) {
    sender_pid = lc_kernel_get_process_id();
    sender_uid = lc_kernel_getuid();
    int32_t ready = -1;
    waiting_child c = fork_waiting_after(act_on_term, &ready);
    TEST_REQUIRE(c.pid > 0);
    bool set_up = await_ready(ready);
    TEST_ASSERT(set_up);
    int32_t fd = pidfd_of(c.pid);
    if (fd >= 0 && set_up) {
        lc_queued_signal q = { 0 };
        q.signal = LC_SIGTERM;
        q.code = SI_QUEUE;
        q.pid = sender_pid;
        q.uid = sender_uid;
        q.value = 42;
        /* The signal must be the info's, and a code of 0 or more is the
         * kernel's own, which another process may not send. */
        TEST_ASSERT_EQ(lc_kernel_pidfd_send_signal(fd, LC_SIGUSR1, &q, 0), -(lc_sysret)LC_ERR_INVAL);
        q.code = 0;
        TEST_ASSERT_EQ(lc_kernel_pidfd_send_signal(fd, LC_SIGTERM, &q, 0), -(lc_sysret)LC_ERR_PERM);
        q.code = SI_QUEUE;
        /* No kernel has this flag: 6.9 added the three lowest. */
        TEST_ASSERT_EQ(lc_kernel_pidfd_send_signal(fd, LC_SIGTERM, &q, 0x80000000u), -(lc_sysret)LC_ERR_INVAL);
        TEST_ASSERT_EQ(lc_kernel_pidfd_send_signal(fd, LC_SIGTERM, &q, 0), (lc_sysret)0);
        lc_wait_status s;
        TEST_ASSERT_OK(lc_process_wait(fd, 0, &s));
        expect_exited(&s, 42);
    }
    release(&c);
    if (fd >= 0) (void)lc_kernel_close_file(fd);
    (void)lc_process_wait_pid(c.pid, 0, NULL);
}

/* ===== lc_process_wait_pid ===== */

/* By pid, -1 for any child, 0 for any in the caller's group, and below -1
 * for any in that group, as wait4 takes them. */
static void new_group(void) {
    if (lc_kernel_create_session() < 0) lc_kernel_exit(1);
}

static void test_wait_pid_names_children_as_wait4(void) {
    lc_wait_status s;
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
    TEST_ASSERT_EQ(lc_process_wait_pid(INT32_MIN, 0, &s).error, LC_ERR_SRCH);

    /* By pid. */
    int32_t pid = fork_exit(3);
    TEST_REQUIRE(pid > 0);
    lc_result r = lc_process_wait_pid(pid, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)pid);
    expect_exited(&s, 3);
    TEST_ASSERT_EQ(lc_process_wait_pid(pid, 0, &s).error, LC_ERR_CHILD);

    /* Any child: two of them, each reported once. */
    int32_t a = fork_exit(4), b = fork_die(SIGKILL, false, NULL);
    TEST_REQUIRE(a > 0 && b > 0);
    bool saw_a = false, saw_b = false;
    for (int i = 0; i < 2; i++) {
        r = lc_process_wait_pid(-1, 0, &s);
        TEST_ASSERT_OK(r);
        if (r.value == a) {
            saw_a = true;
            expect_exited(&s, 4);
        } else if (r.value == b) {
            saw_b = true;
            expect_killed(&s, SIGKILL);
        }
    }
    TEST_ASSERT(saw_a && saw_b);
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, 0, &s).error, LC_ERR_CHILD);

    /* A child that leads a group of its own, and one in this process's
     * group: -group sees only the first, and 0 only the second, even once
     * the first has ended. */
    int32_t ready = -1;
    waiting_child led = fork_waiting_after(new_group, &ready);
    TEST_REQUIRE(led.pid > 0);
    bool set_up = await_ready(ready);
    TEST_ASSERT(set_up);
    waiting_child here = fork_waiting();
    TEST_ASSERT(here.pid > 0);
    if (set_up && here.pid > 0) {
        r = lc_process_wait_pid(-led.pid, LC_WAIT_NOHANG, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)0);
        release(&led);
        r = lc_process_wait_pid(-led.pid, LC_WAIT_NOWAIT, &s);   /* until it has ended */
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)led.pid);
        r = lc_process_wait_pid(0, LC_WAIT_NOHANG, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)0);
        TEST_ASSERT_EQ(s.state, LC_CHILD_RUNNING);
        r = lc_process_wait_pid(-led.pid, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)led.pid);
        expect_exited(&s, 0);
        release(&here);
        r = lc_process_wait_pid(0, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)here.pid);
        expect_exited(&s, 0);
        TEST_ASSERT_EQ(lc_process_wait_pid(0, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
    }
    release(&led);
    release(&here);
}

/* ===== EINTR ===== */

static volatile int32_t alarms;

static void count_alarm(int signo) {
    (void)signo;
    alarms++;
}

/* Arm ITIMER_REAL: SIGALRM in 20 ms, then every 20 ms, so that one comes
 * while the wait waits, whenever it starts; 0 disarms it. */
static void set_alarm(bool on) {
    int64_t timer[4] = { 0, on ? 20000 : 0, 0, on ? 20000 : 0 };   /* struct itimerval */
    (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)timer, 0);
}

/* lightc's handlers have no SA_RESTART, so a handled signal ends either
 * wait with LC_ERR_INTR and leaves *status alone; the caller waits again,
 * and the child is still there to reap. */
static void test_waits_end_with_intr(void) {
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGALRM, count_alarm));
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    lc_wait_status s = { LC_CHILD_KILLED, 5, 6, true };
    if (fd >= 0) {
        alarms = 0;
        set_alarm(true);
        TEST_ASSERT_EQ(lc_process_wait(fd, 0, &s).error, LC_ERR_INTR);
        set_alarm(false);
        TEST_ASSERT(alarms >= 1);
    }
    alarms = 0;
    set_alarm(true);
    TEST_ASSERT_EQ(lc_process_wait_pid(c.pid, 0, &s).error, LC_ERR_INTR);
    set_alarm(false);
    TEST_ASSERT(alarms >= 1);
    TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
    TEST_ASSERT_EQ(s.code, 5);

    release(&c);
    lc_result r = fd >= 0 ? lc_process_wait(fd, 0, &s) : lc_process_wait_pid(c.pid, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    expect_exited(&s, 0);
    if (fd >= 0) (void)lc_kernel_close_file(fd);
    TEST_ASSERT_OK(lc_signal_reset(LC_SIGALRM));
}

/* ===== lc_wait_status_exit_code ===== */

/* The shell's rule, for each state. */
static void test_exit_code_is_the_shells(void) {
    lc_wait_status exited = { LC_CHILD_EXITED, 3, 0, false };
    lc_wait_status killed = { LC_CHILD_KILLED, 0, LC_SIGSEGV, true };
    lc_wait_status stopped = { LC_CHILD_STOPPED, 0, 20 /* SIGTSTP */, false };
    lc_wait_status continued = { LC_CHILD_CONTINUED, 0, TEST_SIGCONT, false };
    lc_wait_status running = { LC_CHILD_RUNNING, 0, 0, false };
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&exited), 3);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&killed), 139);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&stopped), 148);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&continued), -1);
    TEST_ASSERT_EQ(lc_wait_status_exit_code(&running), -1);
}

/* ===== lc_wait_fd and lc_poll: waits until a deadline ===== */

#define MILLISECONDS 1000000LL   /* in nanoseconds, as deadlines are written */

/* The monotonic clock, in the form of a deadline. */
static int64_t clock_now(void) {
    return lc_time_now_ns(LC_CLOCK_MONOTONIC);
}

/* What a handler of SIGUSR1 set: how many times it ran, and a flag that
 * asks the test to stop, as a server's handler sets one. */
static volatile int32_t usr1_count;
static volatile int32_t stop_asked;

static void ask_to_stop(int signo) {
    (void)signo;
    usr1_count++;
    stop_asked = 1;
}

static void ask_to_stop_from_action(int signo, const lc_signal_info *info, void *context) {
    (void)info;
    (void)context;
    ask_to_stop(signo);
}

/* Fork a child that sends signal to this process every 10 ms, so that one
 * comes while a wait of this process waits, whenever the wait starts. It
 * sends through a pidfd, so it never reaches a process that took this
 * one's pid over: it ends when stop_signaller kills it, or once this
 * process has ended and been reaped. Its pid, or -1. */
static int32_t fork_signaller(int32_t signal) {
    int32_t target = lc_kernel_get_process_id();
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        close_held();
        lc_result fd = lc_pidfd_open(target, 0);
        if (lc_is_err(fd)) lc_kernel_exit(1);
        while (lc_is_ok(lc_pidfd_send_signal((int32_t)fd.value, signal))) lc_time_sleep_milliseconds(10);
        lc_kernel_exit(0);
    }
    return pid < 0 ? -1 : (int32_t)pid;
}

/* Kill the child of fork_signaller and reap it. A signal it sent before
 * it died is taken by the time the reaping wait returns, which a handler
 * that runs during that wait ends with LC_ERR_INTR, so none comes after. */
static void stop_signaller(int32_t pid) {
    if (pid <= 0) return;
    (void)lc_kernel_send_signal(pid, SIGKILL);
    while (lc_process_wait_pid(pid, 0, NULL).error == LC_ERR_INTR) {
    }
}

/*
 * lc_wait_fd on a child's pidfd: LC_ERR_TIMEDOUT while the child runs, at
 * the deadline and not before, and at once for a deadline that has
 * passed; LC_POLLIN once the child has exited, before it is reaped and
 * after, also for a deadline as far as an int64_t goes.
 */
static void test_wait_fd_on_a_childs_pidfd(void) {
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    if (fd < 0) {
        release(&c);
        (void)lc_process_wait_pid(c.pid, 0, NULL);
        return;
    }

    int64_t deadline = clock_now() + 50 * MILLISECONDS;
    TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, deadline).error, LC_ERR_TIMEDOUT);
    int64_t ended = clock_now();
    TEST_ASSERT(ended >= deadline);
    TEST_ASSERT(ended < deadline + 5000 * MILLISECONDS);

    /* A deadline that has passed looks once, without waiting. */
    TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, deadline).error, LC_ERR_TIMEDOUT);
    TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, 0).error, LC_ERR_TIMEDOUT);
    TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, INT64_MIN).error, LC_ERR_TIMEDOUT);
    TEST_ASSERT(clock_now() < ended + 1000 * MILLISECONDS);

    /* Released, the child exits, long before this deadline. */
    release(&c);
    deadline = clock_now() + 5000 * MILLISECONDS;
    lc_result r = lc_wait_fd(fd, LC_POLLIN, deadline);
    TEST_ASSERT_OK(r);
    TEST_ASSERT((r.value & LC_POLLIN) != 0);
    TEST_ASSERT(clock_now() < deadline);

    /* The pidfd stays ready, while the child is not reaped and after. */
    r = lc_wait_fd(fd, LC_POLLIN, LC_DEADLINE_NEVER);
    TEST_ASSERT_OK(r);
    TEST_ASSERT((r.value & LC_POLLIN) != 0);
    lc_wait_status s;
    r = lc_process_wait(fd, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    expect_exited(&s, 0);
    r = lc_wait_fd(fd, LC_POLLIN, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT((r.value & LC_POLLIN) != 0);
    r = lc_wait_fd(fd, LC_POLLIN, LC_DEADLINE_NEVER - 1);
    TEST_ASSERT_OK(r);
    TEST_ASSERT((r.value & LC_POLLIN) != 0);
    (void)lc_kernel_close_file(fd);
}

/*
 * A process that stops a container but is not the parent of its init can
 * neither reap init nor wait for it with lc_process_wait: it waits on
 * init's pidfd with lc_wait_fd. Here the test's process stops a
 * grandchild so. A child forks the grandchild, which waits on a pipe that
 * the test holds, reports its pid, and reaps it in the end. The test opens
 * the grandchild's pidfd, finds no child of its own to wait for there,
 * waits on it until a deadline, which passes, then sends it SIGTERM
 * through the pidfd and waits on it again, which returns once it has died.
 * The child exits with the shell's code of the grandchild's end: 143.
 */
static void test_wait_fd_on_the_pidfd_of_a_process_that_is_no_child(void) {
    TEST_REQUIRE_OK(lc_signal_reset(LC_SIGTERM));
    TEST_REQUIRE_OK(lc_signal_unblock(LC_SIGTERM));
    int32_t hold[2], report[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(hold, O_CLOEXEC), (lc_sysret)0);
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(report, O_CLOEXEC), (lc_sysret)0);
    lc_sysret middle = lc_kernel_fork();
    if (middle == 0) {
        close_held();
        (void)lc_kernel_close_file(hold[1]);
        (void)lc_kernel_close_file(report[0]);
        lc_sysret grandchild = lc_kernel_fork();
        if (grandchild == 0) {
            (void)lc_kernel_close_file(report[1]);
            char byte;
            while (lc_kernel_read_bytes(hold[0], &byte, 1) == -LC_ERR_INTR) {
            }
            lc_kernel_exit(0);
        }
        (void)lc_kernel_close_file(hold[0]);
        int32_t pid = (int32_t)grandchild;
        (void)lc_kernel_write_all(report[1], &pid, sizeof pid);
        (void)lc_kernel_close_file(report[1]);
        if (grandchild < 0) lc_kernel_exit(1);
        lc_wait_status s;
        lc_result r;
        do {
            r = lc_process_wait_pid(pid, 0, &s);
        } while (r.error == LC_ERR_INTR);
        lc_kernel_exit(lc_is_ok(r) ? lc_wait_status_exit_code(&s) : 1);
    }
    (void)lc_kernel_close_file(hold[0]);
    (void)lc_kernel_close_file(report[1]);
    TEST_REQUIRE(middle > 0);

    int32_t grandchild = -1;
    lc_sysret n = lc_kernel_read_retry(report[0], &grandchild, sizeof grandchild);
    (void)lc_kernel_close_file(report[0]);
    int32_t fd = n == (lc_sysret)sizeof grandchild && grandchild > 0 ? pidfd_of(grandchild) : -1;
    TEST_ASSERT(fd >= 0);
    if (fd >= 0) {
        lc_wait_status s;
        TEST_ASSERT_EQ(lc_process_wait(fd, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
        int64_t deadline = clock_now() + 50 * MILLISECONDS;
        TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, deadline).error, LC_ERR_TIMEDOUT);
        TEST_ASSERT(clock_now() >= deadline);

        TEST_ASSERT_OK(lc_pidfd_send_signal(fd, LC_SIGTERM));
        deadline = clock_now() + 5000 * MILLISECONDS;
        lc_result r = lc_wait_fd(fd, LC_POLLIN, deadline);
        TEST_ASSERT_OK(r);
        TEST_ASSERT((r.value & LC_POLLIN) != 0);
        TEST_ASSERT(clock_now() < deadline);
        (void)lc_kernel_close_file(fd);
    }
    (void)lc_kernel_close_file(hold[1]);   /* the grandchild exits now if it has not ended */
    lc_wait_status s;
    TEST_ASSERT_OK(lc_process_wait_pid((int32_t)middle, 0, &s));
    expect_exited(&s, fd >= 0 ? 128 + LC_SIGTERM : 0);
}

/*
 * lightc's handlers have no SA_RESTART, and neither wait retries an
 * EINTR: a handled SIGUSR1 ends lc_wait_fd on a pidfd with LC_ERR_INTR
 * long before its deadline, and lc_poll too, and the handler's stop flag
 * is set as each returns. The caller then waits again, to the same
 * deadline, and sees the child end.
 */
static void test_wait_fd_ends_with_intr_before_its_deadline(void) {
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, ask_to_stop));
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    int32_t signaller = fork_signaller(LC_SIGUSR1);
    TEST_ASSERT(signaller > 0);
    int64_t deadline = clock_now() + 5000 * MILLISECONDS;
    if (fd >= 0 && signaller > 0) {
        usr1_count = 0;
        stop_asked = 0;
        TEST_ASSERT_EQ(lc_wait_fd(fd, LC_POLLIN, deadline).error, LC_ERR_INTR);
        TEST_ASSERT(clock_now() < deadline);
        TEST_ASSERT(stop_asked == 1);

        stop_asked = 0;
        lc_pollfd one = { .fd = fd, .events = LC_POLLIN, .revents = 0 };
        TEST_ASSERT_EQ(lc_poll(&one, 1, deadline).error, LC_ERR_INTR);
        TEST_ASSERT(clock_now() < deadline);
        TEST_ASSERT(stop_asked == 1);
        TEST_ASSERT(usr1_count >= 2);
    }
    stop_signaller(signaller);
    release(&c);
    if (fd >= 0) {
        lc_result r = lc_wait_fd(fd, LC_POLLIN, deadline);
        TEST_ASSERT_OK(r);
        TEST_ASSERT((r.value & LC_POLLIN) != 0);
        TEST_ASSERT(clock_now() < deadline);
        (void)lc_kernel_close_file(fd);
    }
    (void)lc_process_wait_pid(c.pid, 0, NULL);
}

/* The kernel never restarts a poll: a handler installed with
 * LC_SIGNAL_RESTART, through which a read of a pipe would wait on, still
 * ends lc_wait_fd with LC_ERR_INTR. */
static void test_wait_fd_ends_with_intr_under_signal_restart_too(void) {
    TEST_REQUIRE_OK(lc_signal_action(LC_SIGUSR1, ask_to_stop_from_action, lc_signal_set_empty(),
                                     LC_SIGNAL_RESTART));
    int32_t pipe[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe, O_CLOEXEC), (lc_sysret)0);
    int32_t signaller = fork_signaller(LC_SIGUSR1);
    TEST_ASSERT(signaller > 0);
    if (signaller > 0) {
        int64_t deadline = clock_now() + 5000 * MILLISECONDS;
        stop_asked = 0;
        TEST_ASSERT_EQ(lc_wait_fd(pipe[0], LC_POLLIN, deadline).error, LC_ERR_INTR);
        TEST_ASSERT(clock_now() < deadline);
        TEST_ASSERT(stop_asked == 1);
    }
    stop_signaller(signaller);
    (void)lc_kernel_close_file(pipe[0]);
    (void)lc_kernel_close_file(pipe[1]);
}

/*
 * lc_poll over a pipe, a pidfd and an entry it skips: with none ready, 0
 * once the deadline has passed; then each entry's revents as its fd
 * becomes ready, and how many are. With no descriptor at all it waits to
 * its deadline. What each wait gives for an error bit on its fd: lc_poll
 * counts the entry as ready, with the bit in revents; lc_wait_fd gives
 * the fd's revents for LC_POLLHUP and LC_POLLERR, and LC_ERR_BADF for
 * LC_POLLNVAL, and for an fd below 0, which ppoll would skip.
 */
static void test_poll_reports_each_descriptor(void) {
    int64_t deadline = clock_now() + 20 * MILLISECONDS;
    lc_result r = lc_poll(NULL, 0, deadline);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT(clock_now() >= deadline);

    int32_t data[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(data, O_CLOEXEC), (lc_sysret)0);
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    int32_t fd = pidfd_of(c.pid);
    TEST_REQUIRE(fd >= 0);
    lc_pollfd fds[3] = {
        { .fd = data[0], .events = LC_POLLIN, .revents = -1 },
        { .fd = fd, .events = LC_POLLIN, .revents = -1 },
        { .fd = -1, .events = LC_POLLIN, .revents = -1 },
    };
    deadline = clock_now() + 20 * MILLISECONDS;
    r = lc_poll(fds, 3, deadline);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT(clock_now() >= deadline);
    for (int i = 0; i < 3; i++) TEST_ASSERT_EQ(fds[i].revents, (int16_t)0);
    r = lc_poll(fds, 3, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)0);

    /* A byte in the pipe. */
    TEST_REQUIRE_EQ(lc_kernel_write_bytes(data[1], "x", 1), (lc_sysret)1);
    r = lc_poll(fds, 3, LC_DEADLINE_NEVER);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)1);
    TEST_ASSERT_EQ(fds[0].revents, (int16_t)LC_POLLIN);
    TEST_ASSERT_EQ(fds[1].revents, (int16_t)0);
    TEST_ASSERT_EQ(fds[2].revents, (int16_t)0);

    /* The byte read and the pipe's write end closed: LC_POLLHUP, which
     * events did not ask for. And the child ended: two entries ready. */
    char byte;
    TEST_ASSERT_EQ(lc_kernel_read_bytes(data[0], &byte, 1), (lc_sysret)1);
    (void)lc_kernel_close_file(data[1]);
    release(&c);
    TEST_ASSERT_OK(lc_wait_fd(fd, LC_POLLIN, clock_now() + 5000 * MILLISECONDS));
    r = lc_poll(fds, 3, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)2);
    TEST_ASSERT_EQ(fds[0].revents, (int16_t)LC_POLLHUP);
    TEST_ASSERT((fds[1].revents & LC_POLLIN) != 0);
    TEST_ASSERT_EQ(fds[2].revents, (int16_t)0);
    r = lc_wait_fd(data[0], LC_POLLIN, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)LC_POLLHUP);

    /* A pipe's write end with no reader left: LC_POLLOUT and LC_POLLERR. */
    int32_t lone[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(lone, O_CLOEXEC), (lc_sysret)0);
    (void)lc_kernel_close_file(lone[0]);
    r = lc_wait_fd(lone[1], LC_POLLOUT, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)(LC_POLLOUT | LC_POLLERR));
    lc_pollfd out = { .fd = lone[1], .events = LC_POLLOUT, .revents = 0 };
    r = lc_poll(&out, 1, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)1);
    TEST_ASSERT_EQ(out.revents, (int16_t)(LC_POLLOUT | LC_POLLERR));

    /* lone[0], closed, is no open fd: no other thread opens one here. */
    lc_pollfd gone = { .fd = lone[0], .events = LC_POLLIN, .revents = 0 };
    r = lc_poll(&gone, 1, LC_DEADLINE_NEVER);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)1);
    TEST_ASSERT_EQ(gone.revents, (int16_t)LC_POLLNVAL);
    TEST_ASSERT_EQ(lc_wait_fd(lone[0], LC_POLLIN, LC_DEADLINE_NEVER).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_wait_fd(-1, LC_POLLIN, LC_DEADLINE_NEVER).error, LC_ERR_BADF);

    (void)lc_kernel_close_file(lone[1]);
    (void)lc_kernel_close_file(data[0]);
    (void)lc_kernel_close_file(fd);
    (void)lc_process_wait_pid(c.pid, 0, NULL);
}

/*
 * lc_kernel_ppoll passes every argument. The time left comes back in
 * *timeout, 0 once it has run out. A mask of another size than 8 is
 * refused. A mask that keeps a pending signal blocked lets a wait run out
 * with the signal still pending; one that unblocks it ends the wait at
 * once with -EINTR, after the handler ran, and the signal is blocked again
 * after it.
 */
static void test_kernel_ppoll_passes_its_mask(void) {
    int32_t p[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(p, O_CLOEXEC), (lc_sysret)0);
    lc_pollfd one = { .fd = p[0], .events = LC_POLLIN, .revents = 0 };
    lc_timespec left = { 0, 20 * MILLISECONDS };
    TEST_ASSERT_EQ(lc_kernel_ppoll(&one, 1, &left, NULL, 0), (lc_sysret)0);
    TEST_ASSERT_EQ(left.seconds, (int64_t)0);
    TEST_ASSERT_EQ(left.nanoseconds, (int64_t)0);

    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, ask_to_stop));
    uint64_t usr1 = 1ULL << (LC_SIGUSR1 - 1), none = 0, old = 0;
    TEST_REQUIRE_EQ(lc_kernel_set_signal_mask(LC_SIG_BLOCK, &usr1, NULL), (lc_sysret)0);
    left = (lc_timespec){ 0, 0 };
    TEST_ASSERT_EQ(lc_kernel_ppoll(&one, 1, &left, &none, 4), -(lc_sysret)LC_ERR_INVAL);

    usr1_count = 0;
    TEST_REQUIRE_EQ(lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGUSR1), (lc_sysret)0);
    TEST_ASSERT_EQ(lc_kernel_ppoll(&one, 1, &left, &usr1, sizeof usr1), (lc_sysret)0);
    TEST_ASSERT(usr1_count == 0);

    left = (lc_timespec){ 5, 0 };
    int64_t start = clock_now();
    TEST_ASSERT_EQ(lc_kernel_ppoll(&one, 1, &left, &none, sizeof none), -(lc_sysret)LC_ERR_INTR);
    TEST_ASSERT(clock_now() < start + 5000 * MILLISECONDS);
    TEST_ASSERT(usr1_count == 1);
    TEST_ASSERT_EQ(lc_kernel_set_signal_mask(LC_SIG_BLOCK, &none, &old), (lc_sysret)0);
    TEST_ASSERT((old & usr1) != 0);
    (void)lc_kernel_close_file(p[0]);
    (void)lc_kernel_close_file(p[1]);
}

/* ===== lc_kernel_waitid ===== */

/* Spend at least 20 ms of CPU time, then exit with status 3. */
static void spin_then_exit(void) {
    lc_timespec t = { 0, 0 };
    do {
        (void)lc_kernel_get_clock(CLOCK_PROCESS_CPUTIME_ID, &t);
    } while (t.seconds == 0 && t.nanoseconds < 20 * 1000000);
    lc_kernel_exit(3);
}

/* Is each of the size bytes at p value? */
static bool all_bytes(const void *p, size_t size, uint8_t value) {
    const uint8_t *b = p;
    for (size_t i = 0; i < size; i++)
        if (b[i] != value) return false;
    return true;
}

static bool seccomp_works(void);

/*
 * The siginfo of a child that exited, as waitid writes it, and its
 * resource usage. WNOHANG with nothing to report gives signal 0 and leaves
 * the usage alone.
 *
 * qemu-user's waitid differs. 8.2, CI's, writes no siginfo for WNOHANG's
 * empty answer and never a usage, as it passes the host's waitid none;
 * 11.1 zeroes the usage for WNOHANG's empty answer. Where seccomp filters
 * do not work, which is under qemu-user, the test says so and lets each of
 * those pass; on a kernel each must be as Linux writes it.
 */
static void test_kernel_waitid_fills_info_and_usage(void) {
    bool emulated = !seccomp_works();
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    lc_child_info info;
    lc_resource_usage usage;
    lc_bytes_fill(&info, 0x55, sizeof info);
    lc_bytes_fill(&usage, 0x55, sizeof usage);
    TEST_ASSERT_EQ(lc_kernel_waitid(P_PID, c.pid, &info, WEXITED | WNOHANG, &usage), (lc_sysret)0);
    if (emulated && all_bytes(&info, sizeof info, 0x55)) {
        _test_print_text("  the emulator wrote no siginfo for WNOHANG's empty answer\n");
    } else {
        TEST_ASSERT_EQ(info.signal, 0);
        TEST_ASSERT_EQ(info.pid, 0);
    }
    if (emulated && all_bytes(&usage, sizeof usage, 0)) {
        _test_print_text("  the emulator zeroed the usage for WNOHANG's empty answer\n");
    } else {
        TEST_ASSERT(all_bytes(&usage, sizeof usage, 0x55));
    }
    release(&c);
    TEST_ASSERT_EQ(lc_kernel_waitid(P_PID, c.pid, NULL, WEXITED, NULL), (lc_sysret)0);

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        close_held();
        spin_then_exit();
    }
    TEST_REQUIRE(pid > 0);
    lc_bytes_fill(&info, 0x55, sizeof info);
    lc_bytes_fill(&usage, 0, sizeof usage);
    TEST_ASSERT_EQ(lc_kernel_waitid(P_PID, (int32_t)pid, &info, WEXITED, &usage), (lc_sysret)0);
    TEST_ASSERT_EQ(info.signal, SIGCHLD);
    TEST_ASSERT_EQ(info.error, 0);
    TEST_ASSERT_EQ(info.code, CLD_EXITED);
    TEST_ASSERT_EQ(info.pid, (int32_t)pid);
    TEST_ASSERT_EQ(info.uid, lc_kernel_getuid());
    TEST_ASSERT_EQ(info.status, 3);
    if (emulated && all_bytes(&usage, sizeof usage, 0)) {
        _test_print_text("  the emulator wrote no usage\n");
    } else {
        int64_t cpu_us = (usage.user_seconds + usage.system_seconds) * 1000000 + usage.user_microseconds +
                         usage.system_microseconds;
        TEST_ASSERT(cpu_us >= 10000);
        TEST_ASSERT(usage.user_microseconds >= 0 && usage.user_microseconds < 1000000);
        TEST_ASSERT(usage.system_microseconds >= 0 && usage.system_microseconds < 1000000);
        /* The child faulted its pages in. Its max_resident_kib can be 0:
         * since Linux 6.2 the kernel reads a process's RSS from per-CPU
         * counters that it sums only roughly, so a child this small can
         * read none. */
        TEST_ASSERT(usage.minor_faults > 0);
        TEST_ASSERT(usage.max_resident_kib >= 0);
    }
    TEST_ASSERT_EQ(lc_kernel_waitid(P_PID, (int32_t)pid, &info, WEXITED, NULL), -(lc_sysret)LC_ERR_CHILD);

    /* A death by a signal: CLD_KILLED, with the signal in status. */
    int32_t dead = fork_die(LC_SIGUSR1, false, NULL);
    TEST_REQUIRE(dead > 0);
    int32_t fd = pidfd_of(dead);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_waitid(P_PIDFD, fd, &info, WEXITED, NULL), (lc_sysret)0);
    TEST_ASSERT_EQ(info.signal, SIGCHLD);
    TEST_ASSERT_EQ(info.code, CLD_KILLED);
    TEST_ASSERT_EQ(info.pid, dead);
    TEST_ASSERT_EQ(info.status, LC_SIGUSR1);
    (void)lc_kernel_close_file(fd);
}

/* ===== Without pidfds, or without waitid: a seccomp filter ===== */

#define CHILD_SECONDS 10

/* Exits 0 if it installs a filter, 1 if not. */
static void install_allow_all(void) {
    static const bpf_insn allow_all[4] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    bpf_program all = { 4, allow_all };
    (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    lc_kernel_exit(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &all) == 0 ? 0 : 1);
}

/* Does a seccomp filter work here? A child installs one that allows every
 * call of this arch and kills the process on any other: an emulator that
 * refuses the filter, or hands it to its host process, makes the child
 * exit 1 or die. */
static bool seccomp_works(void) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) install_allow_all();
    if (pid < 0) return false;
    lc_wait_status s;
    return lc_is_ok(lc_process_wait_pid((int32_t)pid, 0, &s)) && s.state == LC_CHILD_EXITED && s.code == 0;
}

/* Make each of the `count` system calls of `calls` fail with `error` in
 * this process, the test's, from now on, and let every other call
 * through. True if the filter is in place. */
static bool refuse(const int64_t *calls, uint32_t count, int32_t error) {
    bpf_insn filter[3 + 4 + 2];
    if (count > 4) return false;
    uint32_t k = 0;
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 4 };
    filter[k++] = (bpf_insn){ BPF_JEQ_K, 0, (uint8_t)(count + 1), AUDIT_ARCH_THIS };
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 0 };
    for (uint32_t i = 0; i < count; i++)
        filter[k++] = (bpf_insn){ BPF_JEQ_K, (uint8_t)(count - i), 0, (uint32_t)calls[i] };
    filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW };
    filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | (uint32_t)error };
    bpf_program program = { (uint16_t)k, filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    return lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) == 0;
}

#define REQUIRE_SECCOMP()                                                    \
    do {                                                                     \
        if (!seccomp_works())                                                \
            TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them"); \
    } while (0)

/*
 * Where a filter answers pidfd_open and pidfd_send_signal with `error`, as
 * a kernel without them, or a sandbox, does: the probe finds pidfds
 * absent, lc_pidfd_open and lc_pidfd_send_signal give the filter's error
 * and fall back to nothing, and lc_process_wait_pid, which needs no pidfd,
 * still reaps and decodes. A pidfd opened before the filter still waits:
 * waitid is not refused. The test's own process takes the filter, which
 * ends with it; this suite never probes, so it has no answer kept.
 */
static void without_pidfds(int32_t error) {
    REQUIRE_SECCOMP();
    waiting_child before = fork_waiting();
    TEST_REQUIRE(before.pid > 0);
    int32_t before_fd = pidfd_of(before.pid);
    static const int64_t calls[] = { SYS_pidfd_open, SYS_pidfd_send_signal };
    TEST_REQUIRE(refuse(calls, 2, error));

    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_PIDFD).error, error);
    waiting_child c = fork_waiting();
    TEST_REQUIRE(c.pid > 0);
    TEST_ASSERT_EQ(lc_pidfd_open(c.pid, 0).error, error);
    TEST_ASSERT_EQ(lc_kernel_pidfd_open(c.pid, 0), -(lc_sysret)error);
    TEST_ASSERT_EQ(lc_pidfd_send_signal(before_fd, LC_SIGTERM).error, error);
    TEST_ASSERT_EQ(lc_kernel_pidfd_send_signal(before_fd, LC_SIGTERM, NULL, 0), -(lc_sysret)error);

    lc_wait_status s;
    lc_result r = lc_process_wait_pid(c.pid, LC_WAIT_NOHANG, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(s.state, LC_CHILD_RUNNING);
    release(&c);
    r = lc_process_wait_pid(c.pid, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c.pid);
    expect_exited(&s, 0);

    release(&before);
    if (before_fd >= 0) {
        r = lc_process_wait(before_fd, 0, &s);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, (int64_t)before.pid);
        expect_exited(&s, 0);
        (void)lc_kernel_close_file(before_fd);
    } else {
        (void)lc_process_wait_pid(before.pid, 0, NULL);
    }
}

static void test_without_pidfds_under_enosys(void) { without_pidfds(LC_ERR_NOSYS); }
static void test_without_pidfds_under_eperm(void) { without_pidfds(LC_ERR_PERM); }

/* Where a filter answers waitid with ENOSYS, both waits give LC_ERR_NOSYS
 * and leave the child for wait4, which lc_kernel_wait_for_child makes. */
static void test_without_waitid(void) {
    REQUIRE_SECCOMP();
    int32_t pid = fork_exit(5);
    TEST_REQUIRE(pid > 0);
    int32_t fd = pidfd_of(pid);
    static const int64_t calls[] = { SYS_waitid };
    TEST_REQUIRE(refuse(calls, 1, LC_ERR_NOSYS));
    lc_wait_status s = { LC_CHILD_KILLED, 5, 6, true };
    if (fd >= 0) TEST_ASSERT_EQ(lc_process_wait(fd, 0, &s).error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_process_wait_pid(pid, 0, &s).error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, 0, &s).error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
    int32_t raw = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child(pid, &raw, 0), (lc_sysret)pid);
    TEST_ASSERT_EQ(raw, 5 << 8);
    if (fd >= 0) (void)lc_kernel_close_file(fd);
}

/*
 * Where a filter answers clock_gettime with EPERM, a wait to a deadline
 * gives LC_ERR_PERM, with no wait, while one with no time limit, and one
 * that does not wait, read no clock and still see the fd ready. Where it
 * answers ppoll with ENOSYS too, both waits give LC_ERR_NOSYS.
 */
static void test_waits_without_the_clock_or_ppoll(void) {
    REQUIRE_SECCOMP();
    int32_t p[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(p, O_CLOEXEC), (lc_sysret)0);
    TEST_REQUIRE_EQ(lc_kernel_write_bytes(p[1], "x", 1), (lc_sysret)1);
    int64_t deadline = clock_now() + 5000 * MILLISECONDS;
    static const int64_t clock[] = { SYS_clock_gettime };
    TEST_REQUIRE(refuse(clock, 1, LC_ERR_PERM));
    TEST_ASSERT_EQ(lc_wait_fd(p[0], LC_POLLIN, deadline).error, LC_ERR_PERM);
    lc_pollfd one = { .fd = p[0], .events = LC_POLLIN, .revents = 0 };
    TEST_ASSERT_EQ(lc_poll(&one, 1, deadline).error, LC_ERR_PERM);
    lc_result r = lc_wait_fd(p[0], LC_POLLIN, LC_DEADLINE_NEVER);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)LC_POLLIN);
    r = lc_wait_fd(p[0], LC_POLLIN, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)LC_POLLIN);

    static const int64_t poll[] = { SYS_ppoll };
    TEST_REQUIRE(refuse(poll, 1, LC_ERR_NOSYS));
    TEST_ASSERT_EQ(lc_wait_fd(p[0], LC_POLLIN, 0).error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_poll(&one, 1, LC_DEADLINE_NEVER).error, LC_ERR_NOSYS);
    (void)lc_kernel_close_file(p[0]);
    (void)lc_kernel_close_file(p[1]);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    TEST_RUN(test_pidfd_open_flags);
    TEST_RUN(test_pidfd_open_errors);

    TEST_RUN(test_wait_decodes_exit_codes);
    TEST_RUN(test_wait_keeps_the_low_byte_of_an_exit);
    TEST_RUN(test_wait_decodes_a_signal_death);
    TEST_RUN(test_core_dumped_agrees_with_the_raw_status);
    TEST_RUN(test_wait_nowait_leaves_the_child);
    TEST_RUN(test_wait_nohang_and_nonblocking);
    TEST_RUN(test_wait_reports_stop_and_continue);
    TEST_RUN(test_wait_errors);

    TEST_RUN(test_sigterm_through_the_pidfd_ends_a_child);
    TEST_RUN(test_sigterm_through_the_pidfd_stops_a_child_gracefully);
    TEST_RUN(test_queued_sigterm_carries_a_value);

    TEST_RUN(test_wait_pid_names_children_as_wait4);
    TEST_RUN(test_waits_end_with_intr);
    TEST_RUN(test_exit_code_is_the_shells);
    TEST_RUN(test_kernel_waitid_fills_info_and_usage);

    TEST_RUN(test_wait_fd_on_a_childs_pidfd);
    TEST_RUN(test_wait_fd_on_the_pidfd_of_a_process_that_is_no_child);
    TEST_RUN(test_wait_fd_ends_with_intr_before_its_deadline);
    TEST_RUN(test_wait_fd_ends_with_intr_under_signal_restart_too);
    TEST_RUN(test_poll_reports_each_descriptor);
    TEST_RUN(test_kernel_ppoll_passes_its_mask);

    TEST_RUN(test_without_pidfds_under_enosys);
    TEST_RUN(test_without_pidfds_under_eperm);
    TEST_RUN(test_without_waitid);
    TEST_RUN(test_waits_without_the_clock_or_ppoll);
    return test_main();
}
