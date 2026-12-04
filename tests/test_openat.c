/*
 * test_openat — paths confined to a root, and a tree walk that never
 * follows a symlink.
 *
 * lc_kernel_openat2 and lc_openat_in open a path in a root with openat2's
 * RESOLVE_IN_ROOT: "..", "/" and symlinks, absolute ones too, stay in it,
 * and a magic link fails with LC_ERR_LOOP. Without openat2, which a
 * seccomp filter stands in for here, lc_openat_in fails with the filter's
 * errno and opens nothing. lc_file_write_all_at with LC_FILE_WRITE_IN_ROOT
 * writes in a root so. lc_directory_walk visits a tree depth first, with
 * an fd per level, and visits each symlink as one, also one that a rename
 * swaps in for a directory while it walks.
 *
 * Each test makes the files it needs under build/test_openat.dir, from
 * the source root, where ninja test runs the suite, and removes them.
 *
 * Under qemu-user: qemu 8.2, which CI runs, has no openat2 and gives
 * ENOSYS, so the tests that need openat2 skip there, and
 * test_openat_in_fails_closed_enosys checks lc_openat_in against qemu's
 * own ENOSYS, with no filter; a later qemu, as 11.1, passes openat2 to the
 * host, and there that test skips instead, as qemu-user runs no seccomp
 * filter.
 * test_openat_in_fails_closed_eperm needs a filter, and
 * test_walk_same_mount_bind_and_tmpfs unshare(CLONE_NEWUSER), which fails
 * in qemu-user's threaded process, so both skip under any qemu.
 */

#include "test.h"
#include <lightc/format.h>
#include <lightc/io.h>
#include <lightc/probe.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

#define BASE     "build/test_openat.dir"
#define ROOT     BASE "/root"
#define OUTSIDE  BASE "/outside"

/* --- seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them --- */

#define PR_SET_NO_NEW_PRIVS      38
#define SECCOMP_SET_MODE_FILTER  1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_ERRNO        0x00050000u
#define SECCOMP_RET_ALLOW        0x7fff0000u
#define BPF_LD_W_ABS             0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K                0x06    /* BPF_RET | BPF_K */
#define RLIMIT_NOFILE            7       /* the same on both arches */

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

/* Makes system call nr fail with error in this process from now on, and
 * lets every other call through: true if the filter is in place. */
static bool refuse(int64_t nr, int32_t error) {
    const bpf_insn filter[6] = {
        { BPF_LD_W_ABS, 0, 0, 4 },                        /* arch */
        { BPF_JEQ_K, 0, 2, AUDIT_ARCH_THIS },
        { BPF_LD_W_ABS, 0, 0, 0 },                        /* nr */
        { BPF_JEQ_K, 1, 0, (uint32_t)nr },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | (uint32_t)error },
    };
    bpf_program program = { 6, filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    return lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) == 0;
}

/* Does a seccomp filter work here? A child installs one that allows every
 * call of this arch and kills the process on any other: qemu-user, which
 * refuses it or hands it to its own process, makes the child exit 1 or
 * die. */
static bool seccomp_works(void) {
    static const bpf_insn allow_all[4] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        bpf_program all = { 4, allow_all };
        (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        lc_kernel_exit(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &all) == 0 ? 0 : 1);
    }
    int32_t status = 1;
    if (pid > 0) (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    return status == 0;
}

/* Each test runs in a process of its own, so the probe's answer is this
 * test's. */
#define REQUIRE_OPENAT2()                                                    \
    do {                                                                     \
        if (lc_probe_kernel(LC_KFEAT_OPENAT2).error != 0)                    \
            TEST_SKIP("openat2 is not there: an older qemu-user, as 8.2, gives ENOSYS for it"); \
    } while (0)

/* --- Files --- */

static bool is_dot(const char *name) {
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

/*
 * Remove name, relative to dirfd, and everything in it, following no
 * symlink: a test's own rm -rf, which does not use the walk it tests. It
 * goes through the levels by fds, recursively, so a chain as deep as the
 * depth test's is removed too. A directory of mode 0 is given 0700 first.
 */
static bool remove_in(int32_t dirfd, const char *name) {
    lc_sysret ret = lc_kernel_unlinkat(dirfd, name, 0);
    if (ret == 0 || ret == -LC_ERR_NOENT) return true;
    if (ret != -LC_ERR_ISDIR && ret != -LC_ERR_PERM) return false;
    (void)lc_kernel_fchmodat(dirfd, name, 0700, 0);
    lc_sysret fd = lc_kernel_open_file_at(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return false;
    lc_directory dir;
    dir.fd = (int32_t)fd;
    dir.error = 0;
    dir.filled = 0;
    dir.position = 0;
    dir.done = false;
    bool ok = true;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry))
        if (!is_dot(entry.name) && !remove_in(dir.fd, entry.name)) ok = false;
    if (dir.error) ok = false;
    lc_directory_close(&dir);
    return lc_kernel_unlinkat(dirfd, name, AT_REMOVEDIR) == 0 && ok;
}

static bool make_dir(int32_t dirfd, const char *name) {
    return lc_kernel_mkdirat(dirfd, name, 0755) == 0;
}

static bool make_file(int32_t dirfd, const char *name, const char *text) {
    lc_sysret fd = lc_kernel_open_file_at(dirfd, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    size_t length = lc_string_length(text);
    bool ok = lc_kernel_write_all((int32_t)fd, text, length) == (lc_sysret)length;
    lc_kernel_close_file((int32_t)fd);
    return ok;
}

static bool make_link(int32_t dirfd, const char *name, const char *target) {
    return lc_kernel_symlinkat(target, dirfd, name) == 0;
}

static int32_t open_dir(const char *path) {
    return (int32_t)lc_kernel_open_file(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
}

/* Does fd read text, and nothing more? It closes fd. */
static bool fd_holds(int64_t fd, const char *text) {
    if (fd < 0) return false;
    char buf[64];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, buf, sizeof buf);
    lc_kernel_close_file((int32_t)fd);
    size_t length = lc_string_length(text);
    return n == (lc_sysret)length && lc_bytes_compare(buf, text, length) == 0;
}

/* Does the file at path, relative to dirfd, hold text, and nothing more? */
static bool file_holds(int32_t dirfd, const char *path, const char *text) {
    return fd_holds(lc_kernel_open_file_at(dirfd, path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0), text);
}

/* The type of what is at path, relative to dirfd, not following a symlink
 * there: LC_DT_UNKNOWN when nothing is. */
static uint8_t type_at(int32_t dirfd, const char *path) {
    lc_file_info info;
    (void)lc_file_stat_at(dirfd, path, AT_SYMLINK_NOFOLLOW, &info);
    return info.type;
}

/* How many fds the process has open, of the first 4096. */
static int32_t open_fds(void) {
    int32_t count = 0;
    for (int32_t fd = 0; fd < 4096; fd++)
        if (lc_kernel_fcntl(fd, F_GETFD, 0) >= 0) count++;
    return count;
}

/* The absolute path of the current directory into buf, of size bytes. */
static bool current_directory(char *buf, size_t size) {
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, "/proc/self/cwd", buf, size - 1);
    if (n <= 0 || (size_t)n >= size - 1) return false;
    buf[n] = '\0';
    return true;
}

/*
 * The root and what is outside it:
 *
 *   BASE/secret            "outside": what a lookup that leaves ROOT finds
 *   BASE/outside/          a directory outside ROOT
 *   ROOT/secret            "inside": what the same lookup finds in ROOT
 *   ROOT/outside/          ROOT's directory of that name
 *   ROOT/a/b/
 *   ROOT/a/up -> ../../secret       BASE/secret, unconfined
 *   ROOT/abs -> /secret
 *   ROOT/abs_dir -> /
 *   ROOT/abs_out -> the absolute path of BASE/secret
 *   ROOT/dangling -> /made_by_link
 *   ROOT/etc -> ../outside          BASE/outside, unconfined
 *   ROOT/etc_abs -> /outside
 */
static bool make_root(void) {
    if (!remove_in(AT_FDCWD, BASE) || !make_dir(AT_FDCWD, BASE)) return false;
    int32_t base = open_dir(BASE);
    if (base < 0) return false;
    static char absolute[4096];
    bool ok = current_directory(absolute, sizeof absolute - 64);
    if (ok) {
        lc_format f = lc_format_start(absolute + lc_string_length(absolute), 64);
        lc_format_add_text(&f, "/" BASE "/secret");
        lc_format_finish(&f);
    }
    ok = ok && make_file(base, "secret", "outside") && make_dir(base, "outside") && make_dir(base, "root");
    int32_t root = open_dir(ROOT);
    ok = ok && root >= 0 && make_file(root, "secret", "inside") && make_dir(root, "outside") &&
         make_dir(root, "a") && make_dir(root, "a/b") && make_link(root, "a/up", "../../secret") &&
         make_link(root, "abs", "/secret") && make_link(root, "abs_dir", "/") &&
         make_link(root, "abs_out", absolute) && make_link(root, "dangling", "/made_by_link") &&
         make_link(root, "etc", "../outside") && make_link(root, "etc_abs", "/outside");
    if (root >= 0) lc_kernel_close_file(root);
    lc_kernel_close_file(base);
    return ok;
}

static void remove_base(void) {
    TEST_ASSERT(remove_in(AT_FDCWD, BASE));
}

/* lc_openat_in(root, path, flags, 0), and the fd it gives, closed: does it
 * read text? */
static bool in_root_reads(int32_t root, const char *path, const char *text) {
    lc_result r = lc_openat_in(root, path, O_RDONLY, 0);
    return r.error == 0 && fd_holds(r.value, text);
}

/* ===== lc_kernel_openat2 ===== */

/* The wrapper passes how and its size as they are: a struct larger than
 * the kernel's is taken when its tail is 0, and refused with E2BIG when it
 * is not; one smaller than the first one's 24 bytes is EINVAL. The kernel
 * checks the fields: a mode without O_CREAT, and a resolve flag it does
 * not know, are EINVAL. */
