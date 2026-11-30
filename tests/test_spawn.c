/*
 * test_spawn — lc_process_spawn, lc_close_range and lc_close_all_except of
 * <lightc/process.h>, and the close_range wrapper of <lightc/syscall.h>.
 *
 * The programs the tests spawn are the host's: /bin/cat, which copies its
 * stdin to its stdout until its stdin ends, /bin/sh and /bin/true. Under
 * qemu-user a guest's execve of a host program runs it natively, so these
 * tests run there too, with no binfmt handler. While cat waits for its
 * stdin a test reads what the child is from /proc/<pid>: its fds, its
 * signal mask and the signals it ignores, its working directory and its
 * session. It reads them only once cat has copied a byte back, as cat
 * then runs its own code, past the dynamic loader, whose fds come and go.
 *
 * A seccomp filter stands in for a kernel or sandbox without close_range,
 * or without /proc, or for Linux 5.10, which lacks CLOSE_RANGE_CLOEXEC.
 * qemu-user runs no guest's filter, so those four tests skip there, as
 * does the one that needs the child to run in the caller's memory, which
 * qemu-user makes a fork: ci/qemu-skips.txt counts five. The others run
 * there, the child that the shutdown tests spawn and the one a signal
 * reaches before its exec among them.
 */

#include "test.h"
#include <lightc/event.h>
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/lifecycle.h>
#include <lightc/log.h>
#include <lightc/process.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK, struct linux_dirent64 */

#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

/* --- What the tests take from the UAPI headers --- */

#define TEST_SIGUSR2         12      /* <asm/signal.h>, both arches */
#define PR_SET_NO_NEW_PRIVS  38      /* <linux/prctl.h> */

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

/* --- The host's programs, and the test's files --- */

#define CAT    "/bin/cat"
#define SH     "/bin/sh"
#define TRUE   "/bin/true"
#define FILES  "build/test_spawn_files"

static char *const no_env[] = { NULL };
static char *const cat_argv[] = { "cat", NULL };
static char *const true_argv[] = { "true", NULL };

static uint64_t signal_bit(int signo) {
    return (uint64_t)1 << (signo - 1);
}

/* ===== The fds of a process ===== */

/* A set of the fds below FD_SPAN. */
#define FD_SPAN 256
typedef struct {
    uint64_t bits[FD_SPAN / 64];
    int32_t  above;   /* how many fds at FD_SPAN or more */
} fd_set_of;

static void fd_add(fd_set_of *s, int64_t fd) {
    if (fd >= 0 && fd < FD_SPAN) s->bits[fd / 64] |= (uint64_t)1 << (fd % 64);
    else s->above++;
}

static bool fd_has(const fd_set_of *s, int32_t fd) {
    return fd >= 0 && fd < FD_SPAN && (s->bits[fd / 64] & ((uint64_t)1 << (fd % 64))) != 0;
}

static bool fd_same(const fd_set_of *a, const fd_set_of *b) {
    for (int i = 0; i < FD_SPAN / 64; i++)
        if (a->bits[i] != b->bits[i]) return false;
    return a->above == b->above;
}

static bool is_open(int32_t fd) {
    return lc_kernel_fcntl(fd, F_GETFD, 0) >= 0;
}

static bool is_cloexec(int32_t fd) {
    lc_sysret flags = lc_kernel_fcntl(fd, F_GETFD, 0);
    return flags >= 0 && (flags & FD_CLOEXEC) != 0;
}

/* The fds of this process below FD_SPAN, by asking for each. */
static fd_set_of own_fds(void) {
    fd_set_of s = { { 0 }, 0 };
    for (int32_t fd = 0; fd < FD_SPAN; fd++)
        if (is_open(fd)) fd_add(&s, fd);
    return s;
}

/* "/proc/<pid>/<leaf>" into buf. */
static void proc_path(char *buf, size_t size, int32_t pid, const char *leaf) {
    lc_format f = lc_format_start(buf, size);
    lc_format_add_text(&f, "/proc/");
    lc_format_add_unsigned(&f, (uint64_t)(uint32_t)pid);
    lc_format_add_text(&f, "/");
    lc_format_add_text(&f, leaf);
    (void)lc_format_finish(&f);
}

/* The number a directory entry's name is, or -1. */
static int64_t name_number(const char *name) {
    if (*name < '0' || *name > '9') return -1;
    int64_t n = 0;
    for (; *name >= '0' && *name <= '9'; name++) n = n * 10 + (*name - '0');
    return *name == '\0' ? n : -1;
}

/* The fds of process pid, as /proc/<pid>/fd lists them, into *s. */
static bool proc_fds(int32_t pid, fd_set_of *s) {
    char path[64];
    proc_path(path, sizeof path, pid, "fd");
    lc_sysret dir = lc_kernel_open_file(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return false;
    *s = (fd_set_of){ { 0 }, 0 };
    _Alignas(8) uint8_t entries[1024];
    lc_sysret n;
    while ((n = lc_kernel_read_directory((int32_t)dir, entries, sizeof entries)) > 0) {
        for (lc_sysret at = 0; at < n;) {
            const struct linux_dirent64 *e = (const struct linux_dirent64 *)(entries + at);
            at += e->d_reclen;
            int64_t fd = name_number(e->d_name);
            if (fd >= 0 && !(pid == lc_kernel_get_process_id() && fd == dir)) fd_add(s, fd);
        }
    }
    (void)lc_kernel_close_file((int32_t)dir);
    return n == 0;
}

/* Read the file at path, up to size - 1 bytes, NUL-terminated: its length, or -1. */
static int64_t read_text(const char *path, char *buf, size_t size) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    size_t got = 0;
    for (;;) {
        lc_sysret n = lc_kernel_read_bytes((int32_t)fd, buf + got, size - 1 - got);
        if (n == -LC_ERR_INTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
        if (got == size - 1) break;
    }
    (void)lc_kernel_close_file((int32_t)fd);
    buf[got] = '\0';
    return (int64_t)got;
}

/* The hex mask after `key`, such as "SigBlk:", in /proc/<pid>/status. */
static bool status_mask(int32_t pid, const char *key, uint64_t *mask) {
    char path[64];
    static char text[8192];
    proc_path(path, sizeof path, pid, "status");
    if (read_text(path, text, sizeof text) <= 0) return false;
    size_t key_length = lc_string_length(key);
    for (const char *line = text; *line != '\0';) {
        if (lc_bytes_compare(line, key, key_length) == 0) {
            const char *p = line + key_length;
            while (*p == ' ' || *p == '\t') p++;
            uint64_t value = 0;
            int digits = 0;
            for (;; p++, digits++) {
                if (*p >= '0' && *p <= '9') value = value * 16 + (uint64_t)(*p - '0');
                else if (*p >= 'a' && *p <= 'f') value = value * 16 + (uint64_t)(*p - 'a' + 10);
                else break;
            }
            *mask = value;
            return digits > 0;
        }
        while (*line != '\0' && *line != '\n') line++;
        if (*line == '\n') line++;
    }
    return false;
}

/* Field `which` of /proc/<pid>/stat after the command's ")": 0 is the
 * state, 1 the parent's pid, 2 the process group, 3 the session. */
static int64_t stat_field(int32_t pid, int which) {
    char path[64], text[1024];
    proc_path(path, sizeof path, pid, "stat");
    if (read_text(path, text, sizeof text) <= 0) return -1;
    const char *p = text, *close = NULL;
    for (; *p != '\0'; p++)
        if (*p == ')') close = p;
    if (close == NULL) return -1;
    p = close + 2;                       /* ") S ..." */
    for (int i = 0; i < which; i++) {
        while (*p != '\0' && *p != ' ') p++;
        if (*p == ' ') p++;
    }
    if (which == 0) return *p;
    int64_t value = 0;
    bool negative = *p == '-';
    if (negative) p++;
    for (; *p >= '0' && *p <= '9'; p++) value = value * 10 + (*p - '0');
    return negative ? -value : value;
}

/* ===== A child that waits: cat ===== */

typedef struct {
    int32_t pid;
    int32_t pidfd;
    int32_t in;    /* the write end of cat's stdin */
    int32_t out;   /* the read end of cat's stdout */
} cat_child;

/* Spawn cat, its stdin and stdout pipes of this process's, then the `more`
 * actions, with options' flags, mask and default signals as given, and
 * wait until it has copied a byte back. */
static bool start_cat(cat_child *c, const lc_spawn_action *more, size_t more_count, uint32_t flags,
                      uint64_t mask, uint64_t defaults) {
    int32_t in[2], out[2];
    if (lc_kernel_create_pipe(in, O_CLOEXEC) != 0) return false;
    if (lc_kernel_create_pipe(out, O_CLOEXEC) != 0) return false;
    lc_spawn_action actions[16] = {
        { .kind = LC_SPAWN_DUP2, .fd = 0, .from = in[0] },
        { .kind = LC_SPAWN_DUP2, .fd = 1, .from = out[1] },
    };
    if (more_count > 14) return false;
    for (size_t i = 0; i < more_count; i++) actions[2 + i] = more[i];
    lc_spawn_options options = { .path = CAT, .argv = cat_argv, .envp = no_env, .mask = mask,
                                 .default_signals = defaults, .flags = flags | LC_SPAWN_PIDFD };
    lc_spawn_result result;
    lc_result r = lc_process_spawn(&options, actions, 2 + more_count, &result);
    (void)lc_kernel_close_file(in[0]);
    (void)lc_kernel_close_file(out[1]);
    TEST_ASSERT_OK(r);
    if (lc_is_err(r)) {
        (void)lc_kernel_close_file(in[1]);
        (void)lc_kernel_close_file(out[0]);
        return false;
    }
    TEST_ASSERT_EQ(r.value, (int64_t)result.pid);
    TEST_ASSERT_EQ(result.failed_step, -1);
    c->pid = result.pid;
    c->pidfd = result.pidfd;
    c->in = in[1];
    c->out = out[0];
    char byte = 0;
    TEST_ASSERT_EQ(lc_kernel_write_all(c->in, "x", 1), (lc_sysret)1);
    TEST_ASSERT_EQ(lc_kernel_read_retry(c->out, &byte, 1), (lc_sysret)1);
    TEST_ASSERT_EQ(byte, 'x');
    return byte == 'x';
}

/* Let cat end, as its stdin ends, and check that it exited with 0. */
static void finish_cat(cat_child *c) {
    (void)lc_kernel_close_file(c->in);
    lc_wait_status s;
    lc_result r = lc_process_wait(c->pidfd, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)c->pid);
    TEST_ASSERT_EQ(s.state, LC_CHILD_EXITED);
    TEST_ASSERT_EQ(s.code, 0);
    (void)lc_kernel_close_file(c->out);
    (void)lc_kernel_close_file(c->pidfd);
}