static void test_openat2_passes_how_and_its_size(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);

    lc_open_how how = { .flags = O_RDONLY | O_CLOEXEC, .resolve = RESOLVE_IN_ROOT };
    TEST_ASSERT(fd_holds(lc_kernel_openat2(root, "../secret", &how, sizeof how), "inside"));
    struct { lc_open_how how; uint64_t later; } larger = { how, 0 };
    TEST_ASSERT(fd_holds(lc_kernel_openat2(root, "../secret", &larger.how, sizeof larger), "inside"));
    larger.later = 1;
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "../secret", &larger.how, sizeof larger), -LC_ERR_2BIG);
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "../secret", &how, 16), -LC_ERR_INVAL);

    how.mode = 0600;
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "secret", &how, sizeof how), -LC_ERR_INVAL);
    how.mode = 0;
    how.resolve = (uint64_t)1 << 40;
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "secret", &how, sizeof how), -LC_ERR_INVAL);

    /* The other resolve flags, and none, which is openat's lookup. */
    how.resolve = RESOLVE_BENEATH;
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "../secret", &how, sizeof how), -LC_ERR_XDEV);
    TEST_ASSERT(fd_holds(lc_kernel_openat2(root, "a/../secret", &how, sizeof how), "inside"));
    how.resolve = RESOLVE_NO_SYMLINKS;
    TEST_ASSERT_EQ(lc_kernel_openat2(root, "abs", &how, sizeof how), -LC_ERR_LOOP);
    how.resolve = 0;
    TEST_ASSERT(fd_holds(lc_kernel_openat2(root, "../secret", &how, sizeof how), "outside"));

    lc_kernel_close_file(root);
    remove_base();
}

/* ===== lc_openat_in ===== */

/* ".." at the top of the root stays there, and "/" is the root, however
 * many and wherever they are. Without confinement, the same path from the
 * same fd leaves it. */
static void test_openat_in_dot_dot_stays_in_root(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);

    TEST_ASSERT(fd_holds(lc_kernel_open_file_at(root, "../secret", O_RDONLY | O_CLOEXEC, 0), "outside"));
    static const char *const paths[] = {
        "secret", "../secret", "../../../../secret", "a/b/../../../../secret", "/secret",
        "/../secret", "a/../../secret", "/a/b/../../../secret",
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        if (!in_root_reads(root, paths[i], "inside")) {
            _test_print_text("  path: ");
            _test_print_text(paths[i]);
            _test_print_text("\n");
            TEST_ASSERT(in_root_reads(root, paths[i], "inside"));
        }
    }
    TEST_ASSERT_EQ(lc_openat_in(root, "../missing", O_RDONLY, 0).error, LC_ERR_NOENT);

    /* An O_PATH root, and AT_FDCWD in the root. */
    lc_sysret held = lc_kernel_open_file(ROOT, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(held >= 0);
    TEST_ASSERT(in_root_reads((int32_t)held, "../../secret", "inside"));
    int32_t here = open_dir(".");
    TEST_REQUIRE(here >= 0);
    TEST_REQUIRE_EQ(lc_kernel_fchdir((int32_t)held), 0);
    TEST_ASSERT(in_root_reads(AT_FDCWD, "../../secret", "inside"));
    TEST_REQUIRE_EQ(lc_kernel_fchdir(here), 0);

    lc_kernel_close_file(here);
    lc_kernel_close_file((int32_t)held);
    lc_kernel_close_file(root);
    remove_base();
}

/* A symlink is followed in the root: a relative one that climbs above it
 * and an absolute one both stay in it, and an absolute one to a path
 * outside finds that path in the root, where it is not. O_NOFOLLOW at the
 * end gives LC_ERR_LOOP, and O_PATH with it holds the symlink. Every fd is
 * close-on-exec. */
static void test_openat_in_symlinks_stay_in_root(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);

    TEST_ASSERT(fd_holds(lc_kernel_open_file_at(root, "a/up", O_RDONLY | O_CLOEXEC, 0), "outside"));
    TEST_ASSERT(fd_holds(lc_kernel_open_file_at(root, "abs_out", O_RDONLY | O_CLOEXEC, 0), "outside"));
    TEST_ASSERT(in_root_reads(root, "a/up", "inside"));
    TEST_ASSERT(in_root_reads(root, "abs", "inside"));
    TEST_ASSERT(in_root_reads(root, "abs_dir/secret", "inside"));
    TEST_ASSERT(in_root_reads(root, "abs_dir/../abs_dir/a/up", "inside"));
    TEST_ASSERT(in_root_reads(root, "a/b/../../abs", "inside"));
    TEST_ASSERT_EQ(lc_openat_in(root, "abs_out", O_RDONLY, 0).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(lc_openat_in(root, "abs", O_RDONLY | O_NOFOLLOW, 0).error, LC_ERR_LOOP);
    TEST_ASSERT_EQ(lc_openat_in(root, "etc", O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0).error, LC_ERR_NOTDIR);

    lc_result link = lc_openat_in(root, "abs", O_PATH | O_NOFOLLOW, 0);
    TEST_REQUIRE_OK(link);
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)link.value, &info));
    TEST_ASSERT_EQ(info.type, LC_DT_LNK);
    lc_sysret fd_flags = lc_kernel_fcntl((int32_t)link.value, F_GETFD, 0);
    TEST_ASSERT(fd_flags >= 0 && (fd_flags & FD_CLOEXEC));
    lc_kernel_close_file((int32_t)link.value);

    /* A directory through a symlink, then a name in it. */
    lc_result dir = lc_openat_in(root, "etc", O_RDONLY | O_DIRECTORY, 0);
    TEST_REQUIRE_OK(dir);
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)dir.value, &info));
    lc_file_info inside;
    TEST_ASSERT_OK(lc_file_stat(ROOT "/outside", &inside));
    TEST_ASSERT_EQ(info.inode, inside.inode);
    fd_flags = lc_kernel_fcntl((int32_t)dir.value, F_GETFD, 0);
    TEST_ASSERT(fd_flags >= 0 && (fd_flags & FD_CLOEXEC));
    lc_kernel_close_file((int32_t)dir.value);

    lc_kernel_close_file(root);
    remove_base();
}

/* A magic link of /proc leads to its file whatever the root, so it fails
 * with LC_ERR_LOOP, where openat follows it. */
static void test_openat_in_magic_links_fail(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    lc_sysret proc = lc_kernel_open_file("/proc/self", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(proc >= 0);
    lc_sysret mine = lc_kernel_open_file(BASE "/secret", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(mine >= 0);
    char fd_path[32];
    lc_format f = lc_format_start(fd_path, sizeof fd_path);
    lc_format_add_text(&f, "fd/");
    lc_format_add_signed(&f, mine);
    lc_format_finish(&f);

    TEST_ASSERT(fd_holds(lc_kernel_open_file_at((int32_t)proc, fd_path, O_RDONLY | O_CLOEXEC, 0), "outside"));
    TEST_ASSERT_EQ(lc_openat_in((int32_t)proc, fd_path, O_RDONLY, 0).error, LC_ERR_LOOP);
    static const char *const links[] = { "exe", "cwd", "root" };
    for (size_t i = 0; i < sizeof links / sizeof links[0]; i++) {
        lc_sysret plain = lc_kernel_open_file_at((int32_t)proc, links[i], O_PATH | O_CLOEXEC, 0);
        TEST_ASSERT(plain >= 0);
        if (plain >= 0) lc_kernel_close_file((int32_t)plain);
        TEST_ASSERT_EQ(lc_openat_in((int32_t)proc, links[i], O_RDONLY, 0).error, LC_ERR_LOOP);
        TEST_ASSERT_EQ(lc_openat_in((int32_t)proc, links[i], O_PATH, 0).error, LC_ERR_LOOP);
    }
    int32_t slash = open_dir("/");
    TEST_REQUIRE(slash >= 0);
    TEST_ASSERT_EQ(lc_openat_in(slash, "proc/self/exe", O_RDONLY, 0).error, LC_ERR_LOOP);
    TEST_ASSERT_EQ(lc_openat_in(slash, "/proc/self/cwd/" BASE "/secret", O_RDONLY, 0).error, LC_ERR_LOOP);

    lc_kernel_close_file(slash);
    lc_kernel_close_file((int32_t)mine);
    lc_kernel_close_file((int32_t)proc);
    remove_base();
}

/* O_CREAT makes the file in the root, at a ".." path and through a
 * dangling absolute symlink, with the mode less the umask. A mode without
 * O_CREAT, a mode outside 07777 and a flag openat2 does not know are
 * LC_ERR_INVAL, and make nothing; no flag is sign-extended on its way. */
static void test_openat_in_creates_in_root(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);
    (void)lc_kernel_umask(022);

    lc_result made = lc_openat_in(root, "../../made", O_WRONLY | O_CREAT | O_EXCL, 0640);
    TEST_REQUIRE_OK(made);
    lc_kernel_close_file((int32_t)made.value);
    lc_file_info info;
    TEST_ASSERT_OK(lc_file_stat(ROOT "/made", &info));
    TEST_ASSERT_EQ(info.mode, (uint16_t)0640);
    TEST_ASSERT_EQ(type_at(AT_FDCWD, BASE "/made"), LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(lc_openat_in(root, "/made", O_WRONLY | O_CREAT | O_EXCL, 0600).error, LC_ERR_EXIST);

    lc_result through = lc_openat_in(root, "dangling", O_WRONLY | O_CREAT, 0666);
    TEST_REQUIRE_OK(through);
    lc_kernel_close_file((int32_t)through.value);
    TEST_ASSERT_OK(lc_file_stat(ROOT "/made_by_link", &info));
    TEST_ASSERT_EQ(info.mode, (uint16_t)0644);

    TEST_ASSERT_EQ(lc_openat_in(root, "secret", O_RDONLY, 0644).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_openat_in(root, "new", O_WRONLY | O_CREAT, 010000).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(type_at(root, "new"), LC_DT_UNKNOWN);

    /* A flag openat2 does not know, bit 30 or bit 31: lc_openat_in passes
     * it on as openat2 takes it, which refuses it with EINVAL. qemu-user
     * drops the open flags it cannot translate for the host before the
     * kernel sees them, and there both open the file. */
    static const uint32_t unknown[] = { 0x40000000u, 0x80000000u };
    for (size_t i = 0; i < sizeof unknown / sizeof unknown[0]; i++) {
        int32_t flags = (int32_t)(unknown[i] | O_WRONLY | O_CREAT);
        lc_open_how how = { .flags = unknown[i] | O_WRONLY | O_CREAT | O_CLOEXEC, .mode = 0600,
                            .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS };
        lc_sysret bare = lc_kernel_openat2(root, "new", &how, sizeof how);
        if (bare >= 0) {
            lc_kernel_close_file((int32_t)bare);
            TEST_ASSERT_EQ(lc_kernel_unlinkat(root, "new", 0), 0);
            lc_result r = lc_openat_in(root, "new", flags, 0600);
            TEST_ASSERT_OK(r);
            if (lc_is_ok(r)) lc_kernel_close_file((int32_t)r.value);
            TEST_ASSERT_EQ(lc_kernel_unlinkat(root, "new", 0), 0);
        } else {
            TEST_ASSERT_EQ(bare, -LC_ERR_INVAL);
            TEST_ASSERT_EQ(lc_openat_in(root, "new", flags, 0600).error, LC_ERR_INVAL);
            TEST_ASSERT_EQ(type_at(root, "new"), LC_DT_UNKNOWN);
        }
    }

    lc_kernel_close_file(root);
    remove_base();
}

/*
 * Without openat2, lc_openat_in fails with the errno the kernel or the
 * filter gives, and opens nothing: not with openat, which the filter lets
 * through and which would have opened what was asked, outside the root
 * too. lc_file_write_all_at with LC_FILE_WRITE_IN_ROOT fails so too, and
 * writes nothing, plain or atomic.
 */
static void check_fails_closed(int32_t error) {
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);
    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_OPENAT2).error, error);
    int32_t fds = open_fds();

    static const char *const paths[] = { "secret", "../secret", "a/up", "abs" };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        lc_result r = lc_openat_in(root, paths[i], O_RDONLY, 0);
        TEST_ASSERT_EQ(r.error, error);
        TEST_ASSERT_EQ(r.value, 0);
    }
    TEST_ASSERT_EQ(lc_openat_in(root, "new", O_WRONLY | O_CREAT, 0600).error, error);
    TEST_ASSERT_EQ(lc_file_write_all_at(root, "secret", "changed", 7, 0600, LC_FILE_WRITE_IN_ROOT).error, error);
    TEST_ASSERT_EQ(lc_file_write_all_at(root, "etc/hosts", "changed", 7, 0600,
                                        LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_IN_ROOT).error, error);
    TEST_ASSERT_EQ(open_fds(), fds);
    TEST_ASSERT_EQ(type_at(root, "new"), LC_DT_UNKNOWN);
    TEST_ASSERT(file_holds(root, "secret", "inside"));
    TEST_ASSERT_EQ(type_at(AT_FDCWD, OUTSIDE "/hosts"), LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(type_at(root, "outside/hosts"), LC_DT_UNKNOWN);

    /* openat is there, and would have opened them. */
    TEST_ASSERT(fd_holds(lc_kernel_open_file_at(root, "../secret", O_RDONLY | O_CLOEXEC, 0), "outside"));
    lc_kernel_close_file(root);
}