/* No child of this process is left, reaped or not. */
static void expect_no_child(void) {
    lc_wait_status s;
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
}

/* The calling thread's signal mask. */
static uint64_t own_mask(void) {
    uint64_t mask = 0;
    (void)lc_kernel_set_signal_mask(LC_SIG_BLOCK, NULL, &mask);
    return mask;
}

static void set_own_mask(uint64_t mask) {
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &mask, NULL);
}

/* ===== seccomp ===== */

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

/* Make each system call calls[i] fail with errors[i] in this process, the
 * test's, and the children it makes from now on, and let every other call
 * through. True if the filter is in place. */
static bool refuse(const int64_t *calls, const int32_t *errors, uint32_t count) {
    bpf_insn filter[3 + 2 * 4 + 1];
    if (count > 4) return false;
    uint32_t k = 0;
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 4 };
    filter[k++] = (bpf_insn){ BPF_JEQ_K, 0, (uint8_t)(1 + 2 * count), AUDIT_ARCH_THIS };
    filter[k++] = (bpf_insn){ BPF_LD_W_ABS, 0, 0, 0 };
    for (uint32_t i = 0; i < count; i++) {
        filter[k++] = (bpf_insn){ BPF_JEQ_K, 0, 1, (uint32_t)calls[i] };
        filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | (uint32_t)errors[i] };
    }
    filter[k++] = (bpf_insn){ BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW };
    bpf_program program = { (uint16_t)k, filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    return lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) == 0;
}

#define REQUIRE_SECCOMP()                                                    \
    do {                                                                     \
        if (!seccomp_works())                                                \
            TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them"); \
    } while (0)

/* ===== lc_process_spawn: errors ===== */

/* A file at path with text, and mode. */
static bool make_file(const char *path, const char *text, int32_t mode) {
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
    lc_sysret fd = lc_kernel_open_file(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) return false;
    size_t n = lc_string_length(text);
    bool written = lc_kernel_write_all((int32_t)fd, text, n) == (lc_sysret)n;
    (void)lc_kernel_close_file((int32_t)fd);
    return written && lc_kernel_fchmodat(AT_FDCWD, path, mode, 0) == 0;
}

static void make_files_dir(void) {
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, FILES, 0755);
    TEST_ASSERT(made == 0 || made == -LC_ERR_EXIST);
}

/* Spawn path, which fails with error at the exec: no child is left, and
 * the fds and the mask of the calling thread are as before. */
static void expect_exec_error(const char *path, int32_t error, uint32_t flags) {
    fd_set_of before = own_fds();
    uint64_t mask = own_mask();
    lc_spawn_options options = { .path = path, .argv = true_argv, .envp = no_env, .flags = flags };
    lc_spawn_result result = { 99, 99, 99 };
    lc_result r = lc_process_spawn(&options, NULL, 0, &result);
    TEST_ASSERT_EQ(r.error, error);
    TEST_ASSERT_EQ(result.pid, -1);
    TEST_ASSERT_EQ(result.pidfd, -1);
    TEST_ASSERT_EQ(result.failed_step, 0);   /* the exec, after no action */
    expect_no_child();
    fd_set_of after = own_fds();
    TEST_ASSERT(fd_same(&before, &after));
    TEST_ASSERT_EQ(own_mask(), mask);
}

/*
 * The errno of an exec that fails comes back: ENOENT for a path that is
 * not there, EACCES for a directory and for a file without the execute
 * bit, ENOEXEC for an executable file that is neither ELF nor a script.
 * The child that failed is reaped, by pid and through its pidfd, which is
 * closed again, as is the pipe.
 */
static void test_exec_failure_returns_its_errno(void) {
    make_files_dir();
    TEST_REQUIRE(make_file(FILES "/plain", "#!/bin/sh\nexit 0\n", 0644));
    TEST_REQUIRE(make_file(FILES "/garbage", "\x01\x02\x03\x04 not a program\n", 0755));
    uint64_t usr1 = signal_bit(LC_SIGUSR1);
    set_own_mask(usr1);
    for (int with_pidfd = 0; with_pidfd < 2; with_pidfd++) {
        uint32_t flags = with_pidfd ? LC_SPAWN_PIDFD : 0;
        expect_exec_error("/nonexistent-lightc/program", LC_ERR_NOENT, flags);
        expect_exec_error("/", LC_ERR_ACCES, flags);
        expect_exec_error(FILES "/plain", LC_ERR_ACCES, flags);
        expect_exec_error(FILES "/garbage", LC_ERR_NOEXEC, flags);
    }
    /* With result NULL, the error alone. */
    lc_spawn_options options = { .path = "/nonexistent-lightc", .argv = true_argv, .envp = no_env };
    TEST_ASSERT_EQ(lc_process_spawn(&options, NULL, 0, NULL).error, LC_ERR_NOENT);
    expect_no_child();
    TEST_ASSERT_EQ(own_mask(), usr1);
    (void)lc_kernel_unlinkat(AT_FDCWD, FILES "/plain", 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, FILES "/garbage", 0);
}