static void test_openat_in_fails_closed_enosys(void) {
    TEST_REQUIRE(make_root());
    if (seccomp_works()) {
        TEST_REQUIRE(refuse(SYS_openat2, LC_ERR_NOSYS));
    } else if (lc_probe_kernel(LC_KFEAT_OPENAT2).error != LC_ERR_NOSYS) {
        remove_base();
        TEST_SKIP("no seccomp filter here to take openat2 away: qemu-user runs none");
    }
    check_fails_closed(LC_ERR_NOSYS);
    remove_base();
}

static void test_openat_in_fails_closed_eperm(void) {
    if (!seccomp_works())
        TEST_SKIP("no seccomp filter here to take openat2 away: qemu-user runs none");
    TEST_REQUIRE(make_root());
    TEST_REQUIRE(refuse(SYS_openat2, LC_ERR_PERM));
    check_fails_closed(LC_ERR_PERM);
    remove_base();
}

/*
 * openat2 gives EAGAIN where a ".." of the lookup meets a rename made
 * anywhere meanwhile: a thread renames a file back and forth while the test
 * opens a path with a ".." in it, through lc_openat_in, which tries again,
 * and through lc_kernel_openat2, which does not. lc_openat_in always
 * opens; how often the bare call gave EAGAIN is printed.
 */
#define RENAME_OPENS 3000

static volatile int32_t renames_stop;

static int32_t rename_back_and_forth(void *arg) {
    int32_t base = *(int32_t *)arg;
    while (!renames_stop) {
        (void)lc_kernel_renameat2(base, "r1", base, "r2", 0);
        (void)lc_kernel_renameat2(base, "r2", base, "r1", 0);
    }
    return 0;
}

static void test_openat_in_retries_eagain_of_renames(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t base = open_dir(BASE);
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(base >= 0 && root >= 0);
    TEST_REQUIRE(make_file(base, "r1", "r"));

    renames_stop = 0;
    lc_thread renamer;
    TEST_REQUIRE_OK(lc_thread_create(&renamer, rename_back_and_forth, &base));
    int32_t failed = 0, bare_again = 0;
    lc_open_how how = { .flags = O_RDONLY | O_CLOEXEC, .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS };
    for (int32_t i = 0; i < RENAME_OPENS; i++) {
        lc_result r = lc_openat_in(root, "a/b/../../../secret", O_RDONLY, 0);
        if (r.error != 0) failed++;
        else lc_kernel_close_file((int32_t)r.value);
        lc_sysret fd = lc_kernel_openat2(root, "a/b/../../../secret", &how, sizeof how);
        if (fd == -LC_ERR_AGAIN) bare_again++;
        else if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    }
    renames_stop = 1;
    lc_thread_join(&renamer);

    _test_print_text("  bare openat2 gave EAGAIN ");
    lc_print_signed(TEST_FD, bare_again);
    _test_print_text(" times in ");
    lc_print_signed(TEST_FD, RENAME_OPENS);
    _test_print_text("; lc_openat_in failed ");
    lc_print_signed(TEST_FD, failed);
    _test_print_text(" times\n");
    TEST_ASSERT_EQ(failed, 0);

    lc_kernel_close_file(root);
    lc_kernel_close_file(base);
    remove_base();
}

#ifdef LC_FAULTINJECT
/* Arm a rule that fails call nth of system call nr, and count calls from
 * there, with error: its id, or -1. */
static int64_t fail_calls(int64_t nr, uint32_t nth, uint32_t count, int32_t error) {
    lc_fault_rule rule = { .nr = nr, .nth = nth, .count = count, .error = error };
    lc_result r = lc_fault_arm(&rule);
    return r.error ? -1 : r.value;
}

/* EAGAIN is tried again, up to 32 calls of openat2 in all, after which
 * lc_openat_in gives LC_ERR_AGAIN; no other error is tried again, and no
 * call falls back to openat. A write in the root that gets LC_ERR_AGAIN
 * writes nothing. */
static void test_openat_in_eagain_tries_32_times(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);

    lc_fault_reset();
    int64_t again = fail_calls(SYS_openat2, 1, 31, LC_ERR_AGAIN);
    int64_t opens = fail_calls(SYS_openat, 1, 0, LC_ERR_IO);
    TEST_REQUIRE(again >= 0 && opens >= 0);
    TEST_ASSERT(in_root_reads(root, "../secret", "inside"));
    TEST_ASSERT_EQ(lc_fault_hits(again), 31);
    lc_fault_reset();

    again = fail_calls(SYS_openat2, 1, 0, LC_ERR_AGAIN);
    opens = fail_calls(SYS_openat, 1, 0, LC_ERR_IO);
    TEST_REQUIRE(again >= 0 && opens >= 0);
    TEST_ASSERT_EQ(lc_openat_in(root, "../secret", O_RDONLY, 0).error, LC_ERR_AGAIN);
    TEST_ASSERT_EQ(lc_fault_hits(again), 32);
    TEST_ASSERT_EQ(lc_file_write_all_at(root, "etc/hosts", "x", 1, 0644,
                                        LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_IN_ROOT).error, LC_ERR_AGAIN);
    TEST_ASSERT_EQ(lc_fault_hits(again), 64);
    TEST_ASSERT_EQ(lc_fault_hits(opens), 0);
    lc_fault_reset();

    int64_t once = fail_calls(SYS_openat2, 1, 1, LC_ERR_INTR);
    TEST_REQUIRE(once >= 0);
    TEST_ASSERT_EQ(lc_openat_in(root, "../secret", O_RDONLY, 0).error, LC_ERR_INTR);
    TEST_ASSERT_EQ(lc_fault_hits(once), 1);
    lc_fault_reset();
    TEST_ASSERT_EQ(type_at(root, "outside/hosts"), LC_DT_UNKNOWN);

    lc_kernel_close_file(root);
    remove_base();
}
#endif

/* ===== lc_file_write_all_at ===== */

/* With LC_FILE_WRITE_IN_ROOT, a write through ROOT's symlinks lands in
 * ROOT, plain or atomic: etc leads to BASE/outside without it, and to
 * ROOT/outside with it. A plain write follows a symlink at the end in the
 * root, or refuses it with LC_FILE_WRITE_NOFOLLOW; an atomic one replaces
 * it. LC_FILE_WRITE_EXISTING makes nothing. */