/* Spawn true after actions, which fail at step `step` with error. */
static void expect_step_error(const lc_spawn_action *actions, size_t count, int32_t error,
                              int32_t step) {
    fd_set_of before = own_fds();
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    lc_result r = lc_process_spawn(&options, actions, count, &result);
    TEST_ASSERT_EQ(r.error, error);
    TEST_ASSERT_EQ(result.failed_step, step);
    TEST_ASSERT_EQ(result.pid, -1);
    expect_no_child();
    fd_set_of after = own_fds();
    TEST_ASSERT(fd_same(&before, &after));
}

/* An action that fails gives its errno and its index, and the child is
 * reaped: a chdir to a path that is not there, a copy of an fd that is
 * not open, an fchdir to a file, an open of a path that is not there. The
 * exec is step `count`. */
static void test_action_failure_names_its_step(void) {
    lc_sysret file = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(file >= 0);
    const lc_spawn_action chdir_fails[] = {
        { .kind = LC_SPAWN_OPEN, .fd = 40, .path = "/dev/null", .flags = O_RDONLY },
        { .kind = LC_SPAWN_CHDIR, .path = "/nonexistent-lightc" },
    };
    expect_step_error(chdir_fails, 2, LC_ERR_NOENT, 1);
    const lc_spawn_action dup_fails[] = {
        { .kind = LC_SPAWN_DUP2, .fd = 41, .from = 200 },
    };
    expect_step_error(dup_fails, 1, LC_ERR_BADF, 0);
    const lc_spawn_action fchdir_fails[] = {
        { .kind = LC_SPAWN_SETSID },
        { .kind = LC_SPAWN_CLOSE, .fd = 200 },
        { .kind = LC_SPAWN_FCHDIR, .fd = (int32_t)file },
    };
    expect_step_error(fchdir_fails, 3, LC_ERR_NOTDIR, 2);
    const lc_spawn_action open_fails[] = {
        { .kind = LC_SPAWN_OPEN, .fd = 5, .path = "/nonexistent-lightc", .flags = O_RDONLY },
    };
    expect_step_error(open_fails, 1, LC_ERR_NOENT, 0);
    const lc_spawn_action then_exec_fails[] = {
        { .kind = LC_SPAWN_CHDIR, .path = "/" },
    };
    lc_spawn_options options = { .path = "nonexistent-lightc", .argv = true_argv, .envp = no_env };
    lc_spawn_result result;
    TEST_ASSERT_EQ(lc_process_spawn(&options, then_exec_fails, 1, &result).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(result.failed_step, 1);
    expect_no_child();
    (void)lc_kernel_close_file((int32_t)file);
}

/* What lc_process_spawn refuses, with no child made and no fd opened. */
static void test_invalid_arguments(void) {
    fd_set_of before = own_fds();
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env };
    lc_spawn_result result;
    TEST_ASSERT_EQ(lc_process_spawn(NULL, NULL, 0, &result).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(result.pid, -1);
    lc_spawn_options no_path = { .argv = true_argv, .envp = no_env };
    TEST_ASSERT_EQ(lc_process_spawn(&no_path, NULL, 0, &result).error, LC_ERR_INVAL);
    lc_spawn_options bad_flag = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = 0x4 };
    TEST_ASSERT_EQ(lc_process_spawn(&bad_flag, NULL, 0, &result).error, LC_ERR_INVAL);
    lc_spawn_options pidfd = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    TEST_ASSERT_EQ(lc_process_spawn(&pidfd, NULL, 0, NULL).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_process_spawn(&options, NULL, 1, &result).error, LC_ERR_INVAL);
    lc_spawn_action one = { .kind = LC_SPAWN_SETSID };
    TEST_ASSERT_EQ(lc_process_spawn(&options, &one, (size_t)INT32_MAX + 1, &result).error, LC_ERR_INVAL);
    const lc_spawn_action bad[][1] = {
        { { .kind = (lc_spawn_action_kind)0 } },
        { { .kind = (lc_spawn_action_kind)8 } },
        { { .kind = LC_SPAWN_OPEN, .fd = 3, .flags = O_RDONLY } },
        { { .kind = LC_SPAWN_CHDIR } },
        { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 9, .last = 8 } },
        { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = -1, .last = 8 } },
        { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = 8, .flags = 1 } },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        result.failed_step = 99;
        TEST_ASSERT_EQ(lc_process_spawn(&options, bad[i], 1, &result).error, LC_ERR_INVAL);
        TEST_ASSERT_EQ(result.failed_step, -1);
    }
    expect_no_child();
    fd_set_of after = own_fds();
    TEST_ASSERT(fd_same(&before, &after));
}

/* ===== lc_process_spawn: the child it makes ===== */

/* A program that exits with 7 is reaped through the pidfd, which is
 * close-on-exec and waits until the end with lc_wait_fd, or by pid
 * without LC_SPAWN_PIDFD, when pidfd is -1. */
static void test_spawn_runs_the_program_and_reaps_it(void) {
    char *const argv[] = { "sh", "-c", "exit 7", NULL };
    lc_spawn_options options = { .path = SH, .argv = argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    lc_result r = lc_process_spawn(&options, NULL, 0, &result);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)result.pid);
    TEST_ASSERT(result.pid > 0);
    TEST_ASSERT_EQ(result.failed_step, -1);
    TEST_REQUIRE(result.pidfd >= 0);
    TEST_ASSERT(is_cloexec(result.pidfd));
    lc_result ready = lc_wait_fd(result.pidfd, LC_POLLIN, LC_DEADLINE_NEVER);
    TEST_ASSERT_OK(ready);
    lc_wait_status s;
    r = lc_process_wait(result.pidfd, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)result.pid);
    TEST_ASSERT_EQ(s.state, LC_CHILD_EXITED);
    TEST_ASSERT_EQ(s.code, 7);
    (void)lc_kernel_close_file(result.pidfd);

    options.flags = 0;
    r = lc_process_spawn(&options, NULL, 0, &result);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(result.pidfd, -1);
    r = lc_process_wait_pid(result.pid, 0, &s);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(s.code, 7);

    r = lc_process_spawn(&options, NULL, 0, NULL);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_OK(lc_process_wait_pid((int32_t)r.value, 0, &s));
    TEST_ASSERT_EQ(s.code, 7);
    expect_no_child();
}

/*
 * The actions make the child: its stdin and stdout the pipes, its stderr
 * /dev/null opened as fd 2, its working directory /, a session it leads,
 * and from fd 3 up nothing: neither an fd of this process's without
 * O_CLOEXEC, nor the spawn's pipe, which is close-on-exec. An fd that the
 * child copies onto itself keeps its number and loses close-on-exec.
 */
static void test_actions_shape_the_child(void) {
    lc_sysret leak = lc_kernel_open_file("/dev/null", O_RDONLY, 0);   /* no O_CLOEXEC */
    lc_sysret passed = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(leak >= 0 && passed >= 0);
    const lc_spawn_action more[] = {
        { .kind = LC_SPAWN_OPEN, .fd = 2, .path = "/dev/null", .flags = O_WRONLY },
        { .kind = LC_SPAWN_CHDIR, .path = "/" },
        { .kind = LC_SPAWN_SETSID },
        { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX },
    };
    cat_child c;
    TEST_REQUIRE(start_cat(&c, more, 4, 0, 0, 0));
    fd_set_of fds;
    TEST_ASSERT(proc_fds(c.pid, &fds));
    fd_set_of want = { { 0 }, 0 };
    fd_add(&want, 0);
    fd_add(&want, 1);
    fd_add(&want, 2);
    TEST_ASSERT(fd_same(&fds, &want));
    char path[64], link[256];
    proc_path(path, sizeof path, c.pid, "cwd");
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, path, link, sizeof link);
    TEST_ASSERT_EQ(n, (lc_sysret)1);
    TEST_ASSERT_EQ(link[0], '/');
    TEST_ASSERT_EQ(stat_field(c.pid, 1), (int64_t)lc_kernel_get_process_id());
    TEST_ASSERT_EQ(stat_field(c.pid, 2), (int64_t)c.pid);   /* its own group */
    TEST_ASSERT_EQ(stat_field(c.pid, 3), (int64_t)c.pid);   /* and session */
    finish_cat(&c);

    /* Without the range, the fd without O_CLOEXEC goes with the child; the
     * close-on-exec one only where it is copied onto itself. */
    const lc_spawn_action keep[] = {
        { .kind = LC_SPAWN_DUP2, .fd = (int32_t)passed, .from = (int32_t)passed },
    };
    TEST_REQUIRE(start_cat(&c, keep, 1, 0, 0, 0));
    TEST_ASSERT(proc_fds(c.pid, &fds));
    TEST_ASSERT(fd_has(&fds, (int32_t)leak));
    TEST_ASSERT(fd_has(&fds, (int32_t)passed));
    TEST_ASSERT(is_cloexec((int32_t)passed));   /* the caller's own is as it was */
    finish_cat(&c);
    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, 0));
    TEST_ASSERT(proc_fds(c.pid, &fds));
    TEST_ASSERT(fd_has(&fds, (int32_t)leak));
    TEST_ASSERT(!fd_has(&fds, (int32_t)passed));
    finish_cat(&c);
    (void)lc_kernel_close_file((int32_t)leak);
    (void)lc_kernel_close_file((int32_t)passed);
}