static void test_file_write_all_at_in_root(void) {
    REQUIRE_OPENAT2();
    TEST_REQUIRE(make_root());
    int32_t root = open_dir(ROOT);
    TEST_REQUIRE(root >= 0);
    const int32_t in_root = LC_FILE_WRITE_IN_ROOT;

    /* Unconfined, the fixture leads out. */
    TEST_ASSERT_OK(lc_file_write_all_at(root, "etc/escaped", "out", 3, 0644, 0));
    TEST_ASSERT(file_holds(AT_FDCWD, OUTSIDE "/escaped", "out"));

    lc_result r = lc_file_write_all_at(root, "etc/hosts", "hosts", 5, 0644, LC_FILE_WRITE_ATOMIC | in_root);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 5);
    TEST_ASSERT_OK(lc_file_write_all_at(root, "etc_abs/hostname", "name", 4, 0644, in_root));
    TEST_ASSERT_OK(lc_file_write_all_at(root, "/etc/resolv.conf", "dns", 3, 0644,
                                        LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC | in_root));
    TEST_ASSERT_OK(lc_file_write_all_at(root, "../../etc/../etc/../outside/up", "up", 2, 0600,
                                        LC_FILE_WRITE_ATOMIC | in_root));
    TEST_ASSERT(file_holds(root, "outside/hosts", "hosts"));
    TEST_ASSERT(file_holds(root, "outside/hostname", "name"));
    TEST_ASSERT(file_holds(root, "outside/resolv.conf", "dns"));
    TEST_ASSERT(file_holds(root, "outside/up", "up"));
    static const char *const names[] = { "hosts", "hostname", "resolv.conf", "up" };
    int32_t outside = open_dir(OUTSIDE);
    TEST_REQUIRE(outside >= 0);
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        TEST_ASSERT_EQ(type_at(outside, names[i]), LC_DT_UNKNOWN);

    /* A symlink at the end: followed in the root, refused, or replaced. */
    TEST_ASSERT_OK(lc_file_write_all_at(root, "abs", "followed", 8, 0644, in_root));
    TEST_ASSERT(file_holds(root, "secret", "followed"));
    TEST_ASSERT(file_holds(AT_FDCWD, BASE "/secret", "outside"));
    TEST_ASSERT_EQ(lc_file_write_all_at(root, "abs", "x", 1, 0644, LC_FILE_WRITE_NOFOLLOW | in_root).error,
                   LC_ERR_LOOP);
    TEST_ASSERT_EQ(lc_file_write_all_at(root, "a/up", "x", 1, 0644,
                                        LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NOFOLLOW | in_root).error,
                   LC_ERR_LOOP);
    TEST_ASSERT_OK(lc_file_write_all_at(root, "abs", "replaced", 8, 0644, LC_FILE_WRITE_ATOMIC | in_root));
    TEST_ASSERT_EQ(type_at(root, "abs"), LC_DT_REG);
    TEST_ASSERT(file_holds(root, "abs", "replaced"));
    TEST_ASSERT(file_holds(root, "secret", "followed"));

    TEST_ASSERT_EQ(lc_file_write_all_at(root, "etc/missing", "x", 1, 0644,
                                        LC_FILE_WRITE_EXISTING | in_root).error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(type_at(root, "outside/missing"), LC_DT_UNKNOWN);
    TEST_ASSERT_EQ(type_at(outside, "missing"), LC_DT_UNKNOWN);
    TEST_ASSERT_OK(lc_file_write_all_at(root, "etc/hosts", "again", 5, 0, LC_FILE_WRITE_EXISTING | in_root));
    TEST_ASSERT(file_holds(root, "outside/hosts", "again"));
    /* The magic links of a root that holds /proc. */
    int32_t slash = open_dir("/");
    TEST_REQUIRE(slash >= 0);
    TEST_ASSERT_EQ(lc_file_write_all_at(slash, "proc/self/cwd/" BASE "/x", "x", 1, 0644, in_root).error,
                   LC_ERR_LOOP);
    lc_kernel_close_file(slash);

    lc_kernel_close_file(outside);
    lc_kernel_close_file(root);
    remove_base();
}

/* Without LC_FILE_WRITE_IN_ROOT, path is relative to dirfd as openat has
 * it: an O_PATH dirfd works, and an absolute path does not use dirfd. A
 * flag lightc does not know is LC_ERR_INVAL. */