/* LC_SPAWN_OPEN makes the fd it names, with the open's flags and mode: a
 * file that sh's echo writes as its stdout. */
static void test_open_action_makes_the_fd_it_names(void) {
    make_files_dir();
    const char *path = FILES "/out";
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
    const lc_spawn_action actions[] = {
        { .kind = LC_SPAWN_OPEN, .fd = 1, .path = path, .flags = O_WRONLY | O_CREAT | O_EXCL,
          .mode = 0600 },
    };
    char *const argv[] = { "sh", "-c", "echo spawned", NULL };
    lc_spawn_options options = { .path = SH, .argv = argv, .envp = no_env };
    lc_spawn_result result;
    TEST_REQUIRE_OK(lc_process_spawn(&options, actions, 1, &result));
    lc_wait_status s;
    TEST_ASSERT_OK(lc_process_wait_pid(result.pid, 0, &s));
    TEST_ASSERT_EQ(s.code, 0);
    char text[64];
    TEST_ASSERT_EQ(read_text(path, text, sizeof text), (int64_t)8);
    TEST_ASSERT_STR_EQ(text, 8, "spawned\n", 8);
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat(path, &info));
    TEST_ASSERT_EQ(info.mode, (uint16_t)0600);
    /* A second spawn's O_EXCL open fails: the file is the first's. */
    TEST_ASSERT_EQ(lc_process_spawn(&options, actions, 1, &result).error, LC_ERR_EXIST);
    TEST_ASSERT_EQ(result.failed_step, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, path, 0);
}

/* The two fds the spawn's pipe will take: the two lowest that are free,
 * as the pipe is the first fd the call makes. */
static void next_two_fds(int32_t *read_end, int32_t *write_end) {
    int32_t fd = 0;
    while (is_open(fd)) fd++;
    *read_end = fd++;
    while (is_open(fd)) fd++;
    *write_end = fd;
}

/*
 * The pipe that carries the child's errno is no fd of the caller's, so the
 * actions see it as not open, whatever they do to its number: a copy from
 * it, or from the pipe's read end, which the child closes first, gives
 * EBADF; a close of it, a range over it, a copy onto it and an open as it
 * leave the report to come, so an exec that fails after them still gives
 * its errno, not a start.
 */
static void test_the_report_outlives_actions_on_its_fd(void) {
    int32_t r_fd, w_fd;
    next_two_fds(&r_fd, &w_fd);
    lc_spawn_options options = { .path = "/nonexistent-lightc", .argv = true_argv, .envp = no_env };
    lc_spawn_result result;
    const lc_spawn_action from_report[] = { { .kind = LC_SPAWN_DUP2, .fd = 60, .from = w_fd } };
    TEST_ASSERT_EQ(lc_process_spawn(&options, from_report, 1, &result).error, LC_ERR_BADF);
    TEST_ASSERT_EQ(result.failed_step, 0);
    const lc_spawn_action from_read_end[] = { { .kind = LC_SPAWN_DUP2, .fd = 60, .from = r_fd } };
    TEST_ASSERT_EQ(lc_process_spawn(&options, from_read_end, 1, &result).error, LC_ERR_BADF);
    const lc_spawn_action fchdir_report[] = { { .kind = LC_SPAWN_FCHDIR, .fd = w_fd } };
    TEST_ASSERT_EQ(lc_process_spawn(&options, fchdir_report, 1, &result).error, LC_ERR_BADF);

    const lc_spawn_action over[][3] = {
        { { .kind = LC_SPAWN_CLOSE, .fd = w_fd }, { .kind = LC_SPAWN_CLOSE, .fd = r_fd },
          { .kind = LC_SPAWN_SETSID } },
        { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 0, .last = UINT32_MAX },
          { .kind = LC_SPAWN_CLOSE_RANGE, .fd = w_fd, .last = w_fd },
          { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX, .flags = LC_CLOSE_RANGE_CLOEXEC } },
        { { .kind = LC_SPAWN_DUP2, .fd = w_fd, .from = 1 }, { .kind = LC_SPAWN_DUP2, .fd = w_fd + 1, .from = 1 },
          { .kind = LC_SPAWN_DUP2, .fd = 0, .from = 1 } },
        { { .kind = LC_SPAWN_OPEN, .fd = w_fd, .path = "/dev/null", .flags = O_RDONLY },
          { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX },
          { .kind = LC_SPAWN_OPEN, .fd = 3, .path = "/dev/null", .flags = O_RDONLY } },
    };
    for (size_t i = 0; i < sizeof over / sizeof over[0]; i++) {
        result.failed_step = 99;
        TEST_ASSERT_EQ(lc_process_spawn(&options, over[i], 3, &result).error, LC_ERR_NOENT);
        TEST_ASSERT_EQ(result.failed_step, 3);
    }
    expect_no_child();
}

/* ===== Signals ===== */

/* A child spawned once the shutdown signals are set up, as
 * lc_lifecycle_shutdown_fd sets them up, which blocks SIGTERM and SIGINT
 * in the calling thread, starts with neither blocked: SigBlk 0. The
 * caller's thread keeps them blocked, and a SIGTERM ends the child. */
static void test_child_after_the_shutdown_setup_blocks_nothing(void) {
    set_own_mask(0);
    lc_result fd = lc_lifecycle_shutdown_fd(0);
    TEST_REQUIRE_OK(fd);
    uint64_t shutdown = signal_bit(LC_SIGTERM) | signal_bit(LC_SIGINT);
    TEST_ASSERT_EQ(own_mask(), shutdown);
    cat_child c;
    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, 0));
    uint64_t blocked = 99;
    TEST_ASSERT(status_mask(c.pid, "SigBlk:", &blocked));
    TEST_ASSERT_EQ(blocked, (uint64_t)0);
    TEST_ASSERT_EQ(own_mask(), shutdown);
    TEST_ASSERT_OK(lc_pidfd_send_signal(c.pidfd, LC_SIGTERM));
    /* A child that blocked SIGTERM would not end: kill it after 5 s. */
    int64_t deadline = lc_time_now_ns(LC_CLOCK_MONOTONIC) + 5000000000LL;
    lc_result ended = lc_wait_fd(c.pidfd, LC_POLLIN, deadline);
    TEST_ASSERT_OK(ended);
    if (lc_is_err(ended)) (void)lc_pidfd_send_signal(c.pidfd, SIGKILL);
    lc_wait_status s;
    TEST_ASSERT_OK(lc_process_wait(c.pidfd, 0, &s));
    TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
    TEST_ASSERT_EQ(s.signal, LC_SIGTERM);
    (void)lc_kernel_close_file(c.in);
    (void)lc_kernel_close_file(c.out);
    (void)lc_kernel_close_file(c.pidfd);
    (void)lc_kernel_close_file((int32_t)fd.value);
}