static void test_file_write_all_at_relative(void) {
    TEST_REQUIRE(make_root());
    lc_sysret base = lc_kernel_open_file(BASE, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(base >= 0);
    TEST_ASSERT_OK(lc_file_write_all_at((int32_t)base, "plain", "p", 1, 0644, 0));
    TEST_ASSERT_OK(lc_file_write_all_at((int32_t)base, "outside/atomic", "a", 1, 0644, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_OK(lc_file_write_all_at((int32_t)base, "root/../nosync", "n", 1, 0644,
                                        LC_FILE_WRITE_ATOMIC | LC_FILE_WRITE_NO_SYNC));
    TEST_ASSERT(file_holds(AT_FDCWD, BASE "/plain", "p"));
    TEST_ASSERT(file_holds(AT_FDCWD, OUTSIDE "/atomic", "a"));
    TEST_ASSERT(file_holds(AT_FDCWD, BASE "/nosync", "n"));

    static char absolute[4096];
    TEST_REQUIRE(current_directory(absolute, sizeof absolute - 64));
    lc_format f = lc_format_start(absolute + lc_string_length(absolute), 64);
    lc_format_add_text(&f, "/" BASE "/absolute");
    lc_format_finish(&f);
    TEST_ASSERT_OK(lc_file_write_all_at(-1, absolute, "abs", 3, 0644, LC_FILE_WRITE_ATOMIC));
    TEST_ASSERT_OK(lc_file_write_all_at(-1, absolute, "abs!", 4, 0644, 0));
    TEST_ASSERT(file_holds(AT_FDCWD, BASE "/absolute", "abs!"));
    TEST_ASSERT_EQ(lc_file_write_all_at((int32_t)base, "plain", "x", 1, 0644, 0x20).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_file_write_all_at((int32_t)base, "plain", "x", 1, 010000, 0).error, LC_ERR_INVAL);
    TEST_ASSERT(file_holds(AT_FDCWD, BASE "/plain", "p"));
    lc_kernel_close_file((int32_t)base);
    remove_base();
}

/* ===== lc_directory_walk =====
 *
 * WALK holds:
 *   a/a1  a/b/b1  c  e/  fifo
 *   l -> a   up -> ..   out -> ../outside   slash -> /
 * and OUTSIDE holds secret_out, which a walk that followed out would visit.
 */
#define WALK     BASE "/walk"

static bool make_walk(void) {
    if (!remove_in(AT_FDCWD, BASE) || !make_dir(AT_FDCWD, BASE) || !make_dir(AT_FDCWD, OUTSIDE) ||
        !make_dir(AT_FDCWD, WALK))
        return false;
    int32_t walk = open_dir(WALK);
    if (walk < 0) return false;
    bool ok = make_file(AT_FDCWD, OUTSIDE "/secret_out", "s") && make_dir(walk, "a") &&
              make_file(walk, "a/a1", "a1") && make_dir(walk, "a/b") && make_file(walk, "a/b/b1", "b1") &&
              make_file(walk, "c", "c") && make_dir(walk, "e") &&
              lc_kernel_mknodat(walk, "fifo", S_IFIFO | 0644, 0) == 0 &&
              make_link(walk, "l", "a") && make_link(walk, "up", "..") && make_link(walk, "out", "../outside") &&
              make_link(walk, "slash", "/");
    lc_kernel_close_file(walk);
    return ok;
}

/* What a recording visit saw. */
typedef struct {
    int32_t  visit;
    int32_t  error;
    uint32_t depth;
    uint8_t  type;
    bool     fd_open;
    bool     name_is_one;      /* name has no "/" (but the start's) */
    bool     same_by_name;     /* parent_fd and name give the entry: its inode */
    bool     same_by_fd;       /* fd is open on it */
    bool     cloexec;          /* the walk's fds, fd and parent_fd, are close-on-exec */
    char     path[600];
} visit_record;

#define RECORDS_MAX 1024
static visit_record records[RECORDS_MAX];
static int32_t record_count;

/* What the recording visit returns: for its LC_WALK_ERRORs, and at the
 * entry `at` of visit `at_visit`, `answer`; and LC_WALK_SKIP at the
 * LC_WALK_PRE of `skip`. With no_stat it makes no statx of its own, so
 * that a fault rule counts the walk's alone. */
typedef struct {
    const char *at;
    int32_t     at_visit;
    int32_t     answer;
    int32_t     on_error;
    const char *skip;
    bool        no_stat;
    int32_t     start_dirfd;   /* the dirfd the walk was given */
} policy;

static bool streq(const char *a, const char *b) {
    return lc_string_equal(a, lc_string_length(a), b, lc_string_length(b));
}

static int32_t record(const lc_directory_walk_entry *entry, void *arg) {
    const policy *p = arg;
    if (record_count < RECORDS_MAX) {
        visit_record *r = &records[record_count++];
        r->visit = entry->visit;
        r->error = entry->error;
        r->depth = entry->depth;
        r->type = entry->type;
        r->fd_open = entry->fd >= 0 && lc_kernel_fcntl(entry->fd, F_GETFD, 0) >= 0;
        r->cloexec = (entry->fd < 0 || (lc_kernel_fcntl(entry->fd, F_GETFD, 0) & FD_CLOEXEC)) &&
                     (entry->depth == 0 || (lc_kernel_fcntl(entry->parent_fd, F_GETFD, 0) & FD_CLOEXEC));
        r->name_is_one = entry->depth == 0 ||
                         lc_string_find_byte(entry->name, lc_string_length(entry->name), '/') < 0;
        if (lc_is_err(lc_directory_walk_path(entry, r->path, sizeof r->path))) r->path[0] = '?';
        lc_file_info by_name, by_fd;
        r->same_by_name = p->no_stat || entry->visit == LC_WALK_ERROR ||
            (lc_is_ok(lc_file_stat_at(entry->parent_fd, entry->name, AT_SYMLINK_NOFOLLOW, &by_name)) &&
             by_name.type == entry->type);
        r->same_by_fd = p->no_stat || entry->fd < 0 ||
            (lc_is_ok(lc_file_stat_fd(entry->fd, &by_fd)) &&
             lc_is_ok(lc_file_stat_at(entry->parent_fd, entry->name, AT_SYMLINK_NOFOLLOW, &by_name)) &&
             by_fd.inode == by_name.inode && by_fd.dev_minor == by_name.dev_minor);
        if (entry->depth == 0 && entry->parent_fd != p->start_dirfd) r->same_by_name = false;
    }
    if (entry->visit == LC_WALK_ERROR) return p->on_error;
    if (p->skip && entry->visit == LC_WALK_PRE && streq(records[record_count - 1].path, p->skip))
        return LC_WALK_SKIP;
    if (p->at && entry->visit == p->at_visit && streq(records[record_count - 1].path, p->at))
        return p->answer;
    return 0;
}

/* Walk path, relative to dirfd, with flags, recording each visit. */
static lc_result walk_recording(int32_t dirfd, const char *path, int32_t flags, policy *p) {
    record_count = 0;
    p->start_dirfd = dirfd;
    return lc_directory_walk(dirfd, path, flags, record, p);
}

/* The record of visit `visit` of path, or NULL; with how many there are. */
static const visit_record *find(int32_t visit, const char *path, int32_t *count) {
    const visit_record *found = NULL;
    int32_t n = 0;
    for (int32_t i = 0; i < record_count; i++) {
        if (records[i].visit == visit && streq(records[i].path, path)) {
            if (!found) found = &records[i];
            n++;
        }
    }
    if (count) *count = n;
    return found;
}

static int32_t index_of(const visit_record *r) {
    return (int32_t)(r - records);
}

/* Is path below dir, a path from the start: "." holds all. */
static bool below(const char *path, const char *dir) {
    if (streq(dir, ".")) return !streq(path, ".");
    size_t n = lc_string_length(dir);
    return lc_string_starts_with(path, lc_string_length(path), dir, n) && path[n] == '/';
}

static void check_record(int32_t visit, const char *path, uint8_t type, uint32_t depth) {
    int32_t count;
    const visit_record *r = find(visit, path, &count);
    if (count != 1) {
        _test_print_text("  visit ");
        lc_print_signed(TEST_FD, visit);
        _test_print_text(" of ");
        _test_print_text(path);
        _test_print_text(" made ");
        lc_print_signed(TEST_FD, count);
        _test_print_text(" times\n");
    }
    TEST_ASSERT_EQ(count, 1);
    if (!r) return;
    TEST_ASSERT_EQ(r->type, type);
    TEST_ASSERT_EQ(r->depth, depth);
    TEST_ASSERT_EQ(r->error, 0);
    TEST_ASSERT(r->name_is_one);
    TEST_ASSERT(r->same_by_name);
    TEST_ASSERT(r->same_by_fd);
    TEST_ASSERT(r->cloexec);
    TEST_ASSERT_EQ(r->fd_open, visit == LC_WALK_PRE || visit == LC_WALK_POST);
}

/* Every directory has its LC_WALK_PRE first and its LC_WALK_POST last of
 * every visit of it and below it, and nothing else between them; one that
 * has no LC_WALK_POST, as it was skipped, has no visit below it. */
static void check_nesting(void) {
    for (int32_t i = 0; i < record_count; i++) {
        if (records[i].visit != LC_WALK_PRE) continue;
        const visit_record *post = find(LC_WALK_POST, records[i].path, NULL);
        if (!post) {
            for (int32_t k = 0; k < record_count; k++) TEST_ASSERT(!below(records[k].path, records[i].path));
            continue;
        }
        int32_t j = index_of(post);
        TEST_ASSERT(j > i);
        for (int32_t k = 0; k < record_count; k++) {
            bool inside = below(records[k].path, records[i].path);
            if (k > i && k < j) TEST_ASSERT(inside);
            if (inside) TEST_ASSERT(k > i && k < j);
        }
    }
}

/* Each entry is visited once, depth first: a directory before and after
 * its entries, the rest once, with its type, its depth, a parent_fd and
 * name that give it, and, for a directory, an fd open on it, each fd of
 * the walk's close-on-exec. The start's
 * LC_WALK_PRE is the first visit and its LC_WALK_POST the last. The walk
 * closes every fd it opened. */
static void test_walk_visits_each_entry_in_order(void) {
    TEST_REQUIRE(make_walk());
    int32_t fds = open_fds();
    policy p = { .on_error = 0 };
    lc_result r = walk_recording(AT_FDCWD, WALK, 0, &p);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 12);
    TEST_ASSERT_EQ(record_count, 16);
    TEST_ASSERT_EQ(open_fds(), fds);

    check_record(LC_WALK_PRE, ".", LC_DT_DIR, 0);
    check_record(LC_WALK_POST, ".", LC_DT_DIR, 0);
    TEST_ASSERT(records[0].visit == LC_WALK_PRE && streq(records[0].path, "."));
    TEST_ASSERT(records[record_count - 1].visit == LC_WALK_POST && streq(records[record_count - 1].path, "."));
    static const char *const dirs[] = { "a", "a/b", "e" };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        uint32_t depth = streq(dirs[i], "a/b") ? 2 : 1;
        check_record(LC_WALK_PRE, dirs[i], LC_DT_DIR, depth);
        check_record(LC_WALK_POST, dirs[i], LC_DT_DIR, depth);
    }
    check_record(LC_WALK_LEAF, "a/a1", LC_DT_REG, 2);
    check_record(LC_WALK_LEAF, "a/b/b1", LC_DT_REG, 3);
    check_record(LC_WALK_LEAF, "c", LC_DT_REG, 1);
    check_record(LC_WALK_LEAF, "fifo", LC_DT_FIFO, 1);
    static const char *const links[] = { "l", "up", "out", "slash" };
    for (size_t i = 0; i < sizeof links / sizeof links[0]; i++)
        check_record(LC_WALK_LEAF, links[i], LC_DT_LNK, 1);
    check_nesting();

    /* The start as dirfd and ".", an O_PATH one too. */
    lc_sysret held = lc_kernel_open_file(WALK, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    TEST_REQUIRE(held >= 0);
    r = walk_recording((int32_t)held, ".", 0, &p);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 12);
    check_record(LC_WALK_LEAF, "a/b/b1", LC_DT_REG, 3);
    check_nesting();
    lc_kernel_close_file((int32_t)held);
    TEST_ASSERT_EQ(open_fds(), fds);
    remove_base();
}

/* No visit is of a file a symlink leads to: each of WALK's symlinks is an
 * LC_WALK_LEAF of LC_DT_LNK, and OUTSIDE's secret_out is never visited. A
 * start that is a symlink, a file or nothing is an LC_WALK_ERROR at depth
 * 0, which ends the walk with its error, or, skipped, with none. */
static void test_walk_never_follows_a_symlink(void) {
    TEST_REQUIRE(make_walk());
    policy p = { .on_error = 0 };
    TEST_ASSERT_OK(walk_recording(AT_FDCWD, WALK, 0, &p));
    uint32_t deepest = 0;
    for (int32_t i = 0; i < record_count; i++) {
        size_t n = lc_string_length(records[i].path);
        TEST_ASSERT(!lc_string_contains(records[i].path, n, "secret_out", 10));
        TEST_ASSERT(!below(records[i].path, "l") && !below(records[i].path, "up") &&
                    !below(records[i].path, "out") && !below(records[i].path, "slash"));
        if (records[i].depth > deepest) deepest = records[i].depth;
    }
    TEST_ASSERT_EQ(deepest, (uint32_t)3);

    static const struct { const char *start; int32_t error; } starts[] = {
        { WALK "/l", LC_ERR_NOTDIR }, { WALK "/slash", LC_ERR_NOTDIR },
        { WALK "/c", LC_ERR_NOTDIR }, { WALK "/missing", LC_ERR_NOENT },
    };
    for (size_t i = 0; i < sizeof starts / sizeof starts[0]; i++) {
        lc_result r = walk_recording(AT_FDCWD, starts[i].start, 0, &p);
        TEST_ASSERT_EQ(r.error, starts[i].error);
        TEST_ASSERT_EQ(r.value, 0);
        TEST_ASSERT_EQ(record_count, 1);
        TEST_ASSERT_EQ(records[0].visit, LC_WALK_ERROR);
        TEST_ASSERT_EQ(records[0].error, starts[i].error);
        TEST_ASSERT_EQ(records[0].depth, (uint32_t)0);
        TEST_ASSERT_EQ(records[0].type, LC_DT_UNKNOWN);
        TEST_ASSERT(!records[0].fd_open);
    }
    p.on_error = LC_WALK_SKIP;
    lc_result r = walk_recording(AT_FDCWD, WALK "/l", 0, &p);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    remove_base();
}

/*
 * A rename swaps a directory and a symlink to OUTSIDE while the walk goes
 * through their directory: a name the listing gave as a directory can be
 * the symlink by its open. No walk visits what OUTSIDE holds. A walk that
 * sees both names as symlinks met the swap between the listing and the
 * open: its open refused the symlink, and the statx after it gave its
 * type.
 *
 * First the visit itself swaps them, at the walk's first visit of any of
 * the entries of their directory, after the listing. When that entry is
 * not the directory, the name that was the directory comes later in the
 * listing and is a symlink by its open, so the walk meets the swap. When
 * it is the directory, the walk is already in it and does not, but the
 * swap makes the other name the directory for the next walk, whose first
 * entry is then the symlink. So at least every other walk meets the swap,
 * whatever order the listing gives: on ext4 it differs from one run to
 * the next. Then a thread swaps them again and again while the test walks; how
 * often a walk met that swap, and how often a walk that opens such a name
 * without O_NOFOLLOW, which the test makes too, escaped to OUTSIDE, are
 * printed, but depend on the machine, so neither is checked.
 */
#define SWAP       BASE "/swap"
#define SWAP_WALKS 1000
#define SWAP_FILES 60

static volatile int32_t swaps_stop;

static int32_t swap_back_and_forth(void *arg) {
    int32_t swap = *(int32_t *)arg;
    while (!swaps_stop) (void)lc_kernel_renameat2(swap, "d", swap, "s", RENAME_EXCHANGE);
    return 0;
}

typedef struct {
    int32_t escapes;      /* visits of what OUTSIDE holds */
    int32_t links;        /* visits of a symlink, in this walk */
    int32_t both_links;   /* walks that saw both names as symlinks */
    int32_t swap_fd;      /* where the visit swaps them, or -1 */
    bool    swapped;      /* in this walk */
} swap_counts;

static int32_t count_swap(const lc_directory_walk_entry *entry, void *arg) {
    swap_counts *c = arg;
    if (entry->visit == LC_WALK_ERROR) return LC_WALK_SKIP;
    if (streq(entry->name, "secret_out")) c->escapes++;
    if (entry->depth == 1 && entry->type == LC_DT_LNK) c->links++;
    if (c->swap_fd >= 0 && !c->swapped && entry->depth == 1 &&
        (entry->visit == LC_WALK_LEAF || entry->visit == LC_WALK_PRE)) {
        TEST_ASSERT_EQ(lc_kernel_renameat2(c->swap_fd, "d", c->swap_fd, "s", RENAME_EXCHANGE), 0);
        c->swapped = true;
    }
    return 0;
}

/* The walk without O_NOFOLLOW, of SWAP's own entries: true if it entered
 * OUTSIDE through one. */
static bool naive_walk_escapes(int32_t swap) {
    lc_sysret fd = lc_kernel_open_file_at(swap, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    lc_directory dir = { .fd = (int32_t)fd };
    bool escaped = false;
    lc_directory_entry entry;
    while (lc_directory_next(&dir, &entry)) {
        if (entry.type != LC_DT_DIR || is_dot(entry.name)) continue;
        lc_sysret child = lc_kernel_open_file_at(dir.fd, entry.name, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
        if (child < 0) continue;
        if (type_at((int32_t)child, "secret_out") == LC_DT_REG) escaped = true;
        lc_kernel_close_file((int32_t)child);
    }
    lc_directory_close(&dir);
    return escaped;
}

static void test_walk_never_follows_a_symlink_swapped_in(void) {
    TEST_REQUIRE(remove_in(AT_FDCWD, BASE) && make_dir(AT_FDCWD, BASE) && make_dir(AT_FDCWD, OUTSIDE));
    TEST_REQUIRE(make_file(AT_FDCWD, OUTSIDE "/secret_out", "s") && make_dir(AT_FDCWD, SWAP));
    int32_t swap = open_dir(SWAP);
    TEST_REQUIRE(swap >= 0);
    TEST_REQUIRE(make_dir(swap, "d") && make_file(swap, "d/inner", "i") && make_link(swap, "s", "../outside"));
    for (int32_t i = 0; i < SWAP_FILES; i++) {
        char name[16];
        lc_format f = lc_format_start(name, sizeof name);
        lc_format_add_text(&f, "f");
        lc_format_add_signed(&f, i);
        lc_format_finish(&f);
        TEST_REQUIRE(make_file(swap, name, ""));
    }

    swap_counts counts = { .swap_fd = swap };
    for (int32_t i = 0; i < 20; i++) {
        counts.links = 0;
        counts.swapped = false;
        TEST_ASSERT_OK(lc_directory_walk(swap, ".", 0, count_swap, &counts));
        TEST_ASSERT(counts.swapped);
        if (counts.links == 2) counts.both_links++;
    }
    _test_print_text("  in 20 walks that swap them: ");
    lc_print_signed(TEST_FD, counts.both_links);
    _test_print_text(" met the swap between the listing and the open\n");
    TEST_ASSERT(counts.both_links >= 10);
    TEST_ASSERT_EQ(counts.escapes, 0);

    swaps_stop = 0;
    lc_thread swapper;
    TEST_REQUIRE_OK(lc_thread_create(&swapper, swap_back_and_forth, &swap));
    counts = (swap_counts){ .swap_fd = -1 };
    int32_t failed = 0, naive = 0;
    for (int32_t i = 0; i < SWAP_WALKS; i++) {
        counts.links = 0;
        if (lc_is_err(lc_directory_walk(swap, ".", 0, count_swap, &counts))) failed++;
        if (counts.links == 2) counts.both_links++;
        if (naive_walk_escapes(swap)) naive++;
    }
    swaps_stop = 1;
    lc_thread_join(&swapper);

    _test_print_text("  in ");
    lc_print_signed(TEST_FD, SWAP_WALKS);
    _test_print_text(" walks: ");
    lc_print_signed(TEST_FD, counts.both_links);
    _test_print_text(" met the swap between the listing and the open; a walk without O_NOFOLLOW escaped ");
    lc_print_signed(TEST_FD, naive);
    _test_print_text(" times\n");
    TEST_ASSERT_EQ(counts.escapes, 0);
    TEST_ASSERT_EQ(failed, 0);
    lc_kernel_close_file(swap);
    remove_base();
}

/* LC_WALK_SKIP at a directory's LC_WALK_PRE passes over its entries and its
 * LC_WALK_POST. LC_WALK_STOP ends the walk with error 0, an error above 0
 * ends it with that error, and any other value with LC_ERR_INVAL: no visit
 * comes after, no LC_WALK_POST either, and every fd is closed. */
static void test_walk_skip_and_stop(void) {
    TEST_REQUIRE(make_walk());
    int32_t fds = open_fds();
    policy p = { .skip = "a" };
    lc_result r = walk_recording(AT_FDCWD, WALK, 0, &p);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 9);
    check_record(LC_WALK_PRE, "a", LC_DT_DIR, 1);
    TEST_ASSERT_NULL(find(LC_WALK_POST, "a", NULL));
    for (int32_t i = 0; i < record_count; i++) TEST_ASSERT(!below(records[i].path, "a"));
    check_nesting();

    static const struct { int32_t visit; const char *at; int32_t answer; int32_t error; } ends[] = {
        { LC_WALK_LEAF, "c", LC_WALK_STOP, 0 },
        { LC_WALK_LEAF, "c", 77, 77 },
        { LC_WALK_PRE, "a/b", LC_WALK_STOP, 0 },
        { LC_WALK_POST, "a/b", 4200, 4200 },
        { LC_WALK_LEAF, "fifo", -5, LC_ERR_INVAL },
        { LC_WALK_PRE, ".", -3, LC_ERR_INVAL },
    };
    for (size_t i = 0; i < sizeof ends / sizeof ends[0]; i++) {
        policy end = { .at = ends[i].at, .at_visit = ends[i].visit, .answer = ends[i].answer };
        r = walk_recording(AT_FDCWD, WALK, 0, &end);
        TEST_ASSERT_EQ(r.error, ends[i].error);
        const visit_record *last = &records[record_count - 1];
        TEST_ASSERT_EQ(last->visit, ends[i].visit);
        TEST_ASSERT(streq(last->path, ends[i].at));
        int32_t counted = 0;
        for (int32_t k = 0; k < record_count; k++)
            if (records[k].visit == LC_WALK_PRE || records[k].visit == LC_WALK_LEAF) counted++;
        TEST_ASSERT_EQ(r.value, counted);
        TEST_ASSERT_EQ(open_fds(), fds);
    }

    /* Refused before any system call. */
    record_count = 0;
    TEST_ASSERT_EQ(lc_directory_walk(AT_FDCWD, WALK, 2, record, &p).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_directory_walk(AT_FDCWD, WALK, 0, NULL, &p).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_directory_walk(AT_FDCWD, NULL, 0, record, &p).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(record_count, 0);
    remove_base();
}

/* A directory the walk may not read is an LC_WALK_ERROR of LC_ERR_ACCES,
 * with fd -1, which ends the walk with that error when visit returns 0 or
 * the error, and is passed over when it returns LC_WALK_SKIP. Root reads
 * any directory, so as root only the readable part is checked. */
static void test_walk_reports_errors(void) {
    TEST_REQUIRE(make_walk());
    int32_t walk = open_dir(WALK);
    TEST_REQUIRE(walk >= 0);
    TEST_REQUIRE(make_dir(walk, "locked") && make_file(walk, "locked/hidden", "h"));
    TEST_REQUIRE_EQ(lc_kernel_fchmodat(walk, "locked", 0, 0), 0);
    int32_t fds = open_fds();

    if (lc_kernel_getuid() != 0) {
        policy p = { .on_error = 0 };
        lc_result r = walk_recording(AT_FDCWD, WALK, 0, &p);
        TEST_ASSERT_EQ(r.error, LC_ERR_ACCES);
        const visit_record *last = &records[record_count - 1];
        TEST_ASSERT_EQ(last->visit, LC_WALK_ERROR);
        TEST_ASSERT_EQ(last->error, LC_ERR_ACCES);
        TEST_ASSERT(streq(last->path, "locked"));
        TEST_ASSERT_EQ(last->type, LC_DT_DIR);
        TEST_ASSERT_EQ(last->depth, (uint32_t)1);
        TEST_ASSERT(!last->fd_open);
        TEST_ASSERT_EQ(open_fds(), fds);

        p.on_error = LC_ERR_ACCES;
        TEST_ASSERT_EQ(walk_recording(AT_FDCWD, WALK, 0, &p).error, LC_ERR_ACCES);

        p.on_error = LC_WALK_SKIP;
        r = walk_recording(AT_FDCWD, WALK, 0, &p);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, 12);
        int32_t count;
        TEST_ASSERT(find(LC_WALK_ERROR, "locked", &count) != NULL && count == 1);
        TEST_ASSERT_NULL(find(LC_WALK_PRE, "locked", NULL));
        TEST_ASSERT_NULL(find(LC_WALK_LEAF, "locked/hidden", NULL));
        check_record(LC_WALK_LEAF, "a/b/b1", LC_DT_REG, 3);
        check_nesting();

        /* The start itself. */
        p.on_error = 0;
        r = walk_recording(AT_FDCWD, WALK "/locked", 0, &p);
        TEST_ASSERT_EQ(r.error, LC_ERR_ACCES);
        TEST_ASSERT_EQ(record_count, 1);
        TEST_ASSERT_EQ(records[0].depth, (uint32_t)0);
        TEST_ASSERT_EQ(open_fds(), fds);
    } else {
        policy p = { .on_error = 0 };
        lc_result r = walk_recording(AT_FDCWD, WALK, 0, &p);
        TEST_ASSERT_OK(r);
        check_record(LC_WALK_LEAF, "locked/hidden", LC_DT_REG, 2);
    }
    lc_kernel_close_file(walk);
    remove_base();
}

/* A chain of directories, "d" in "d", levels deep below path. */
static bool make_chain(const char *path, int32_t levels) {
    if (!make_dir(AT_FDCWD, path)) return false;
    int32_t fd = open_dir(path);
    for (int32_t i = 0; i < levels && fd >= 0; i++) {
        int32_t next = make_dir(fd, "d") ? (int32_t)lc_kernel_open_file_at(fd, "d", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0) : -1;
        lc_kernel_close_file(fd);
        fd = next;
    }
    if (fd < 0) return false;
    lc_kernel_close_file(fd);
    return true;
}

/* The walk enters directories down to depth LC_WALK_DEPTH_MAX: one below
 * it is an LC_WALK_ERROR of LC_ERR_FULL, which ends the walk, or, skipped,
 * leaves the rest of the walk as it was. The walk holds an fd per level,
 * LC_WALK_DEPTH_MAX + 1 at its deepest, and closes them all. */
#define DEEP     BASE "/deep"

static int32_t deepest_fds;

static int32_t count_deepest(const lc_directory_walk_entry *entry, void *arg) {
    (void)arg;
    if (entry->visit == LC_WALK_PRE && entry->depth == LC_WALK_DEPTH_MAX) deepest_fds = open_fds();
    return record(entry, arg);
}

static void test_walk_depth_limit(void) {
    TEST_REQUIRE(remove_in(AT_FDCWD, BASE) && make_dir(AT_FDCWD, BASE));
    TEST_REQUIRE(make_chain(DEEP, LC_WALK_DEPTH_MAX + 2));
    int32_t fds = open_fds();

    policy p = { .on_error = LC_WALK_SKIP, .start_dirfd = AT_FDCWD };
    record_count = 0;
    deepest_fds = 0;
    lc_result r = lc_directory_walk(AT_FDCWD, DEEP, 0, count_deepest, &p);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, LC_WALK_DEPTH_MAX + 1);
    TEST_ASSERT_EQ(deepest_fds, fds + LC_WALK_DEPTH_MAX + 1);
    int32_t pre = 0, post = 0, errors = 0;
    for (int32_t i = 0; i < record_count; i++) {
        if (records[i].visit == LC_WALK_PRE) pre++;
        if (records[i].visit == LC_WALK_POST) post++;
        if (records[i].visit != LC_WALK_ERROR) continue;
        errors++;
        TEST_ASSERT_EQ(records[i].error, LC_ERR_FULL);
        TEST_ASSERT_EQ(records[i].depth, (uint32_t)LC_WALK_DEPTH_MAX + 1);
        TEST_ASSERT_EQ(records[i].type, LC_DT_DIR);
        TEST_ASSERT(!records[i].fd_open);
        /* "d/" 256 times, then "d". */
        TEST_ASSERT_EQ(lc_string_length(records[i].path), (size_t)(2 * LC_WALK_DEPTH_MAX + 1));
    }
    TEST_ASSERT_EQ(pre, LC_WALK_DEPTH_MAX + 1);
    TEST_ASSERT_EQ(post, LC_WALK_DEPTH_MAX + 1);
    TEST_ASSERT_EQ(errors, 1);
    TEST_ASSERT_EQ(open_fds(), fds);

    p.on_error = 0;
    r = walk_recording(AT_FDCWD, DEEP, 0, &p);
    TEST_ASSERT_EQ(r.error, LC_ERR_FULL);
    TEST_ASSERT_EQ(r.value, LC_WALK_DEPTH_MAX + 1);
    TEST_ASSERT_EQ(records[record_count - 1].visit, LC_WALK_ERROR);
    TEST_ASSERT_NULL(find(LC_WALK_POST, ".", NULL));
    TEST_ASSERT_EQ(open_fds(), fds);
    remove_base();
}

/* At the limit of fds, a directory's open is an LC_WALK_ERROR of
 * LC_ERR_MFILE, at the depth the fds left run out, and the walk closes
 * every fd it held. */
#define CHAIN    BASE "/chain"

static void test_walk_at_the_fd_limit(void) {
    TEST_REQUIRE(remove_in(AT_FDCWD, BASE) && make_dir(AT_FDCWD, BASE));
    int32_t fds = open_fds(), highest = 0;
    for (int32_t fd = 0; fd < 4096; fd++)
        if (lc_kernel_fcntl(fd, F_GETFD, 0) >= 0) highest = fd;
    /* The fds below the limit that are free: the walk's start, then one a
     * level. */
    int32_t limit = highest + 1 + 4;
    int32_t free_fds = limit - fds;
    TEST_REQUIRE(free_fds < 200);
    TEST_REQUIRE(make_chain(CHAIN, free_fds + 5));

    uint64_t old[2], new_limit[2];
    TEST_REQUIRE_EQ(lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, 0, (int64_t)old), 0);
    new_limit[0] = (uint64_t)limit;
    new_limit[1] = old[1];
    TEST_REQUIRE_EQ(lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)new_limit, 0), 0);
    policy p = { .on_error = 0 };
    lc_result r = walk_recording(AT_FDCWD, CHAIN, 0, &p);
    int32_t after = open_fds();
    policy skip = { .on_error = LC_WALK_SKIP };
    lc_result skipped = walk_recording(AT_FDCWD, CHAIN, 0, &skip);
    TEST_REQUIRE_EQ(lc_syscall4(SYS_prlimit64, 0, RLIMIT_NOFILE, (int64_t)old, 0), 0);

    TEST_ASSERT_EQ(r.error, LC_ERR_MFILE);
    TEST_ASSERT_EQ(r.value, free_fds);
    TEST_ASSERT_EQ(after, fds);
    TEST_ASSERT_OK(skipped);
    const visit_record *error = NULL;
    for (int32_t i = 0; i < record_count; i++)
        if (records[i].visit == LC_WALK_ERROR) error = &records[i];
    TEST_ASSERT(error != NULL);
    if (error) {
        TEST_ASSERT_EQ(error->error, LC_ERR_MFILE);
        TEST_ASSERT_EQ(error->depth, (uint32_t)free_fds);
    }
    TEST_ASSERT_EQ(open_fds(), fds);
    remove_base();
}