/* The same after lc_lifecycle_enable_shutdown_signals, whose watcher is a
 * thread that runs beside the spawn: it has started when the call
 * returns, so no thread starts during the clone. */
static void test_child_after_the_shutdown_watcher_blocks_nothing(void) {
    set_own_mask(0);
    TEST_REQUIRE_OK(lc_lifecycle_enable_shutdown_signals());
    cat_child c;
    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, 0));
    uint64_t blocked = 99;
    TEST_ASSERT(status_mask(c.pid, "SigBlk:", &blocked));
    TEST_ASSERT_EQ(blocked, (uint64_t)0);
    finish_cat(&c);
}

/* What the caller blocked itself stays blocked in the child: SIGUSR1, and
 * SIGTERM where the caller had blocked it before the shutdown setup, which
 * then blocked SIGINT alone. LC_SPAWN_SET_MASK gives the child its mask
 * instead, whatever the caller's. */
static void test_child_keeps_what_the_caller_blocked(void) {
    uint64_t own = signal_bit(LC_SIGUSR1) | signal_bit(LC_SIGTERM);
    set_own_mask(own);
    lc_result fd = lc_lifecycle_shutdown_fd(0);
    TEST_REQUIRE_OK(fd);
    TEST_ASSERT_EQ(own_mask(), own | signal_bit(LC_SIGINT));
    cat_child c;
    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, 0));
    uint64_t blocked = 0;
    TEST_ASSERT(status_mask(c.pid, "SigBlk:", &blocked));
    TEST_ASSERT_EQ(blocked, own);
    finish_cat(&c);

    uint64_t chosen = signal_bit(TEST_SIGUSR2) | signal_bit(LC_SIGINT);
    TEST_REQUIRE(start_cat(&c, NULL, 0, LC_SPAWN_SET_MASK, chosen, 0));
    TEST_ASSERT(status_mask(c.pid, "SigBlk:", &blocked));
    TEST_ASSERT_EQ(blocked, chosen);
    finish_cat(&c);
    TEST_ASSERT_EQ(own_mask(), own | signal_bit(LC_SIGINT));
    (void)lc_kernel_close_file((int32_t)fd.value);
}

static void ignore_this(int signo) {
    (void)signo;
}

/* A signal the caller ignores stays ignored in the child, as across an
 * exec, unless default_signals names it; one it handles takes its default
 * action there, and the caller's handlers stay its own. */
static void test_ignored_signals_stay_ignored(void) {
    TEST_REQUIRE_OK(lc_signal_ignore(TEST_SIGUSR2));
    TEST_REQUIRE_OK(lc_signal_ignore(LC_SIGPIPE));
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, ignore_this));
    cat_child c;
    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, 0));
    uint64_t ignored = 0, caught = 99;
    TEST_ASSERT(status_mask(c.pid, "SigIgn:", &ignored));
    TEST_ASSERT_EQ(ignored & (signal_bit(TEST_SIGUSR2) | signal_bit(LC_SIGPIPE) | signal_bit(LC_SIGUSR1)),
                   signal_bit(TEST_SIGUSR2) | signal_bit(LC_SIGPIPE));
    TEST_ASSERT(status_mask(c.pid, "SigCgt:", &caught));
    TEST_ASSERT_EQ(caught & signal_bit(LC_SIGUSR1), (uint64_t)0);
    finish_cat(&c);

    TEST_REQUIRE(start_cat(&c, NULL, 0, 0, 0, signal_bit(LC_SIGPIPE) | signal_bit(LC_SIGUSR1)));
    TEST_ASSERT(status_mask(c.pid, "SigIgn:", &ignored));
    TEST_ASSERT_EQ(ignored & (signal_bit(TEST_SIGUSR2) | signal_bit(LC_SIGPIPE)), signal_bit(TEST_SIGUSR2));
    finish_cat(&c);

    lc_kernel_sigaction now = { 0 };
    TEST_ASSERT_EQ(lc_syscall4(SYS_rt_sigaction, LC_SIGUSR1, 0, (int64_t)&now, 8), (lc_sysret)0);
    TEST_ASSERT(now.handler == (void *)(uintptr_t)ignore_this);
    TEST_ASSERT_EQ(lc_syscall4(SYS_rt_sigaction, LC_SIGPIPE, 0, (int64_t)&now, 8), (lc_sysret)0);
    TEST_ASSERT(now.handler == SIG_IGN);
}

/* --- A signal before the exec --- */

#define FIFO FILES "/fifo"

static volatile int32_t usr1_handled;
static _Atomic(int32_t) signaller_running;

static void count_usr1(int signo) {
    (void)signo;
    usr1_handled = usr1_handled + 1;
}

/* The pid of a child of process parent, from /proc/<pid>/stat, or -1. */
static int32_t find_child(int32_t parent) {
    lc_sysret dir = lc_kernel_open_file("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return -1;
    int32_t found = -1;
    _Alignas(8) uint8_t entries[4096];
    lc_sysret n;
    while (found < 0 && (n = lc_kernel_read_directory((int32_t)dir, entries, sizeof entries)) > 0) {
        for (lc_sysret at = 0; at < n && found < 0;) {
            const struct linux_dirent64 *e = (const struct linux_dirent64 *)(entries + at);
            at += e->d_reclen;
            int64_t pid = name_number(e->d_name);
            if (pid > 0 && pid != parent && stat_field((int32_t)pid, 1) == parent) found = (int32_t)pid;
        }
    }
    (void)lc_kernel_close_file((int32_t)dir);
    return found;
}

/* The thread that finds the spawned child, sends it SIGUSR1 while the
 * child waits in its action, an open of the FIFO, with every signal
 * blocked, and then opens the FIFO's other end, which lets the child go
 * on. It opens it whether it found the child or not, so the child never
 * waits for ever. */
static int32_t signaller(void *arg) {
    int32_t parent = (int32_t)(intptr_t)arg;
    atomic_store(&signaller_running, 1);
    int32_t child = -1;
    int64_t start = lc_time_start_timer();
    while ((child = find_child(parent)) < 0 && lc_time_elapsed_milliseconds(start) < 5000)
        lc_time_sleep_milliseconds(1);
    if (child > 0) (void)lc_kernel_send_signal(child, LC_SIGUSR1);
    lc_sysret fd = lc_kernel_open_file(FIFO, O_WRONLY | O_CLOEXEC, 0);
    if (fd >= 0) (void)lc_kernel_close_file((int32_t)fd);
    return child > 0 ? 0 : 1;
}

/*
 * A signal that reaches the child before its exec, while its actions run
 * with every signal blocked, waits until the mask is set, and then takes
 * its default action, which for SIGUSR1 ends the child: the caller's
 * handler for it never runs, neither in the child, where with CLONE_VM it
 * would count in the caller's memory, nor in the caller. The spawn
 * reports a start, as the child sent no errno, and the wait says how the
 * child ended.
 */
static void test_a_signal_before_the_exec_takes_its_default_action(void) {
    make_files_dir();
    (void)lc_kernel_unlinkat(AT_FDCWD, FIFO, 0);
    TEST_REQUIRE_EQ(lc_kernel_mknodat(AT_FDCWD, FIFO, S_IFIFO | 0600, 0), (lc_sysret)0);
    set_own_mask(0);
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGUSR1, count_usr1));
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, signaller, (void *)(intptr_t)lc_kernel_get_process_id()));
    while (atomic_load(&signaller_running) == 0) lc_time_sleep_milliseconds(1);

    const lc_spawn_action actions[] = {
        { .kind = LC_SPAWN_OPEN, .fd = 3, .path = FIFO, .flags = O_RDONLY },
        { .kind = LC_SPAWN_CLOSE, .fd = 3 },
    };
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    lc_result r = lc_process_spawn(&options, actions, 2, &result);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(lc_thread_join_result(&thread).value, (int64_t)0);
    if (lc_is_ok(r)) {
        lc_wait_status s;
        TEST_ASSERT_OK(lc_process_wait(result.pidfd, 0, &s));
        TEST_ASSERT_EQ(s.state, LC_CHILD_KILLED);
        TEST_ASSERT_EQ(s.signal, LC_SIGUSR1);
        (void)lc_kernel_close_file(result.pidfd);
    }
    TEST_ASSERT_EQ(usr1_handled, 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, FIFO, 0);
}

/* ===== Threads ===== */

#define SPAWNERS        4
#define SPAWNS_EACH     25
#define WORKERS         2

static _Atomic(int32_t) threads_running;
static _Atomic(int32_t) workers_stop;
static _Atomic(int32_t) spawn_failures;

static int clone_set_flag(void *arg) {
    *(volatile int32_t *)arg = 1;
    return 0;
}

/* Does a child of CLONE_VM | CLONE_VFORK run in the caller's memory? Not
 * under qemu-user, which makes it a fork. */
static bool clone_vm_shares_memory(void) {
    static _Alignas(16) uint8_t stack[16384];
    volatile int32_t flag = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    clone_set_flag, (void *)&flag);
    if (pid < 0) return false;
    (void)lc_process_wait_pid((int32_t)pid, 0, NULL);
    return flag == 1;
}

/* Under qemu-user a spawn is a fork of the emulator, which hangs now and
 * then while another thread of the guest is in a system call of its own
 * (tests/stress_spawn.c says more): there the threads take turns, each
 * round of a worker and each spawn with its wait holding `turn`, so that
 * the others wait for it, and make no other call, while one spawns. */
static lc_mutex turn = LC_MUTEX_INIT;
static bool take_turns;

static void begin_turn(void) {
    if (take_turns) lc_mutex_lock(&turn);
}

static void end_turn(void) {
    if (take_turns) lc_mutex_unlock(&turn);
}

/* Allocate, free and log until told to stop. */
static int32_t allocating_worker(void *arg) {
    (void)arg;
    atomic_fetch_add(&threads_running, 1);
    void *held[8] = { 0 };
    for (uint32_t round = 0; atomic_load_explicit(&workers_stop, memory_order_relaxed) == 0; round++) {
        begin_turn();
        uint32_t slot = round % 8;
        lc_heap_free(held[slot]);
        lc_result_ptr p = lc_heap_allocate(16 + (round * 97) % 5000);
        held[slot] = lc_ptr_is_ok(p) ? p.value : NULL;
        lc_log(LC_LOG_INFO, "test_spawn worker round");
        end_turn();
        if (take_turns) lc_time_sleep_microseconds(200);   /* let a spawner have the turn */
    }
    for (int i = 0; i < 8; i++) lc_heap_free(held[i]);
    return 0;
}

/* Spawn true SPAWNS_EACH times, each reaped through its pidfd, once every
 * thread runs. */
static int32_t spawner(void *arg) {
    int32_t total = (int32_t)(intptr_t)arg;
    atomic_fetch_add(&threads_running, 1);
    while (atomic_load(&threads_running) < total) lc_time_sleep_microseconds(100);
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    const lc_spawn_action actions[] = { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX } };
    for (int i = 0; i < SPAWNS_EACH; i++) {
        lc_spawn_result result;
        lc_wait_status s;
        begin_turn();
        if (lc_is_err(lc_process_spawn(&options, actions, 1, &result)) ||
            lc_is_err(lc_process_wait(result.pidfd, 0, &s)) || s.state != LC_CHILD_EXITED || s.code != 0)
            atomic_fetch_add(&spawn_failures, 1);
        if (result.pidfd >= 0) (void)lc_kernel_close_file(result.pidfd);
        end_turn();
    }
    return 0;
}

/* Threads spawn at once beside threads that allocate and log, and every
 * spawn starts its program, which exits 0, with no fd left behind; under
 * qemu-user they take turns. */
static void test_spawns_from_threads_beside_allocating_threads(void) {
    take_turns = !clone_vm_shares_memory();
    lc_sysret null = lc_kernel_open_file("/dev/null", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(null >= 0);
    lc_log_set_output((int32_t)null);
    fd_set_of before = own_fds();
    lc_thread threads[SPAWNERS + WORKERS];
    int32_t total = SPAWNERS + WORKERS;
    for (int i = 0; i < WORKERS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], allocating_worker, NULL));
    for (int i = WORKERS; i < total; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], spawner, (void *)(intptr_t)total));
    for (int i = WORKERS; i < total; i++) lc_thread_join(&threads[i]);
    atomic_store(&workers_stop, 1);
    for (int i = 0; i < WORKERS; i++) lc_thread_join(&threads[i]);
    TEST_ASSERT_EQ(atomic_load(&spawn_failures), 0);
    expect_no_child();
    fd_set_of after = own_fds();
    TEST_ASSERT(fd_same(&before, &after));
}

static int32_t spawn_from_small_stack(void *arg) {
    (void)arg;
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env };
    lc_spawn_result result;
    if (lc_is_err(lc_process_spawn(&options, NULL, 0, &result))) return 1;
    lc_wait_status s;
    if (lc_is_err(lc_process_wait_pid(result.pid, 0, &s)) || s.code != 0) return 2;
    options.path = "/nonexistent-lightc";
    return lc_process_spawn(&options, NULL, 0, &result).error == LC_ERR_NOENT ? 0 : 3;
}

/* The child's stack is the spawn's own, not the caller's: a thread with
 * the smallest stack spawns. */
static void test_spawn_from_a_thread_with_a_small_stack(void) {
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create_with_stack(&thread, spawn_from_small_stack, NULL,
                                                LC_THREAD_MIN_STACK_SIZE));
    TEST_ASSERT_EQ(lc_thread_join_result(&thread).value, (int64_t)0);
}

/* --- A fork that holds a copy of the pipe --- */

#define HOLDERS        48
#define HOLD_MS        3000
#define SPAWN_LIMIT_MS 1000

static volatile int32_t *holders_release;   /* a page shared with the holders */
static _Atomic(int32_t) holders_made;

/* Fork HOLDERS children, one each millisecond, each of which holds copies
 * of every fd open at its fork, among them, now and then, a spawn's pipe,
 * until released or HOLD_MS has passed. */
static int32_t forker(void *arg) {
    (void)arg;
    atomic_fetch_add(&threads_running, 1);
    for (int i = 0; i < HOLDERS; i++) {
        lc_sysret pid = lc_kernel_fork();
        if (pid == 0) {
            int64_t start = lc_time_start_timer();
            while (*holders_release == 0 && lc_time_elapsed_milliseconds(start) < HOLD_MS)
                lc_time_sleep_milliseconds(5);
            lc_kernel_exit(0);
        }
        if (pid > 0) atomic_fetch_add(&holders_made, 1);
        lc_time_sleep_milliseconds(1);
    }
    return 0;
}

/*
 * Another thread's fork while a spawn is under way gives its child copies
 * of the spawn's pipe, which it holds until it execs or exits. Where the
 * spawn's child runs in the caller's memory, the clone returns once that
 * child has execed or exited, and the spawn reads its pipe without
 * waiting for every copy to close: no spawn takes as long as a holder
 * lives. Under qemu-user the clone is a fork, the spawn must wait for the
 * pipe's end, and the test skips.
 */