/* A removal of a tree: each file and symlink at its LC_WALK_LEAF, each
 * directory at its LC_WALK_POST, the start too, by parent_fd and name. It
 * removes the symlinks, not what they lead to. */
static int32_t remove_visit(const lc_directory_walk_entry *entry, void *arg) {
    (void)arg;
    lc_sysret ret = 0;
    if (entry->visit == LC_WALK_LEAF) ret = lc_kernel_unlinkat(entry->parent_fd, entry->name, 0);
    if (entry->visit == LC_WALK_POST) ret = lc_kernel_unlinkat(entry->parent_fd, entry->name, AT_REMOVEDIR);
    return ret < 0 ? (int32_t)(-ret) : 0;
}

static void test_walk_removes_a_tree(void) {
    TEST_REQUIRE(make_walk());
    lc_result r = lc_directory_walk(AT_FDCWD, WALK, 0, remove_visit, NULL);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 12);
    TEST_ASSERT_EQ(type_at(AT_FDCWD, WALK), LC_DT_UNKNOWN);
    TEST_ASSERT(file_holds(AT_FDCWD, OUTSIDE "/secret_out", "s"));
    remove_base();
}

/* lc_directory_walk_path writes "." for the start, and the path from it
 * for the rest, with a NUL, or LC_ERR_NAMETOOLONG and "" where it does not
 * fit. */
typedef struct {
    int32_t checked;
} path_checks;

static int32_t check_path(const lc_directory_walk_entry *entry, void *arg) {
    path_checks *c = arg;
    char buf[16];
    if (entry->depth == 0) {
        lc_result r = lc_directory_walk_path(entry, buf, 2);
        TEST_ASSERT_EQ(r.value, 1);
        TEST_ASSERT(streq(buf, "."));
        buf[0] = 'x';
        TEST_ASSERT_EQ(lc_directory_walk_path(entry, buf, 1).error, LC_ERR_NAMETOOLONG);
        TEST_ASSERT_EQ(buf[0], '\0');
        TEST_ASSERT_EQ(lc_directory_walk_path(entry, buf, 0).error, LC_ERR_NAMETOOLONG);
        c->checked++;
    }
    if (streq(entry->name, "b1")) {
        lc_result r = lc_directory_walk_path(entry, buf, 7);
        TEST_ASSERT_OK(r);
        TEST_ASSERT_EQ(r.value, 6);
        TEST_ASSERT(streq(buf, "a/b/b1"));
        TEST_ASSERT_EQ(lc_directory_walk_path(entry, buf, 6).error, LC_ERR_NAMETOOLONG);
        TEST_ASSERT_EQ(buf[0], '\0');
        TEST_ASSERT_EQ(lc_directory_walk_path(entry, buf, 3).error, LC_ERR_NAMETOOLONG);
        c->checked++;
    }
    if (entry->visit == LC_WALK_POST && streq(entry->name, "b")) {
        TEST_ASSERT_EQ(lc_directory_walk_path(entry, buf, sizeof buf).value, 3);
        TEST_ASSERT(streq(buf, "a/b"));
        c->checked++;
    }
    return 0;
}

static void test_walk_path_names_entries(void) {
    TEST_REQUIRE(make_walk());
    path_checks c = { 0 };
    TEST_ASSERT_OK(lc_directory_walk(AT_FDCWD, WALK, 0, check_path, &c));
    TEST_ASSERT_EQ(c.checked, 4);
    remove_base();
}

/* With LC_WALK_SAME_MOUNT, the walk of /dev visits /dev/pts, a mount of its
 * own, as an LC_WALK_LEAF of LC_DT_DIR, and nothing in it; without it, the
 * walk enters it. Where /dev/pts is no mount point, it skips. */
typedef struct {
    int32_t pts_leaf, pts_pre, in_pts;
} dev_counts;

static int32_t count_dev(const lc_directory_walk_entry *entry, void *arg) {
    dev_counts *c = arg;
    if (entry->visit == LC_WALK_ERROR) return LC_WALK_SKIP;
    if (entry->depth == 1 && streq(entry->name, "pts")) {
        if (entry->visit == LC_WALK_LEAF && entry->type == LC_DT_DIR) c->pts_leaf++;
        if (entry->visit == LC_WALK_PRE) c->pts_pre++;
    }
    char path[512];
    if (entry->depth >= 2 && lc_is_ok(lc_directory_walk_path(entry, path, sizeof path)) &&
        lc_string_starts_with(path, lc_string_length(path), "pts/", 4))
        c->in_pts++;
    /* Only the first level of /dev's other directories: they can be large. */
    if (entry->visit == LC_WALK_PRE && entry->depth >= 1 && !streq(entry->name, "pts")) return LC_WALK_SKIP;
    return 0;
}