static void test_a_fork_holding_the_pipe_does_not_hold_the_spawn(void) {
    if (!clone_vm_shares_memory())
        TEST_SKIP("a clone of CLONE_VM | CLONE_VFORK is a fork here: qemu-user makes it one");
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(page != MAP_FAILED);
    holders_release = page;
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, forker, NULL));
    while (atomic_load(&threads_running) < 1) lc_time_sleep_microseconds(100);
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    int64_t slowest = 0;
    int spawns = 0;
    while (atomic_load(&holders_made) < HOLDERS && spawns < 2000) {
        int64_t start = lc_time_start_timer();
        lc_spawn_result result;
        lc_result r = lc_process_spawn(&options, NULL, 0, &result);
        int64_t took = lc_time_elapsed_milliseconds(start);
        if (took > slowest) slowest = took;
        TEST_ASSERT_OK(r);
        if (lc_is_err(r)) break;
        lc_wait_status s;
        TEST_ASSERT_OK(lc_process_wait(result.pidfd, 0, &s));
        (void)lc_kernel_close_file(result.pidfd);
        spawns++;
    }
    *holders_release = 1;
    lc_thread_join(&thread);
    lc_wait_status s;
    while (lc_is_ok(lc_process_wait_pid(-1, 0, &s))) {
    }
    TEST_ASSERT(spawns > 0);
    TEST_ASSERT(slowest < SPAWN_LIMIT_MS);
    if (slowest >= SPAWN_LIMIT_MS) {
        _test_print_text("  the slowest spawn took ");
        lc_print_signed(TEST_FD, slowest);
        _test_print_text(" ms\n");
    }
}

/* ===== lc_close_range and lc_close_all_except ===== */

/* Make fds first to last copies of /dev/null, close-on-exec or not. */
static bool open_fds(int32_t first, int32_t last, bool cloexec) {
    lc_sysret null = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
    if (null < 0) return false;
    bool ok = true;
    for (int32_t fd = first; fd <= last; fd++)
        if (fd != null && lc_kernel_duplicate_fd((int32_t)null, fd, cloexec ? O_CLOEXEC : 0) != fd) ok = false;
    if (null < first || null > last) (void)lc_kernel_close_file((int32_t)null);
    else if (!cloexec) (void)lc_kernel_fcntl((int32_t)null, F_SETFD, 0);
    return ok;
}

/* lc_close_range closes the fds of its range and no other, or marks them
 * close-on-exec, and refuses first above last and a flag of no kind. */