static void test_walk_same_mount_stays_out_of_dev_pts(void) {
    lc_file_info pts;
    if (lc_is_err(lc_file_stat("/dev/pts", &pts)) || !(pts.attributes_mask & LC_STATX_ATTR_MOUNT_ROOT) ||
        !(pts.attributes & LC_STATX_ATTR_MOUNT_ROOT))
        TEST_SKIP("/dev/pts is no mount point here");
    int32_t fds = open_fds();
    dev_counts same = { 0 }, all = { 0 };
    TEST_ASSERT_OK(lc_directory_walk(AT_FDCWD, "/dev", LC_WALK_SAME_MOUNT, count_dev, &same));
    TEST_ASSERT_OK(lc_directory_walk(AT_FDCWD, "/dev", 0, count_dev, &all));
    TEST_ASSERT_EQ(same.pts_leaf, 1);
    TEST_ASSERT_EQ(same.pts_pre, 0);
    TEST_ASSERT_EQ(same.in_pts, 0);
    TEST_ASSERT_EQ(all.pts_leaf, 0);
    TEST_ASSERT_EQ(all.pts_pre, 1);
    TEST_ASSERT(all.in_pts > 0);   /* ptmx, at least */
    TEST_ASSERT_EQ(open_fds(), fds);
}

/*
 * In new user and mount namespaces, a bind mount of a directory of the
 * walk's own filesystem, and a tmpfs, in the tree: with LC_WALK_SAME_MOUNT
 * each is an LC_WALK_LEAF of LC_DT_DIR, entered by none, where the bind
 * mount's device is the start's, so its mount says it apart. Without the
 * flag the walk enters both. The namespaces are made in a child, which
 * exits 77 where they cannot be, and the test then skips.
 */
#define MOUNTS   BASE "/mounts"
#define CHILD_SKIPPED 77

static void same_mount_child(void) {
    if (lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWNS) < 0) lc_kernel_exit(CHILD_SKIPPED);
    lc_sysret bind = lc_kernel_mount(MOUNTS "/src", MOUNTS "/bound", NULL, MS_BIND, NULL);
    if (bind == -LC_ERR_PERM) lc_kernel_exit(CHILD_SKIPPED);   /* AppArmor's restriction */
    TEST_ASSERT_EQ(bind, 0);
    TEST_ASSERT_EQ(lc_kernel_mount("tmpfs", MOUNTS "/tmp", "tmpfs", 0, NULL), 0);

    policy p = { .on_error = 0 };
    TEST_ASSERT_OK(walk_recording(AT_FDCWD, MOUNTS, LC_WALK_SAME_MOUNT, &p));
    check_record(LC_WALK_LEAF, "bound", LC_DT_DIR, 1);
    check_record(LC_WALK_LEAF, "tmp", LC_DT_DIR, 1);
    check_record(LC_WALK_PRE, "src", LC_DT_DIR, 1);
    check_record(LC_WALK_LEAF, "src/s", LC_DT_REG, 2);
    for (int32_t i = 0; i < record_count; i++)
        TEST_ASSERT(!below(records[i].path, "bound") && !below(records[i].path, "tmp"));

    TEST_ASSERT_OK(walk_recording(AT_FDCWD, MOUNTS, 0, &p));
    check_record(LC_WALK_PRE, "bound", LC_DT_DIR, 1);
    check_record(LC_WALK_LEAF, "bound/s", LC_DT_REG, 2);
    check_record(LC_WALK_PRE, "tmp", LC_DT_DIR, 1);
    TEST_ASSERT_NULL(find(LC_WALK_LEAF, "tmp/hidden", NULL));
    lc_kernel_exit(_test_current_failed > 0 ? 1 : 0);
}

static void test_walk_same_mount_bind_and_tmpfs(void) {
    TEST_REQUIRE(remove_in(AT_FDCWD, BASE) && make_dir(AT_FDCWD, BASE) && make_dir(AT_FDCWD, MOUNTS));
    int32_t mounts = open_dir(MOUNTS);
    TEST_REQUIRE(mounts >= 0);
    TEST_REQUIRE(make_dir(mounts, "src") && make_file(mounts, "src/s", "s") && make_dir(mounts, "bound") &&
                 make_dir(mounts, "tmp") && make_file(mounts, "tmp/hidden", "h"));
    lc_kernel_close_file(mounts);

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) same_mount_child();
    int32_t status = -1;
    TEST_REQUIRE_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    remove_base();
    if (status == CHILD_SKIPPED << 8)
        TEST_SKIP("no user namespace here to mount in: unshare(CLONE_NEWUSER) fails under qemu-user");
    TEST_ASSERT_EQ(status, 0);
}

#ifdef LC_FAULTINJECT
/*
 * Each step of the walk made to fail once, at depth 2, in CHAIN, whose
 * levels d, d/d and d/d/d come one at a time: the opens are the start's,
 * then d's, then d/d's; the reads are each level's first, from the start
 * down, then each level's last, from the bottom up; and, with
 * LC_WALK_SAME_MOUNT, the statx calls are the start's, then one a level.
 * Each failure is an LC_WALK_ERROR of d/d, which ends the walk with its
 * error, or, skipped, leaves the rest of the walk as it was. Every fd is
 * closed.
 */
static void test_walk_fault_steps(void) {
    TEST_REQUIRE(remove_in(AT_FDCWD, BASE) && make_dir(AT_FDCWD, BASE));
    TEST_REQUIRE(make_chain(CHAIN, 3));
    int32_t chain = open_dir(CHAIN "/d/d/d");
    TEST_REQUIRE(chain >= 0 && make_file(chain, "f", "f"));
    lc_kernel_close_file(chain);
    int32_t fds = open_fds();

    static const struct {
        int64_t nr; uint32_t nth; int32_t error; int32_t flags;
        bool fd_open; bool inner_seen; int32_t value;
    } steps[] = {
        { SYS_openat, 3, LC_ERR_MFILE, 0, false, false, 2 },
        { SYS_getdents64, 3, LC_ERR_IO, 0, true, false, 3 },
        { SYS_getdents64, 6, LC_ERR_IO, 0, true, true, 5 },
        { SYS_statx, 3, LC_ERR_ACCES, LC_WALK_SAME_MOUNT, false, false, 2 },
    };
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        for (int32_t skip = 0; skip < 2; skip++) {
            lc_fault_reset();
            int64_t rule = fail_calls(steps[i].nr, steps[i].nth, 1, steps[i].error);
            TEST_REQUIRE(rule >= 0);
            policy p = { .on_error = skip ? LC_WALK_SKIP : 0, .no_stat = true };
            lc_result r = walk_recording(AT_FDCWD, CHAIN, steps[i].flags, &p);
            TEST_ASSERT_EQ(lc_fault_hits(rule), 1);
            lc_fault_reset();
            TEST_ASSERT_EQ(r.error, skip ? 0 : steps[i].error);
            TEST_ASSERT_EQ(r.value, steps[i].value);
            int32_t count;
            const visit_record *e = find(LC_WALK_ERROR, "d/d", &count);
            TEST_ASSERT(e != NULL && count == 1);
            if (e) {
                TEST_ASSERT_EQ(e->error, steps[i].error);
                TEST_ASSERT_EQ(e->depth, (uint32_t)2);
                TEST_ASSERT_EQ(e->fd_open, steps[i].fd_open);
            }
            TEST_ASSERT_EQ(find(LC_WALK_LEAF, "d/d/d/f", NULL) != NULL, steps[i].inner_seen);
            TEST_ASSERT_NULL(find(LC_WALK_POST, "d/d", NULL));
            if (skip) {
                check_record(LC_WALK_POST, "d", LC_DT_DIR, 1);
                check_record(LC_WALK_POST, ".", LC_DT_DIR, 0);
                TEST_ASSERT_EQ(records[record_count - 1].visit, LC_WALK_POST);
            } else {
                TEST_ASSERT_EQ(records[record_count - 1].visit, LC_WALK_ERROR);
            }
            TEST_ASSERT_EQ(open_fds(), fds);
        }
    }

    /* The start's open, and its statx with LC_WALK_SAME_MOUNT. */
    static const struct { int64_t nr; int32_t flags; uint8_t type; } starts[] = {
        { SYS_openat, 0, LC_DT_UNKNOWN }, { SYS_statx, LC_WALK_SAME_MOUNT, LC_DT_DIR },
    };
    for (size_t i = 0; i < sizeof starts / sizeof starts[0]; i++) {
        int64_t rule = fail_calls(starts[i].nr, 1, 1, LC_ERR_NOMEM);
        TEST_REQUIRE(rule >= 0);
        policy p = { .on_error = 0, .no_stat = true };
        lc_result r = walk_recording(AT_FDCWD, CHAIN, starts[i].flags, &p);
        lc_fault_reset();
        TEST_ASSERT_EQ(r.error, LC_ERR_NOMEM);
        TEST_ASSERT_EQ(r.value, 0);
        TEST_ASSERT_EQ(record_count, 1);
        TEST_ASSERT_EQ(records[0].depth, (uint32_t)0);
        TEST_ASSERT_EQ(records[0].type, starts[i].type);
        TEST_ASSERT(!records[0].fd_open);
        TEST_ASSERT_EQ(open_fds(), fds);
    }
    remove_base();
}
#endif

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* Confinement */
    TEST_RUN(test_openat2_passes_how_and_its_size);
    TEST_RUN(test_openat_in_dot_dot_stays_in_root);
    TEST_RUN(test_openat_in_symlinks_stay_in_root);
    TEST_RUN(test_openat_in_magic_links_fail);
    TEST_RUN(test_openat_in_creates_in_root);
    TEST_RUN(test_openat_in_fails_closed_enosys);
    TEST_RUN(test_openat_in_fails_closed_eperm);
    TEST_RUN(test_openat_in_retries_eagain_of_renames);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_openat_in_eagain_tries_32_times);
#endif
    TEST_RUN(test_file_write_all_at_in_root);
    TEST_RUN(test_file_write_all_at_relative);

    /* The walk */
    TEST_RUN(test_walk_visits_each_entry_in_order);
    TEST_RUN(test_walk_never_follows_a_symlink);
    TEST_RUN(test_walk_never_follows_a_symlink_swapped_in);
    TEST_RUN(test_walk_skip_and_stop);
    TEST_RUN(test_walk_reports_errors);
    TEST_RUN(test_walk_depth_limit);
    TEST_RUN(test_walk_at_the_fd_limit);
    TEST_RUN(test_walk_removes_a_tree);
    TEST_RUN(test_walk_path_names_entries);
    TEST_RUN(test_walk_same_mount_stays_out_of_dev_pts);
    TEST_RUN(test_walk_same_mount_bind_and_tmpfs);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_walk_fault_steps);
#endif

    return test_main();
}