static void close_range_does_its_range(void) {
    TEST_REQUIRE(open_fds(20, 29, false));
    TEST_ASSERT_OK(lc_close_range(22, 25, 0));
    for (int32_t fd = 20; fd <= 29; fd++) TEST_ASSERT_EQ(is_open(fd), fd < 22 || fd > 25);
    TEST_ASSERT_OK(lc_close_range(26, 27, LC_CLOSE_RANGE_CLOEXEC));
    for (int32_t fd = 26; fd <= 29; fd++) TEST_ASSERT_EQ(is_cloexec(fd), fd <= 27);
    TEST_ASSERT(is_open(26) && is_open(27));
    TEST_ASSERT_OK(lc_close_range(28, 28, LC_CLOSE_RANGE_UNSHARE));
    TEST_ASSERT(!is_open(28) && is_open(29));
    TEST_ASSERT_OK(lc_close_range(20, UINT32_MAX, 0));
    for (int32_t fd = 20; fd < FD_SPAN; fd++) TEST_ASSERT(!is_open(fd));
    TEST_ASSERT_OK(lc_close_range(500, 400000, 0));   /* nothing open there */
    TEST_ASSERT_EQ(lc_close_range(10, 9, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_close_range(3, 9, 1).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_close_range(3, 9, 1U << 3).error, LC_ERR_INVAL);
}

/* The listed fds stay as they were and every other is closed, or marked:
 * a list out of order, with an fd twice, an entry of -1 and one of an fd
 * that is not open. 0, 1 and 2 are listed, as test.h writes to 1. An fd
 * the suite was started with, as CI's runners hand it some, counts as
 * open before, as the marking leaves it open. */
static void close_all_except_keeps_the_list(void) {
    fd_set_of before = own_fds();
    TEST_REQUIRE(open_fds(3, 40, false));
    TEST_REQUIRE(open_fds(70, 72, true));
    const int32_t keep[] = { 30, 7, -1, 7, 2, 0, 1, 72, 1000, 33 };
    TEST_ASSERT_OK(lc_close_all_except(keep, sizeof keep / sizeof keep[0], LC_CLOSE_RANGE_CLOEXEC));
    for (int32_t fd = 3; fd < FD_SPAN; fd++) {
        bool kept = fd == 7 || fd == 30 || fd == 33 || fd == 72;
        bool was = (fd <= 40) || (fd >= 70 && fd <= 72) || fd_has(&before, fd);
        TEST_ASSERT_EQ(is_open(fd), was);
        if (was) TEST_ASSERT_EQ(is_cloexec(fd), !kept || fd == 72);
    }
    TEST_ASSERT(!is_cloexec(1));
    TEST_ASSERT_OK(lc_close_all_except(keep, sizeof keep / sizeof keep[0], 0));
    fd_set_of left = own_fds();
    fd_set_of want = { { 0 }, 0 };
    const int32_t open_now[] = { 0, 1, 2, 7, 30, 33, 72 };
    for (size_t i = 0; i < sizeof open_now / sizeof open_now[0]; i++) fd_add(&want, open_now[i]);
    TEST_ASSERT(fd_same(&left, &want));
    fd_set_of listed;
    TEST_ASSERT(proc_fds(lc_kernel_get_process_id(), &listed));
    TEST_ASSERT(fd_same(&listed, &want));
    TEST_ASSERT_EQ(lc_close_all_except(NULL, 1, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_close_all_except(keep, 1, 1).error, LC_ERR_INVAL);

    /* With no list, every fd: in a child, which says by its status. */
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        if (lc_is_err(lc_close_all_except(NULL, 0, 0))) lc_kernel_exit(1);
        for (int32_t fd = 0; fd < FD_SPAN; fd++)
            if (is_open(fd)) lc_kernel_exit(2);
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(pid > 0);
    lc_wait_status s;
    TEST_ASSERT_OK(lc_process_wait_pid((int32_t)pid, 0, &s));
    TEST_ASSERT_EQ(s.code, 0);
}

static void test_close_range_closes_its_range(void) {
    close_range_does_its_range();
}

/* lc_close_all_except leaves exactly the listed fds open. */
static void test_close_all_except_keeps_exactly_the_list(void) {
    close_all_except_keeps_the_list();
}

/* Both, where a filter answers close_range with ENOSYS: what
 * /proc/self/fd lists. The spawn's LC_SPAWN_CLOSE_RANGE too, in its child,
 * which the filter holds as well: the child has only its three. */
static void test_close_without_close_range(void) {
    REQUIRE_SECCOMP();
    static const int64_t calls[] = { SYS_close_range };
    static const int32_t errors[] = { LC_ERR_NOSYS };
    TEST_REQUIRE(refuse(calls, errors, 1));
    TEST_ASSERT_EQ(lc_kernel_close_range(3, 3, 0), -(lc_sysret)LC_ERR_NOSYS);
    close_range_does_its_range();
    close_all_except_keeps_the_list();
    lc_sysret leak = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    TEST_REQUIRE(leak >= 0);
    const lc_spawn_action more[] = { { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 2, .last = UINT32_MAX } };
    cat_child c;
    TEST_REQUIRE(start_cat(&c, more, 1, 0, 0, 0));
    fd_set_of fds, want = { { 0 }, 0 };
    TEST_ASSERT(proc_fds(c.pid, &fds));
    fd_add(&want, 0);
    fd_add(&want, 1);
    TEST_ASSERT(fd_same(&fds, &want));
    finish_cat(&c);
    lc_spawn_options options = { .path = "/nonexistent-lightc", .argv = true_argv, .envp = no_env };
    lc_spawn_result result;
    TEST_ASSERT_EQ(lc_process_spawn(&options, more, 1, &result).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(result.failed_step, 1);
}

/* The same where it answers EPERM, as some sandboxes answer what they do
 * not know. */
static void test_close_where_close_range_is_not_permitted(void) {
    REQUIRE_SECCOMP();
    static const int64_t calls[] = { SYS_close_range };
    static const int32_t errors[] = { LC_ERR_PERM };
    TEST_REQUIRE(refuse(calls, errors, 1));
    close_range_does_its_range();
    close_all_except_keeps_the_list();
}

/* Both where neither close_range nor /proc can be had: each fd below
 * RLIMIT_NOFILE, one at a time. */
static void test_close_without_close_range_or_proc(void) {
    REQUIRE_SECCOMP();
    TEST_REQUIRE(open_fds(3, 40, false));   /* before openat goes */
    static const int64_t calls[] = { SYS_close_range, SYS_openat };
    static const int32_t errors[] = { LC_ERR_NOSYS, LC_ERR_NOENT };
    TEST_REQUIRE(refuse(calls, errors, 2));
    TEST_ASSERT_OK(lc_close_range(22, 25, 0));
    for (int32_t fd = 20; fd <= 29; fd++) TEST_ASSERT_EQ(is_open(fd), fd < 22 || fd > 25);
    const int32_t keep[] = { 30, 7, -1, 7, 2, 0, 1, 1000, 33 };
    TEST_ASSERT_OK(lc_close_all_except(keep, sizeof keep / sizeof keep[0], LC_CLOSE_RANGE_CLOEXEC));
    TEST_ASSERT(is_cloexec(3) && is_cloexec(40) && !is_cloexec(30) && !is_cloexec(1));
    TEST_ASSERT_OK(lc_close_all_except(keep, sizeof keep / sizeof keep[0], 0));
    fd_set_of left = own_fds(), want = { { 0 }, 0 };
    const int32_t open_now[] = { 0, 1, 2, 7, 30, 33 };
    for (size_t i = 0; i < sizeof open_now / sizeof open_now[0]; i++) fd_add(&want, open_now[i]);
    TEST_ASSERT(fd_same(&left, &want));
}

/* Where close_range refuses CLOSE_RANGE_CLOEXEC with EINVAL, as Linux 5.10
 * does: the marks are made through /proc/self/fd, while a close, which
 * the kernel would take, gives EINVAL, as a filter that answers every
 * call so makes it. */
static void test_cloexec_without_close_range_cloexec(void) {
    REQUIRE_SECCOMP();
    TEST_REQUIRE(open_fds(20, 29, false));
    static const int64_t calls[] = { SYS_close_range };
    static const int32_t errors[] = { LC_ERR_INVAL };
    TEST_REQUIRE(refuse(calls, errors, 1));
    TEST_ASSERT_OK(lc_close_range(22, 25, LC_CLOSE_RANGE_CLOEXEC));
    for (int32_t fd = 20; fd <= 29; fd++) TEST_ASSERT_EQ(is_cloexec(fd), fd >= 22 && fd <= 25);
    const int32_t keep[] = { 0, 1, 2, 21 };
    TEST_ASSERT_OK(lc_close_all_except(keep, 4, LC_CLOSE_RANGE_CLOEXEC));
    for (int32_t fd = 20; fd <= 29; fd++) TEST_ASSERT_EQ(is_cloexec(fd), fd != 21);
    TEST_ASSERT_EQ(lc_close_range(22, 25, 0).error, LC_ERR_INVAL);
    TEST_ASSERT(is_open(22));
}

/* lc_kernel_close_range passes its three arguments. */
static void test_kernel_close_range(void) {
    TEST_REQUIRE(open_fds(20, 23, false));
    TEST_ASSERT_EQ(lc_kernel_close_range(21, 22, 0), (lc_sysret)0);
    TEST_ASSERT(is_open(20) && !is_open(21) && !is_open(22) && is_open(23));
    TEST_ASSERT_EQ(lc_kernel_close_range(23, 23, CLOSE_RANGE_CLOEXEC), (lc_sysret)0);
    TEST_ASSERT(is_cloexec(23));
    TEST_ASSERT_EQ(lc_kernel_close_range(23, 20, 0), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_close_range(20, 23, 1U << 5), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT(is_open(20));
}

#ifdef LC_FAULTINJECT
/* In the faultinject build: a spawn whose pipe, stack or clone fails
 * returns that error, with no child made, no fd left and the mask as it
 * was; and lc_close_range without close_range or /proc, as fault rules
 * refuse them. */
static void spawn_fails_with(int64_t nr, int32_t error) {
    lc_fault_reset();
    fd_set_of before = own_fds();
    uint64_t mask = own_mask();
    lc_fault_rule rule = { .nr = nr, .nth = 1, .count = 1, .error = error };
    TEST_REQUIRE_OK(lc_fault_arm(&rule));
    lc_spawn_options options = { .path = TRUE, .argv = true_argv, .envp = no_env, .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    TEST_ASSERT_EQ(lc_process_spawn(&options, NULL, 0, &result).error, error);
    TEST_ASSERT_EQ(result.pid, -1);
    TEST_ASSERT_EQ(result.pidfd, -1);
    TEST_ASSERT_EQ(result.failed_step, -1);
    lc_fault_reset();
    expect_no_child();
    fd_set_of after = own_fds();
    TEST_ASSERT(fd_same(&before, &after));
    TEST_ASSERT_EQ(own_mask(), mask);
}

static void test_spawn_that_cannot_start(void) {
    set_own_mask(signal_bit(LC_SIGUSR1));
    spawn_fails_with(SYS_pipe2, LC_ERR_MFILE);
    spawn_fails_with(SYS_mmap, LC_ERR_NOMEM);
    spawn_fails_with(SYS_clone, LC_ERR_AGAIN);
    spawn_fails_with(SYS_rt_sigprocmask, LC_ERR_INVAL);
}

static void test_close_under_fault_rules(void) {
    lc_fault_reset();
    lc_fault_rule no_close_range = { .nr = SYS_close_range, .nth = 1, .count = 0, .error = LC_ERR_NOSYS };
    TEST_REQUIRE_OK(lc_fault_arm(&no_close_range));
    close_range_does_its_range();
    close_all_except_keeps_the_list();
    TEST_REQUIRE(open_fds(3, 40, false));
    lc_fault_rule no_proc = { .nr = SYS_openat, .nth = 1, .count = 0, .error = LC_ERR_NOENT };
    TEST_REQUIRE_OK(lc_fault_arm(&no_proc));
    TEST_ASSERT_OK(lc_close_range(22, 25, 0));
    for (int32_t fd = 20; fd <= 29; fd++) TEST_ASSERT_EQ(is_open(fd), fd < 22 || fd > 25);
    lc_fault_reset();
}
#endif

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    TEST_RUN(test_exec_failure_returns_its_errno);
    TEST_RUN(test_action_failure_names_its_step);
    TEST_RUN(test_invalid_arguments);
    TEST_RUN(test_spawn_runs_the_program_and_reaps_it);
    TEST_RUN(test_actions_shape_the_child);
    TEST_RUN(test_open_action_makes_the_fd_it_names);
    TEST_RUN(test_the_report_outlives_actions_on_its_fd);

    TEST_RUN(test_child_after_the_shutdown_setup_blocks_nothing);
    TEST_RUN(test_child_after_the_shutdown_watcher_blocks_nothing);
    TEST_RUN(test_child_keeps_what_the_caller_blocked);
    TEST_RUN(test_ignored_signals_stay_ignored);
    TEST_RUN(test_a_signal_before_the_exec_takes_its_default_action);

    TEST_RUN(test_spawns_from_threads_beside_allocating_threads);
    TEST_RUN(test_spawn_from_a_thread_with_a_small_stack);
    TEST_RUN(test_a_fork_holding_the_pipe_does_not_hold_the_spawn);

    TEST_RUN(test_close_range_closes_its_range);
    TEST_RUN(test_close_all_except_keeps_exactly_the_list);
    TEST_RUN(test_close_without_close_range);
    TEST_RUN(test_close_where_close_range_is_not_permitted);
    TEST_RUN(test_close_without_close_range_or_proc);
    TEST_RUN(test_cloexec_without_close_range_cloexec);
    TEST_RUN(test_kernel_close_range);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_spawn_that_cannot_start);
    TEST_RUN(test_close_under_fault_rules);
#endif
    return test_main();
}
