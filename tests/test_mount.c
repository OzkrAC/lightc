/*
 * test_mount.c — the mount API's wrappers of <lightc/syscall.h>:
 * lc_kernel_open_tree, lc_kernel_move_mount and lc_kernel_mount_setattr
 * with lc_mount_attr, and the namespaces of CLONE_NEWCGROUP and
 * CLONE_NEWTIME.
 *
 * The first three tests need no privilege: each call's refusals of bad
 * arguments, which show that every argument reaches the kernel, and
 * open_tree without OPEN_TREE_CLONE, which any process may make. A call
 * that gives -ENOSYS there must be one that lc_probe_kernel finds absent.
 * The next two stand in for a kernel without the mount API, or without
 * mount_setattr, with a seccomp filter that answers the calls with
 * ENOSYS, as test_probe does: each call gives -ENOSYS as it is, and the
 * probes say so first.
 *
 * The others run in sandboxes of tests/sandbox.h, a user namespace with
 * mount, pid and UTS namespaces of its own, where the body may mount: a
 * copy of a tmpfs that open_tree makes and move_mount attaches, the
 * attributes mount_setattr changes and its struct's size, the fallbacks
 * to mount(2) under such a filter, the idmapped mount, and the cgroup and
 * time namespaces. The bodies work on a tmpfs they mount on SCRATCH.
 *
 * The idmapped mount is a copy of a tmpfs that the body mounted in its
 * user namespace, idmapped with a second user namespace that it makes
 * and maps with lc_userns_set_maps. An unprivileged caller has one id,
 * which the sandbox maps to 0, so every namespace it can make maps that
 * one id: a file of owner 0 then shows as 0 through a mount idmapped with
 * a namespace that has an id 0, and as the overflow id through one that
 * has not. Run as root, or in a user namespace of a range of ids, as
 * `unshare --map-auto --map-root-user build/test_mount` makes, the
 * sandbox maps ids 0 to RANGE - 1, and the test shows owners shift: a file
 * of owner N shows as SHIFT + N. tmpfs takes idmapped mounts from Linux
 * 6.3: on an older kernel the tests of them skip.
 *
 * Under qemu-user, which runs no guest's seccomp filter and whose clone
 * refuses the namespace flags, the tests that need either print SKIP:, as
 * ci/qemu-skips.txt counts, and the first three run. qemu-user 8.2 has
 * open_tree and move_mount but answers mount_setattr with ENOSYS; 11.1
 * has mount_setattr too, but copies *attr for the host before the kernel
 * sees the size, so there the tests of the size's checks do not run.
 */

#include "test.h"
#include "sandbox.h"
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/probe.h>
#include <lightc/syscall.h>
#include <lightc/userns.h>

#define SCRATCH  "build/test_mount_scratch"

/* The ids the sandbox maps when the caller may map a range, and the shift
 * of the idmapped mount then: its namespace's ids 0 to SHIFT - 1 are the
 * sandbox's SHIFT to 2 * SHIFT - 1. */
#define RANGE    2000u
#define SHIFT    1000u

/* --- Kernel values <lightc/syscall.h> does not name --- */

#define TEST_MS_SHARED    (1 << 20)   /* <linux/mount.h> */
#define TEST_CLOCK_MONOTONIC 1        /* <linux/time.h> */
#define CAP_SETGID        6           /* <linux/capability.h> */
#define CAP_SETUID        7
#define CAP_SETFCAP       31

/* seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them */
#define PR_SET_NO_NEW_PRIVS      38
#define SECCOMP_SET_MODE_FILTER  1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_ERRNO        0x00050000u
#define SECCOMP_RET_ALLOW        0x7fff0000u
#define BPF_LD_W_ABS             0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K                0x06    /* BPF_RET | BPF_K */
#define ITIMER_REAL              0

#if defined(__x86_64__)
#define AUDIT_ARCH_THIS 0xc000003eu
#elif defined(__aarch64__)
#define AUDIT_ARCH_THIS 0xc00000b7u
#endif

/* struct sock_filter and struct sock_fprog */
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

/* The mount API's three calls, for the filters. */
static const int64_t mount_calls[3] = { SYS_open_tree, SYS_move_mount, SYS_mount_setattr };

/* --- Files --- */

/* Reads up to size - 1 bytes of path into buf and ends them with a NUL.
 * The byte count, or a negative errno. */
static lc_sysret read_text(const char *path, char *buf, size_t size) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return fd;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, buf, size - 1);
    lc_kernel_close_file((int32_t)fd);
    buf[n > 0 ? n : 0] = '\0';
    return n;
}

/* Whether path holds exactly `text`. */
static bool holds(const char *path, const char *text) {
    char buf[256];
    lc_sysret n = read_text(path, buf, sizeof buf);
    return n >= 0 && lc_string_equal(buf, (size_t)n, text, lc_string_length(text));
}

/* Writes `text` to a new file at path, mode 0644. 0 or a negative errno. */
static lc_sysret make_file(const char *path, const char *text) {
    lc_sysret fd = lc_kernel_open_file(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return fd;
    lc_sysret n = lc_kernel_write_all((int32_t)fd, text, lc_string_length(text));
    lc_kernel_close_file((int32_t)fd);
    return n < 0 ? n : 0;
}

/* Whether path exists, as a file of any type, not following a last symlink. */
static bool exists(const char *path) {
    lc_file_info info;
    return lc_file_stat_at(AT_FDCWD, path, AT_SYMLINK_NOFOLLOW, &info).error == 0;
}

/* The status of path, or all zero, with a failed check, if it has none. */
static lc_file_info status_of(const char *path) {
    lc_file_info info;
    lc_result r = lc_file_stat(path, &info);
    TEST_ASSERT_OK(r);
    return info;
}

/* Whether a and b are the same file of the same mount: device and inode,
 * and the mount ids where statx gave both, as qemu-user 8.2's does not. */
static bool same_place(const lc_file_info *a, const lc_file_info *b) {
    if (a->dev_major != b->dev_major || a->dev_minor != b->dev_minor || a->inode != b->inode) return false;
    if ((a->mask & b->mask & LC_STATX_MNT_ID) && a->mount_id != b->mount_id) return false;
    return true;
}

/* An O_PATH fd of the directory path. */
static int32_t path_fd(const char *path) {
    return (int32_t)lc_kernel_open_file(path, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
}

/* The lowest fd not open, which a call that opens nothing leaves as it was. */
static int32_t lowest_free_fd(void) {
    lc_sysret fd = lc_kernel_open_file("/", O_PATH | O_CLOEXEC, 0);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    return (int32_t)fd;
}

/* The number at the start of text, in decimal, or in hex when hex. */
static uint64_t number_at(const char *text, bool hex) {
    uint64_t value = 0;
    for (;; text++) {
        char c = *text;
        if (c >= '0' && c <= '9') value = value * (hex ? 16 : 10) + (uint64_t)(c - '0');
        else if (hex && c >= 'a' && c <= 'f') value = value * 16 + (uint64_t)(c - 'a' + 10);
        else return value;
    }
}

/* The number in the file at path, such as /proc/sys/kernel/overflowuid. */
static uint32_t number_in(const char *path) {
    char text[32];
    TEST_ASSERT(read_text(path, text, sizeof text) > 0);
    return (uint32_t)number_at(text, false);
}

/* The rest of the line of /proc/self/status that starts with `key`. */
static bool status_field(const char *key, char *out, size_t size) {
    static char text[8192];
    lc_sysret n = read_text("/proc/self/status", text, sizeof text);
    if (n <= 0) return false;
    size_t length = (size_t)n, key_length = lc_string_length(key);
    for (size_t at = 0; at < length; ) {
        size_t end = at;
        while (end < length && text[end] != '\n') end++;
        if (end - at >= key_length && lc_bytes_compare(text + at, key, key_length) == 0) {
            size_t from = at + key_length;
            while (from < end && (text[from] == ' ' || text[from] == '\t')) from++;
            size_t copy = end - from < size - 1 ? end - from : size - 1;
            lc_bytes_copy(out, text + from, copy);
            out[copy] = '\0';
            return true;
        }
        at = end + 1;
    }
    return false;
}

/* The target of the symlink at path, such as /proc/self/ns/user, into
 * link. Its length, or a negative errno. */
static lc_sysret link_of(const char *path, char *link, size_t size) {
    lc_sysret n = lc_kernel_readlinkat(AT_FDCWD, path, link, size - 1);
    link[n > 0 ? n : 0] = '\0';
    return n;
}

static bool same_text(const char *a, const char *b) {
    return lc_string_equal(a, lc_string_length(a), b, lc_string_length(b));
}

/* Whether the kernel is release major.minor or later, by
 * /proc/sys/kernel/osrelease. */
static bool kernel_at_least(uint64_t major, uint64_t minor) {
    char release[128];
    if (read_text("/proc/sys/kernel/osrelease", release, sizeof release) <= 0) return false;
    uint64_t have_major = number_at(release, false);
    const char *dot = release;
    while (*dot && *dot != '.') dot++;
    uint64_t have_minor = *dot ? number_at(dot + 1, false) : 0;
    return have_major > major || (have_major == major && have_minor >= minor);
}

/* --- Mounts --- */

/* The line of /proc/self/mountinfo of the mount `id`, copied into line.
 * False if there is none. */
static bool mount_line(uint64_t id, char *line, size_t size) {
    uint8_t *text = NULL;
    size_t length = 0;
    if (lc_file_read_all("/proc/self/mountinfo", &text, &length).error != 0) return false;
    char prefix[24];
    lc_format f = lc_format_start(prefix, sizeof prefix);
    lc_format_add_unsigned(&f, id);
    lc_format_add_char(&f, ' ');
    lc_format_finish(&f);
    size_t prefix_length = lc_format_length(&f);
    bool found = false;
    for (size_t at = 0; at < length && !found; ) {
        size_t end = at;
        while (end < length && text[end] != '\n') end++;
        if (end - at > prefix_length && lc_bytes_compare(text + at, prefix, prefix_length) == 0) {
            size_t n = end - at < size - 1 ? end - at : size - 1;
            lc_bytes_copy(line, text + at, n);
            line[n] = '\0';
            found = true;
        }
        at = end + 1;
    }
    lc_heap_free(text);
    return found;
}

/* Whether the line of mountinfo of the mount that path is on has `text`. */
static bool mount_line_has(const char *path, const char *text) {
    static char line[1024];
    lc_file_info info = status_of(path);
    if (!mount_line(info.mount_id, line, sizeof line)) return false;
    return lc_string_find_substring(line, lc_string_length(line), text, lc_string_length(text)) >= 0;
}

/* The flags of the mount that path is on, as statfs gives them: ST_*. */
static uint64_t mount_flags(const char *path) {
    lc_statfs info;
    TEST_ASSERT_EQ(lc_kernel_statfs(path, &info), 0);
    return info.flags;
}

/* Mounts a tmpfs on SCRATCH and makes its root the current directory, so
 * the body's paths are on a filesystem of its own. False, with a failed
 * check, if it could not. */
static bool scratch(void) {
    lc_sysret ret = lc_kernel_mount("tmpfs", SCRATCH, "tmpfs", 0, "mode=0755");
    TEST_ASSERT_EQ(ret, 0);
    if (ret != 0) return false;
    ret = lc_kernel_chdir(SCRATCH);
    TEST_ASSERT_EQ(ret, 0);
    return ret == 0;
}

/* Mounts a tmpfs on the directory path, which it makes first. */
static bool tmpfs_at(const char *path) {
    lc_sysret ret = lc_kernel_mkdirat(AT_FDCWD, path, 0755);
    TEST_ASSERT_EQ(ret, 0);
    if (ret == 0) ret = lc_kernel_mount("tmpfs", path, "tmpfs", 0, "mode=0755");
    TEST_ASSERT_EQ(ret, 0);
    return ret == 0;
}

/* Whether the caller may make and change mounts: open_tree's copy needs
 * CAP_SYS_ADMIN over its mount namespace, as move_mount and mount_setattr
 * do. It copies the tree at "/", with AT_RECURSIVE: a copy of the mount
 * at "/" alone fails with EINVAL where the mounts on it are locked, as in
 * a mount namespace made in a new user namespace. Where open_tree is
 * absent, false. */
static bool mount_admin(void) {
    lc_sysret tree = lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLONE | AT_RECURSIVE | OPEN_TREE_CLOEXEC);
    if (tree >= 0) lc_kernel_close_file((int32_t)tree);
    return tree != -LC_ERR_PERM && tree != -LC_ERR_NOSYS;
}

/* --- Children and filters, as test_probe has them --- */

#define CHILD_SECONDS 10

/* Runs body() in a forked child, under a watchdog of CHILD_SECONDS.
 * Returns the child's exit status: 0 when every check of body passed, 1
 * when one failed, or 128 plus the signal that killed it. -1 if the fork
 * failed. */
static int32_t in_child(void (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, CHILD_SECONDS, 0 };   /* struct itimerval, once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        _test_current_failed = 0;
        body();
        lc_kernel_exit(_test_current_failed > 0 ? 1 : 0);
    }
    if (pid < 0) return -1;
    int32_t status = 0;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 0xff;
}

/* Makes each of the `count` system calls of `calls` fail with `error` in
 * this process from now on, and lets every other call through. True if the
 * filter is in place. The offsets are those of struct seccomp_data: nr at
 * 0, arch at 4. */
static bool refuse(const int64_t *calls, uint32_t count, int32_t error) {
    bpf_insn filter[3 + 3 + 2];
    if (count > 3) return false;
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

/* Exits 0 if it installs a filter, 1 if not, printing nothing. */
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
    return in_child(install_allow_all) == 0;
}

#define REQUIRE_SECCOMP()                                                    \
    do {                                                                     \
        if (!seccomp_works())                                                \
            TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them"); \
    } while (0)

/* ===== Without privilege =====
 *
 * Each call refuses what the kernel refuses, so each argument is passed
 * as it was given. A call that gives -ENOSYS, as on a kernel without it,
 * is one that lc_probe_kernel finds absent. The probe of the mount API
 * makes its six calls, so it can find the API absent where open_tree and
 * move_mount are there, as under qemu-user 8.2, which has those two but
 * none of the other four. */

/* Whether a call gave -ENOSYS, which the probe of `feature` must then
 * find absent: then the test has nothing more to check. */
static bool absent_call(lc_sysret ret, lc_kernel_feature feature, const char *call) {
    if (ret != -LC_ERR_NOSYS) return false;
    _test_print_text("  ");
    _test_print_text(call);
    _test_print_text(" gives ENOSYS here\n");
    TEST_ASSERT_EQ(lc_probe_kernel(feature).error, LC_ERR_NOSYS);
    return true;
}

static void test_open_tree_opens_a_mount(void) {
    lc_file_info root = status_of("/"), proc = status_of("/proc");

    /* An fd of the mount where it is, opened as O_PATH, with FD_CLOEXEC. */
    lc_sysret fd = lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLOEXEC);
    if (absent_call(fd, LC_KFEAT_MOUNT_API, "open_tree")) return;
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)fd, F_GETFD, 0), (lc_sysret)FD_CLOEXEC);
    lc_sysret open_flags = lc_kernel_fcntl((int32_t)fd, F_GETFL, 0);
    TEST_ASSERT(open_flags >= 0 && (open_flags & O_PATH) != 0);
    char byte;
    TEST_ASSERT_EQ(lc_kernel_read_bytes((int32_t)fd, &byte, 1), -LC_ERR_BADF);
    lc_file_info tree;
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &tree));
    TEST_ASSERT(same_place(&tree, &root));
    lc_kernel_close_file((int32_t)fd);

    /* Without OPEN_TREE_CLOEXEC the fd is inherited across exec. */
    fd = lc_kernel_open_tree(AT_FDCWD, "/", 0);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_fcntl((int32_t)fd, F_GETFD, 0), 0);
    lc_kernel_close_file((int32_t)fd);

    /* A path relative to dirfd, and the fd itself with AT_EMPTY_PATH. */
    int32_t dir = path_fd("/");
    TEST_REQUIRE(dir >= 0);
    fd = lc_kernel_open_tree(dir, "proc", OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &tree));
    TEST_ASSERT(same_place(&tree, &proc));
    TEST_ASSERT(!same_place(&tree, &root));
    lc_kernel_close_file((int32_t)fd);
    fd = lc_kernel_open_tree(dir, "", AT_EMPTY_PATH | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &tree));
    TEST_ASSERT(same_place(&tree, &root));
    lc_kernel_close_file((int32_t)fd);
    lc_kernel_close_file(dir);

    /* A symlink at the end of the path is followed, but with
     * AT_SYMLINK_NOFOLLOW: /proc/self is one. */
    fd = lc_kernel_open_tree(AT_FDCWD, "/proc/self", OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &tree));
    TEST_ASSERT_EQ(tree.type, (uint8_t)LC_DT_DIR);
    lc_kernel_close_file((int32_t)fd);
    fd = lc_kernel_open_tree(AT_FDCWD, "/proc/self", AT_SYMLINK_NOFOLLOW | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_OK(lc_file_stat_fd((int32_t)fd, &tree));
    TEST_ASSERT_EQ(tree.type, (uint8_t)LC_DT_LNK);
    lc_kernel_close_file((int32_t)fd);

    /* The kernel's refusals, which open nothing. */
    int32_t free_fd = lowest_free_fd();
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/", 0x80000000u), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/", AT_RECURSIVE), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_open_tree(-1, "proc", 0), -LC_ERR_BADF);
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/nonexistent-lightc", 0), -LC_ERR_NOENT);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);

    /* A copy needs CAP_SYS_ADMIN over the caller's mount namespace. */
    lc_sysret copy = lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLONE | AT_RECURSIVE | OPEN_TREE_CLOEXEC);
    if (copy >= 0) {
        _test_print_text("  this process may make mounts: open_tree copied the tree at /\n");
        lc_kernel_close_file((int32_t)copy);
    } else {
        TEST_ASSERT_EQ(copy, -LC_ERR_PERM);
    }
}

static void test_move_mount_checks_privilege_first(void) {
    lc_sysret ret = lc_kernel_move_mount(-1, "", -1, "", 0);
    if (absent_call(ret, LC_KFEAT_MOUNT_API, "move_mount")) return;
    if (!mount_admin()) {
        /* A caller without CAP_SYS_ADMIN gets EPERM, whatever it asks. */
        TEST_ASSERT_EQ(ret, -LC_ERR_PERM);
        TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "/", AT_FDCWD, "/", 0x80000000u), -LC_ERR_PERM);
    } else {
        _test_print_text("  this process may make mounts\n");
        TEST_ASSERT_EQ(ret, -LC_ERR_NOENT);   /* "" without MOVE_MOUNT_F_EMPTY_PATH */
        TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "/", AT_FDCWD, "/", 0x80000000u), -LC_ERR_INVAL);
        TEST_ASSERT_EQ(lc_kernel_move_mount(-1, "", -1, "", MOVE_MOUNT_F_EMPTY_PATH), -LC_ERR_BADF);
    }
}

static void test_mount_setattr_checks_flags_and_size_first(void) {
    const lc_mount_attr zero = {0};
    lc_sysret ret = lc_kernel_mount_setattr(AT_FDCWD, "/", 0, &zero, sizeof zero);
    if (absent_call(ret, LC_KFEAT_MOUNT_SETATTR, "mount_setattr")) return;
    bool admin = mount_admin();
    if (admin) {
        /* An attr that changes nothing. */
        _test_print_text("  this process may make mounts\n");
        TEST_ASSERT_EQ(ret, 0);
    } else {
        TEST_ASSERT_EQ(ret, -LC_ERR_PERM);
    }

    /* The flags, and a size below the first struct's. */
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0x80000000u, &zero, sizeof zero), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", OPEN_TREE_CLONE, &zero, sizeof zero),
                   -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, &zero, 0), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, &zero, MOUNT_ATTR_SIZE_VER0 - 1), -LC_ERR_INVAL);

    /* The kernel reads *attr only after it has checked the flags, the size
     * and the caller, so a NULL attr is refused for those. qemu-user's
     * mount_setattr copies *attr for the host first, which gives EFAULT
     * for NULL, and hands the host a size of its own: there the size is
     * not the kernel's to check, and the rest does not run. */
    size_t page = lc_runtime_page_size();
    ret = lc_kernel_mount_setattr(AT_FDCWD, "/", 0, NULL, page + 1);
    if (ret == -LC_ERR_FAULT) {
        _test_print_text("  this mount_setattr reads attr before the kernel checks the size, as an "
                         "emulator's does\n");
        return;
    }
    TEST_ASSERT_EQ(ret, -LC_ERR_2BIG);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0x80000000u, NULL, page + 1), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, NULL, 0), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, NULL, sizeof zero),
                   admin ? -LC_ERR_FAULT : -LC_ERR_PERM);

    /* A larger struct, as a later lightc's, up to a page, of zeros past
     * this one. */
    uint8_t *zeros = lc_kernel_map_memory(NULL, page, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(zeros != MAP_FAILED);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, (const lc_mount_attr *)zeros, page),
                   admin ? 0 : -LC_ERR_PERM);
    (void)lc_kernel_unmap_memory(zeros, page);
}

/* ===== Under a filter, each call gives -ENOSYS =====
 *
 * A filter that answers the three calls with ENOSYS stands in for a kernel
 * without them. Each call, with arguments a kernel that has it takes or
 * refuses otherwise, gives -ENOSYS as it is and opens nothing, and the
 * probes, asked first, say so. The child starts with no probe answered. */

static void enosys_child(void) {
    TEST_REQUIRE(refuse(mount_calls, 3, LC_ERR_NOSYS));
    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_MOUNT_API).error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_MOUNT_SETATTR).error, LC_ERR_NOSYS);
    int32_t free_fd = lowest_free_fd();
    lc_mount_attr attr = { .set = MOUNT_ATTR_RDONLY };
    /* Each would give an fd, or EPERM, or EINVAL. */
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLOEXEC), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "/", 0x80000000u), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "/", AT_FDCWD, "/", 0), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_move_mount(-1, "", -1, "", 0x80000000u), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, &attr, sizeof attr), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "/", 0, NULL, 0), -LC_ERR_NOSYS);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);
}

static void test_each_call_gives_enosys_under_a_filter(void) {
    REQUIRE_SECCOMP();
    TEST_ASSERT_EQ(in_child(enosys_child), 0);
}

/* Linux 5.10 and 5.11 have the mount API but not mount_setattr: the
 * probes tell the two apart. */
static void no_mount_setattr_child(void) {
    TEST_REQUIRE(refuse(mount_calls + 2, 1, LC_ERR_NOSYS));
    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_MOUNT_API).error, 0);
    TEST_ASSERT_EQ(lc_probe_kernel(LC_KFEAT_MOUNT_SETATTR).error, LC_ERR_NOSYS);
    lc_sysret fd = lc_kernel_open_tree(AT_FDCWD, "/", OPEN_TREE_CLOEXEC);
    TEST_ASSERT(fd >= 0);
    lc_mount_attr attr = { .set = MOUNT_ATTR_RDONLY };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)fd, "", AT_EMPTY_PATH, &attr, sizeof attr),
                   -LC_ERR_NOSYS);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
}

static void test_mount_setattr_alone_can_be_absent(void) {
    REQUIRE_SECCOMP();
    TEST_ASSERT_EQ(in_child(no_mount_setattr_child), 0);
}

/* ===== open_tree's copies, attached with move_mount =====
 *
 * a holds a file and a tmpfs mounted on a/sub. A copy of a's mount is
 * attached nowhere until move_mount attaches it, and does not have the
 * mount on sub; a copy with AT_RECURSIVE has. move_mount takes its
 * target relative to an fd, or the fd itself, follows a symlink only when
 * asked, and moves a mount that is attached already, as MS_MOVE does. */
static void copy_body(void *arg) {
    (void)arg;
    if (!scratch()) return;
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "a", 0755), 0);
    TEST_REQUIRE_EQ(make_file("a/file", "in a"), 0);
    TEST_REQUIRE(tmpfs_at("a/sub"));
    TEST_REQUIRE_EQ(make_file("a/sub/inner", "in sub"), 0);
    for (const char *const *dir = (const char *const[]){ "b", "c", "d", "e", NULL }; *dir; dir++)
        TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, *dir, 0755), 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("e", AT_FDCWD, "to_e"), 0);
    lc_file_info a = status_of("a");

    /* A copy of a's mount: its root is a's directory, on a mount of its own
     * that no line of mountinfo names, as it is attached nowhere. */
    lc_sysret tree = lc_kernel_open_tree(AT_FDCWD, "a", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(tree >= 0);
    lc_file_info copy;
    TEST_REQUIRE_OK(lc_file_stat_fd((int32_t)tree, &copy));
    TEST_ASSERT_EQ(copy.inode, a.inode);
    TEST_ASSERT_NEQ(copy.mount_id, a.mount_id);
    char line[1024];
    TEST_ASSERT(!mount_line(copy.mount_id, line, sizeof line));

    /* Attached on b, relative to an fd of the current directory. */
    int32_t here = path_fd(".");
    TEST_REQUIRE(here >= 0);
    TEST_ASSERT_EQ(lc_kernel_move_mount((int32_t)tree, "", here, "b", MOVE_MOUNT_F_EMPTY_PATH), 0);
    TEST_ASSERT(mount_line(copy.mount_id, line, sizeof line));
    TEST_ASSERT_EQ(status_of("b").mount_id, copy.mount_id);
    TEST_ASSERT(holds("b/file", "in a"));
    TEST_ASSERT(exists("b/sub"));
    TEST_ASSERT(!exists("b/sub/inner"));
    /* It stays when the tree's fd is closed. */
    lc_kernel_close_file((int32_t)tree);
    TEST_ASSERT(holds("b/file", "in a"));

    /* A copy of the whole tree, attached through two fds. */
    tree = lc_kernel_open_tree(AT_FDCWD, "a", OPEN_TREE_CLONE | AT_RECURSIVE | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(tree >= 0);
    int32_t c = path_fd("c");
    TEST_REQUIRE(c >= 0);
    TEST_ASSERT_EQ(lc_kernel_move_mount((int32_t)tree, "", c, "",
                                        MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH), 0);
    TEST_ASSERT(holds("c/sub/inner", "in sub"));
    lc_kernel_close_file((int32_t)tree);
    lc_kernel_close_file(c);

    /* A mount already attached moves, with the mounts on it. A symlink at
     * the end of from_path is not followed, but with MOVE_MOUNT_F_SYMLINKS. */
    TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "c", AT_FDCWD, "d", 0), 0);
    TEST_ASSERT(holds("d/sub/inner", "in sub"));
    TEST_ASSERT(!exists("c/file"));
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("d", AT_FDCWD, "to_d"), 0);
    TEST_ASSERT(lc_kernel_move_mount(AT_FDCWD, "to_d", AT_FDCWD, "c", 0) < 0);
    TEST_ASSERT(!exists("c/file"));
    TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "to_d", AT_FDCWD, "c", MOVE_MOUNT_F_SYMLINKS), 0);
    TEST_ASSERT(holds("c/sub/inner", "in sub"));
    TEST_ASSERT(!exists("d/file"));

    /* A symlink at the end of to_path is not followed, but with
     * MOVE_MOUNT_T_SYMLINKS. */
    tree = lc_kernel_open_tree(AT_FDCWD, "a", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(tree >= 0);
    TEST_ASSERT(lc_kernel_move_mount((int32_t)tree, "", AT_FDCWD, "to_e", MOVE_MOUNT_F_EMPTY_PATH) < 0);
    TEST_ASSERT(!exists("e/file"));
    TEST_ASSERT_EQ(lc_kernel_move_mount((int32_t)tree, "", AT_FDCWD, "to_e",
                                        MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_SYMLINKS), 0);
    TEST_ASSERT(holds("e/file", "in a"));
    lc_kernel_close_file((int32_t)tree);
    lc_kernel_close_file(here);

    /* The kernel's refusals of a caller that may mount: an unknown flag,
     * and an fd with no MOVE_MOUNT_F_EMPTY_PATH. */
    TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "a", AT_FDCWD, "b", 0x80000000u), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_move_mount(-1, "", AT_FDCWD, "b", 0), -LC_ERR_NOENT);
}

static void test_open_tree_copies_and_move_mount_attaches(void) {
    SANDBOX_RUN(copy_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* ===== What mount_setattr changes =====
 *
 * t is a tmpfs with another on t/sub. mount_setattr changes t's mount, or
 * the whole tree with AT_RECURSIVE, as statfs's flags and mountinfo show.
 * Access times are a value in MOUNT_ATTR__ATIME, propagation one value of
 * four, and the struct's size is checked as lc_mount_attr says. */
static void attributes_body(void *arg) {
    (void)arg;
    if (!scratch()) return;
    TEST_REQUIRE(tmpfs_at("t"));
    TEST_REQUIRE(tmpfs_at("t/sub"));
    const size_t size = sizeof(lc_mount_attr);

    lc_mount_attr attr = { .set = MOUNT_ATTR_RDONLY | MOUNT_ATTR_NOSUID };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & (ST_RDONLY | ST_NOSUID), (uint64_t)(ST_RDONLY | ST_NOSUID));
    TEST_ASSERT_EQ(mount_flags("t/sub") & (ST_RDONLY | ST_NOSUID), 0u);
    TEST_ASSERT_EQ(make_file("t/file", "x"), -LC_ERR_ROFS);

    attr = (lc_mount_attr){ .set = MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC | MOUNT_ATTR_NODIRATIME };
    const uint64_t three = ST_NODEV | ST_NOEXEC | ST_NODIRATIME;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", AT_RECURSIVE, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & three, three);
    TEST_ASSERT_EQ(mount_flags("t/sub") & three, three);

    attr = (lc_mount_attr){ .clear = MOUNT_ATTR_RDONLY | MOUNT_ATTR_NOEXEC };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & (ST_RDONLY | ST_NOEXEC | ST_NODEV), (uint64_t)ST_NODEV);
    TEST_ASSERT_EQ(make_file("t/file", "x"), 0);

    /* No symlink is followed on a mount of MOUNT_ATTR_NOSYMFOLLOW, from
     * Linux 5.14. */
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("file", AT_FDCWD, "t/link"), 0);
    if (kernel_at_least(5, 14)) {
        attr = (lc_mount_attr){ .set = MOUNT_ATTR_NOSYMFOLLOW };
        TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
        TEST_ASSERT_EQ(mount_flags("t") & ST_NOSYMFOLLOW, (uint64_t)ST_NOSYMFOLLOW);
        TEST_ASSERT_EQ(lc_kernel_open_file("t/link", O_RDONLY | O_CLOEXEC, 0), -LC_ERR_LOOP);
        attr = (lc_mount_attr){ .clear = MOUNT_ATTR_NOSYMFOLLOW };
        TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    }
    TEST_ASSERT(holds("t/link", "x"));

    /* Access times: a value, so clear names MOUNT_ATTR__ATIME to set one. */
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_NOATIME };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), -LC_ERR_INVAL);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_NOATIME, .clear = MOUNT_ATTR_NOATIME };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), -LC_ERR_INVAL);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_NOATIME, .clear = MOUNT_ATTR__ATIME };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & (ST_NOATIME | ST_RELATIME), (uint64_t)ST_NOATIME);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_STRICTATIME, .clear = MOUNT_ATTR__ATIME };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & (ST_NOATIME | ST_RELATIME), 0u);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_RELATIME, .clear = MOUNT_ATTR__ATIME };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT_EQ(mount_flags("t") & (ST_NOATIME | ST_RELATIME), (uint64_t)ST_RELATIME);

    /* Propagation: one value of four. */
    attr = (lc_mount_attr){ .propagation = MS_PRIVATE | MS_SLAVE };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), -LC_ERR_INVAL);
    attr = (lc_mount_attr){ .propagation = TEST_MS_SHARED };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT(mount_line_has("t", " shared:"));
    attr = (lc_mount_attr){ .propagation = MS_PRIVATE };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), 0);
    TEST_ASSERT(!mount_line_has("t", " shared:"));

    /* A bit no kernel knows. */
    attr = (lc_mount_attr){ .set = 0x80000000u };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size), -LC_ERR_INVAL);

    /* The size: a larger struct, as a later lightc's, is taken while the
     * bytes past this kernel's are 0, and refused with E2BIG once one is
     * not, with nothing changed. A smaller one is refused. */
    size_t page = lc_runtime_page_size();
    uint8_t *bytes = lc_kernel_map_memory(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(bytes != MAP_FAILED);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_RDONLY };
    lc_bytes_copy(bytes, &attr, size);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, (const lc_mount_attr *)bytes, size + 8), 0);
    TEST_ASSERT_EQ(mount_flags("t") & ST_RDONLY, (uint64_t)ST_RDONLY);
    attr = (lc_mount_attr){ .clear = MOUNT_ATTR_RDONLY };
    lc_bytes_copy(bytes, &attr, size);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, (const lc_mount_attr *)bytes, page), 0);
    TEST_ASSERT_EQ(mount_flags("t") & ST_RDONLY, 0u);
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_RDONLY };
    lc_bytes_copy(bytes, &attr, size);
    bytes[size + 3] = 1;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, (const lc_mount_attr *)bytes, size + 8),
                   -LC_ERR_2BIG);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, (const lc_mount_attr *)bytes, page + 1),
                   -LC_ERR_2BIG);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, &attr, size - 8), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(mount_flags("t") & ST_RDONLY, 0u);
    (void)lc_kernel_unmap_memory(bytes, page);

    /* With the privilege, the kernel reads *attr. */
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "t", 0, NULL, size), -LC_ERR_FAULT);
}

static void test_mount_setattr_changes_attributes(void) {
    SANDBOX_RUN(attributes_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* ===== Falling back to mount(2) =====
 *
 * What a program does where the probes find a feature absent: a filter
 * that answers mount_setattr alone with ENOSYS stands in for Linux 5.10
 * and 5.11, and one that answers all three for a kernel before 5.2. Either
 * way the program makes a read-only copy of data on copy: with open_tree
 * and move_mount where it has them, else a bind mount, then a remount. */
static void fallback_body(void *arg) {
    const bool whole_api = *(const bool *)arg;
    if (!scratch()) return;
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "data", 0755), 0);
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "copy", 0755), 0);
    TEST_REQUIRE_EQ(make_file("data/file", "data"), 0);
    TEST_REQUIRE(refuse(whole_api ? mount_calls : mount_calls + 2, whole_api ? 3 : 1, LC_ERR_NOSYS));

    int32_t api = lc_probe_kernel(LC_KFEAT_MOUNT_API).error;
    int32_t setattr = lc_probe_kernel(LC_KFEAT_MOUNT_SETATTR).error;
    TEST_ASSERT_EQ(api, whole_api ? LC_ERR_NOSYS : 0);
    TEST_ASSERT_EQ(setattr, LC_ERR_NOSYS);

    lc_mount_attr attr = { .set = MOUNT_ATTR_RDONLY };
    if (api == 0) {
        lc_sysret tree = lc_kernel_open_tree(AT_FDCWD, "data", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
        TEST_REQUIRE(tree >= 0);
        TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, sizeof attr),
                       -LC_ERR_NOSYS);
        TEST_ASSERT_EQ(lc_kernel_move_mount((int32_t)tree, "", AT_FDCWD, "copy", MOVE_MOUNT_F_EMPTY_PATH), 0);
        lc_kernel_close_file((int32_t)tree);
    } else {
        TEST_ASSERT_EQ(lc_kernel_open_tree(AT_FDCWD, "data", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC),
                       -LC_ERR_NOSYS);
        TEST_ASSERT_EQ(lc_kernel_move_mount(AT_FDCWD, "data", AT_FDCWD, "copy", 0), -LC_ERR_NOSYS);
        TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "data", 0, &attr, sizeof attr), -LC_ERR_NOSYS);
        TEST_ASSERT_EQ(lc_kernel_mount("data", "copy", NULL, MS_BIND, NULL), 0);
    }
    TEST_ASSERT_EQ(lc_kernel_mount(NULL, "copy", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY, NULL), 0);
    TEST_ASSERT(holds("copy/file", "data"));
    TEST_ASSERT_EQ(make_file("copy/new", "x"), -LC_ERR_ROFS);
    TEST_ASSERT_EQ(make_file("data/new", "x"), 0);
    TEST_ASSERT(exists("copy/new"));
}

static void test_fallbacks_where_the_probes_find_none(void) {
    REQUIRE_SECCOMP();
    static const bool without_setattr = false, without_api = true;
    if (SANDBOX_RUN(fallback_body, (void *)&without_setattr, SANDBOX_DENY_SETGROUPS))
        SANDBOX_RUN(fallback_body, (void *)&without_api, SANDBOX_DENY_SETGROUPS);
}

/* ===== Idmapped mounts =====
 *
 * The body mounts a proc of its pid namespace on /proc, so that /proc/PID
 * names its children, and a tmpfs, whose user namespace is the body's.
 * data on it holds a file of owner 0. mapped_userns makes a second user
 * namespace, below the body's, which is what MOUNT_ATTR_IDMAP takes: the
 * body has CAP_SYS_ADMIN in it, as its creator, and it is not the
 * tmpfs's own. A copy of data that open_tree makes, idmapped with its fd
 * and attached with move_mount, shows the owners its map gives. */

/* The child that holds a new user namespace while its maker maps it. */
static int32_t holder_pipe[2];
static uint8_t holder_stack[64 * 1024];   /* the child runs on its own copy */

static int holder_main(void *unused) {
    (void)unused;
    lc_kernel_close_file(holder_pipe[1]);
    char byte;
    (void)lc_kernel_read_retry(holder_pipe[0], &byte, 1);   /* until the maker is done */
    return 0;
}

/* An fd of a new user namespace, a child of the caller's, with the uid
 * map uids and the gid map gids, each of one line, as lc_userns_set_maps
 * writes them. A child cloned into it holds it until the fd of its
 * /proc/PID/ns/user is open; the fd then keeps it. A negative errno if it
 * cannot. */
static lc_sysret mapped_userns(lc_id_range uids, lc_id_range gids) {
    lc_sysret ret = lc_kernel_create_pipe(holder_pipe, O_CLOEXEC);
    if (ret < 0) return ret;
    lc_sysret pid = lc_kernel_clone(CLONE_NEWUSER | SIGCHLD, holder_stack + sizeof holder_stack,
                                    holder_main, NULL);
    lc_kernel_close_file(holder_pipe[0]);
    if (pid < 0) {
        lc_kernel_close_file(holder_pipe[1]);
        return pid;
    }
    lc_result maps = lc_userns_set_maps((int32_t)pid, &uids, 1, &gids, 1, 0);
    if (maps.error != 0) {
        ret = -(lc_sysret)maps.error;
    } else {
        char path[64];
        lc_format f = lc_format_start(path, sizeof path);
        lc_format_add_text(&f, "/proc/");
        lc_format_add_signed(&f, pid);
        lc_format_add_text(&f, "/ns/user");
        lc_format_finish(&f);
        ret = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    }
    lc_kernel_close_file(holder_pipe[1]);
    int32_t status = -1;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return ret;
}

/* A proc of the body's pid namespace on /proc. */
static bool own_proc(void) {
    lc_sysret ret = lc_kernel_mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    TEST_ASSERT_EQ(ret, 0);
    return ret == 0;
}

/* A copy of data, idmapped with the user namespace userns and attached on
 * the directory at, which it makes. 0, or the errno of the call that
 * failed, which `step` names. */
static int32_t idmapped_copy(const char *at, lc_sysret userns, const char **step) {
    *step = "mkdir";
    lc_sysret ret = lc_kernel_mkdirat(AT_FDCWD, at, 0755);
    if (ret < 0) return (int32_t)-ret;
    *step = "open_tree";
    lc_sysret tree = lc_kernel_open_tree(AT_FDCWD, "data", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    if (tree < 0) return (int32_t)-tree;
    lc_mount_attr attr = { .set = MOUNT_ATTR_IDMAP, .userns_fd = (uint64_t)userns };
    *step = "mount_setattr";
    ret = lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, sizeof attr);
    if (ret == 0) {
        *step = "move_mount";
        ret = lc_kernel_move_mount((int32_t)tree, "", AT_FDCWD, at, MOVE_MOUNT_F_EMPTY_PATH);
    }
    lc_kernel_close_file((int32_t)tree);
    return ret < 0 ? (int32_t)-ret : 0;
}

/* Whether a tmpfs was idmapped: error is 0. Where the kernel refused it
 * with EINVAL or EPERM, as one before Linux 6.3 does, the test skips;
 * otherwise an error fails it. */
static bool idmapped(int32_t error, const char *step) {
    if (error == 0) return true;
    if ((error == LC_ERR_INVAL || error == LC_ERR_PERM) && !kernel_at_least(6, 3)) {
        static char why[200];
        char release[64];
        (void)read_text("/proc/sys/kernel/osrelease", release, sizeof release);
        for (char *p = release; *p; p++) {
            if (*p == '\n') *p = '\0';
        }
        lc_format f = lc_format_start(why, sizeof why);
        lc_format_add_text(&f, "tmpfs takes idmapped mounts from Linux 6.3, and this kernel, ");
        lc_format_add_text(&f, release);
        lc_format_add_text(&f, ", refused one: ");
        lc_format_add_text(&f, step);
        lc_format_add_text(&f, " gave ");
        lc_format_add_text(&f, lc_error_name(error));
        lc_format_finish(&f);
        _test_skip(why);
        return false;
    }
    _test_print_text("  ");
    _test_print_text(step);
    _test_print_text(" gave ");
    _test_print_text(lc_error_name(error));
    lc_print_newline(TEST_FD);
    TEST_ASSERT_EQ(error, 0);
    return false;
}

/* Prints a file's owner through two mounts, for the log. */
static void print_owners(const char *what, const lc_file_info *on_tmpfs, const lc_file_info *through) {
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(": ");
    lc_print_unsigned(TEST_FD, on_tmpfs->uid);
    _test_print_text(":");
    lc_print_unsigned(TEST_FD, on_tmpfs->gid);
    _test_print_text(" on the tmpfs, ");
    lc_print_unsigned(TEST_FD, through->uid);
    _test_print_text(":");
    lc_print_unsigned(TEST_FD, through->gid);
    _test_print_text(" through the idmapped mount\n");
}

/* Makes path as uid and gid id, in a child. Its exit status: 0 made, 1 the
 * ids could not be taken, 2 the file could not be made. */
static int32_t make_file_as(uint32_t id, const char *path) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        if (lc_kernel_setresgid(id, id, id) != 0 || lc_kernel_setresuid(id, id, id) != 0)
            lc_kernel_exit(1);
        lc_kernel_exit(make_file(path, "made") == 0 ? 0 : 2);
    }
    if (pid < 0) return -1;
    int32_t status = -1;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

static void idmapped_body(void *arg) {
    const bool range = *(const bool *)arg;
    if (!own_proc() || !scratch()) return;
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "data", 0755), 0);
    TEST_REQUIRE_EQ(make_file("data/file", "data"), 0);
    uint32_t overflow_uid = number_in("/proc/sys/kernel/overflowuid");
    uint32_t overflow_gid = number_in("/proc/sys/kernel/overflowgid");
    const char *step = "";

    /* A namespace whose id 0 is the body's 0: the owner 0 shows as 0, and
     * a file made through the mount is the maker's id there, 0. */
    lc_sysret same = mapped_userns((lc_id_range){ 0, 0, 1 }, (lc_id_range){ 0, 0, 1 });
    TEST_REQUIRE(same >= 0);
    if (!idmapped(idmapped_copy("same", same, &step), step)) return;
    lc_kernel_close_file((int32_t)same);
    lc_file_info on_tmpfs = status_of("data/file"), through = status_of("same/file");
    print_owners("data/file, idmapped with a namespace whose id 0 is the body's 0", &on_tmpfs, &through);
    TEST_ASSERT(on_tmpfs.uid == 0 && on_tmpfs.gid == 0);
    TEST_ASSERT(through.uid == 0 && through.gid == 0);
    TEST_ASSERT_EQ(through.inode, on_tmpfs.inode);
    TEST_ASSERT(mount_line_has("same", ",idmapped"));
    TEST_ASSERT(!mount_line_has("data", ",idmapped"));
    TEST_ASSERT_EQ(make_file("same/made", "made"), 0);
    lc_file_info made = status_of("data/made");
    TEST_ASSERT(made.uid == 0 && made.gid == 0);

    /* A namespace whose id 1 is the body's 0, and that has no id 0: the
     * owner 0 shows as the overflow id. */
    lc_sysret none = mapped_userns((lc_id_range){ 1, 0, 1 }, (lc_id_range){ 1, 0, 1 });
    TEST_REQUIRE(none >= 0);
    if (!idmapped(idmapped_copy("none", none, &step), step)) return;
    lc_kernel_close_file((int32_t)none);
    through = status_of("none/file");
    print_owners("data/file, idmapped with a namespace without id 0", &on_tmpfs, &through);
    TEST_ASSERT_EQ(through.uid, overflow_uid);
    TEST_ASSERT_EQ(through.gid, overflow_gid);
    TEST_ASSERT(holds("none/file", "data"));
    TEST_ASSERT_EQ(status_of("data/file").uid, 0u);

    if (!range) {
        /* A file made through it would be the maker's id there, 1, which
         * the tmpfs's namespace, of the one id 0, has not. */
        TEST_ASSERT_EQ(make_file("none/other", "x"), -LC_ERR_OVERFLOW);
        _test_print_text("  the caller maps one id, so no owner can shift: run as root, or "
                         "under unshare --map-auto --map-root-user, to see them shift\n");
        return;
    }
    /* With the ids of a range, the tmpfs has an id 1, but data shows the
     * overflow id as its owner, and the body's capabilities do not reach
     * a file whose owner has no id in its namespace. */
    TEST_ASSERT_EQ(make_file("none/other", "x"), -LC_ERR_ACCES);

    /* With ids 0 to RANGE - 1: a namespace whose ids 0 to SHIFT - 1 are
     * the body's SHIFT and up shows an owner N below SHIFT as SHIFT + N,
     * and one above as the overflow id. data, of mode 0755, shows as
     * SHIFT's, so uid SHIFT may make a file through the mount, which is
     * owned by 0 on the tmpfs. The body, 0, has no id in that namespace,
     * so it can make none. */
    TEST_REQUIRE_EQ(make_file("data/seven", "7"), 0);
    TEST_REQUIRE_EQ(lc_kernel_fchownat(AT_FDCWD, "data/seven", 7, 7, 0), 0);
    TEST_REQUIRE_EQ(make_file("data/high", "high"), 0);
    TEST_REQUIRE_EQ(lc_kernel_fchownat(AT_FDCWD, "data/high", SHIFT + 1, SHIFT + 1, 0), 0);
    lc_sysret shifted = mapped_userns((lc_id_range){ 0, SHIFT, SHIFT }, (lc_id_range){ 0, SHIFT, SHIFT });
    TEST_REQUIRE(shifted >= 0);
    if (!idmapped(idmapped_copy("shifted", shifted, &step), step)) return;
    lc_kernel_close_file((int32_t)shifted);

    through = status_of("shifted/file");
    print_owners("data/file, idmapped with ids shifted by 1000", &on_tmpfs, &through);
    TEST_ASSERT(through.uid == SHIFT && through.gid == SHIFT);
    on_tmpfs = status_of("data/seven");
    through = status_of("shifted/seven");
    print_owners("data/seven", &on_tmpfs, &through);
    TEST_ASSERT(on_tmpfs.uid == 7 && on_tmpfs.gid == 7);
    TEST_ASSERT(through.uid == SHIFT + 7 && through.gid == SHIFT + 7);
    through = status_of("shifted/high");
    TEST_ASSERT(through.uid == overflow_uid && through.gid == overflow_gid);
    TEST_ASSERT_EQ(make_file_as(SHIFT, "shifted/made_by_1000"), 0);
    made = status_of("data/made_by_1000");
    TEST_ASSERT(made.uid == 0 && made.gid == 0);
    made = status_of("shifted/made_by_1000");
    TEST_ASSERT(made.uid == SHIFT && made.gid == SHIFT);
    TEST_ASSERT_EQ(make_file("shifted/made_by_0", "x"), -LC_ERR_OVERFLOW);
}

/* The lines of a map that gives a sandbox ids 0 to RANGE - 1, each the
 * same id of the caller's, from the caller's map at path: one line per
 * line of it that those ids fall in, as the kernel takes a line only
 * within one line of the parent namespace's map. How many lines, or 0 if
 * the caller's namespace lacks one of the ids. */
static size_t range_lines(const char *path, lc_id_range *lines, size_t max) {
    char text[1024];
    if (read_text(path, text, sizeof text) <= 0) return 0;
    size_t count = 0;
    for (uint64_t next = 0; next < RANGE; ) {
        uint64_t end = 0;
        for (const char *line = text; *line && end == 0; ) {
            while (*line == ' ') line++;
            uint64_t inside = number_at(line, false);
            while (*line >= '0' && *line <= '9') line++;
            while (*line == ' ') line++;
            while (*line >= '0' && *line <= '9') line++;
            while (*line == ' ') line++;
            uint64_t ids = number_at(line, false);
            while (*line && *line != '\n') line++;
            if (*line) line++;
            if (inside <= next && next < inside + ids) end = inside + ids < RANGE ? inside + ids : RANGE;
        }
        if (end == 0 || count == max) return 0;
        lines[count++] = (lc_id_range){ (uint32_t)next, (uint32_t)next, (uint32_t)(end - next) };
        next = end;
    }
    return count;
}

/* Fills the maps of a sandbox of ids 0 to RANGE - 1, where the caller may
 * give it them: it is uid 0 and gid 0 with CAP_SETUID, CAP_SETGID and
 * CAP_SETFCAP, as root is, and its own user namespace has those ids. */
static lc_id_range range_uids[8], range_gids[8];
static size_t range_uid_count, range_gid_count;

static bool caller_has_a_range(void) {
    uint32_t uid = 1, gid = 1;
    char caps[64];
    if (!sandbox_caller_ids(&uid, &gid) || uid != 0 || gid != 0) return false;
    if (!status_field("CapEff:", caps, sizeof caps)) return false;
    uint64_t effective = number_at(caps, true);
    uint64_t needed = (1ull << CAP_SETUID) | (1ull << CAP_SETGID) | (1ull << CAP_SETFCAP);
    if ((effective & needed) != needed) return false;
    range_uid_count = range_lines("/proc/self/uid_map", range_uids, 8);
    range_gid_count = range_lines("/proc/self/gid_map", range_gids, 8);
    return range_uid_count > 0 && range_gid_count > 0;
}

static void test_idmapped_tmpfs(void) {
    static bool range;
    range = caller_has_a_range();
    if (!range) {
        SANDBOX_RUN(idmapped_body, &range, SANDBOX_DENY_SETGROUPS);
        return;
    }
    sandbox_options options = {
        .flags = SANDBOX_DENY_SETGROUPS,
        .uids = range_uids, .uid_count = range_uid_count,
        .gids = range_gids, .gid_count = range_gid_count,
    };
    SANDBOX_RUN_WITH(idmapped_body, &range, &options);
}

/* The kernel's refusals of MOUNT_ATTR_IDMAP, each before it changes
 * anything: of userns_fd, before it looks at the mount, then of the mount.
 * outside is an fd of the caller's user namespace, of which the body is
 * no child. */
static int32_t outside_userns = -1;

static void idmap_refusals_body(void *arg) {
    (void)arg;
    if (!own_proc() || !scratch()) return;
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "data", 0755), 0);
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "attached", 0755), 0);
    lc_sysret ns = mapped_userns((lc_id_range){ 0, 0, 1 }, (lc_id_range){ 0, 0, 1 });
    TEST_REQUIRE(ns >= 0);
    lc_sysret own = lc_kernel_open_file("/proc/self/ns/user", O_RDONLY | O_CLOEXEC, 0);
    lc_sysret mnt = lc_kernel_open_file("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC, 0);
    lc_sysret root = lc_kernel_open_file("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    lc_sysret own_path = lc_kernel_open_file("/proc/self/ns/user", O_PATH | O_CLOEXEC, 0);
    TEST_REQUIRE(own >= 0 && mnt >= 0 && root >= 0 && own_path >= 0);
    lc_sysret tree = lc_kernel_open_tree(AT_FDCWD, "data", OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    TEST_REQUIRE(tree >= 0);
    const size_t size = sizeof(lc_mount_attr);
    lc_mount_attr attr = { .set = MOUNT_ATTR_IDMAP };

    /* userns_fd: no fd, an fd opened with O_PATH, which the kernel takes
     * for none, an fd of no namespace, of a namespace of another kind, one
     * too large for an fd, and the caller's own namespace, in which the
     * body has no capability. */
    attr.userns_fd = 1000;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_BADF);
    attr.userns_fd = (uint64_t)own_path;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_BADF);
    attr.userns_fd = (uint64_t)root;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_INVAL);
    attr.userns_fd = (uint64_t)mnt;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_INVAL);
    attr.userns_fd = 1ull << 32;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_INVAL);
    attr.userns_fd = (uint64_t)outside_userns;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_PERM);
    /* MOUNT_ATTR_IDMAP cannot be cleared. */
    attr = (lc_mount_attr){ .clear = MOUNT_ATTR_IDMAP, .userns_fd = (uint64_t)ns };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_INVAL);

    /* The mount: the tmpfs's own namespace, the body's, is no idmap of it. */
    attr = (lc_mount_attr){ .set = MOUNT_ATTR_IDMAP, .userns_fd = (uint64_t)own };
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_INVAL);
    /* Where tmpfs takes idmaps: a mount that is attached, and a copy
     * idmapped already. */
    attr.userns_fd = (uint64_t)ns;
    lc_sysret first = lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size);
    if (!idmapped(first < 0 ? (int32_t)-first : 0, "mount_setattr")) return;
    TEST_ASSERT_EQ(lc_kernel_mount_setattr((int32_t)tree, "", AT_EMPTY_PATH, &attr, size), -LC_ERR_PERM);
    TEST_ASSERT_EQ(lc_kernel_move_mount((int32_t)tree, "", AT_FDCWD, "attached", MOVE_MOUNT_F_EMPTY_PATH), 0);
    lc_kernel_close_file((int32_t)tree);
    TEST_ASSERT_EQ(lc_kernel_mount_setattr(AT_FDCWD, "data", 0, &attr, size), -LC_ERR_INVAL);
    lc_kernel_close_file((int32_t)ns);
}

static void test_idmap_refusals(void) {
    outside_userns = (int32_t)lc_kernel_open_file("/proc/self/ns/user", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(outside_userns >= 0);
    SANDBOX_RUN(idmap_refusals_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* ===== The cgroup namespace =====
 *
 * After unshare(CLONE_NEWCGROUP), /proc/self/ns/cgroup names another
 * namespace, and /proc/self/cgroup shows the caller's cgroup as "/" on
 * each line, as it does for a child that clone put in a new one. */

static char caller_cgroup_ns[64];

/* Whether each line of /proc/self/cgroup, "ID:CONTROLLERS:PATH", has the
 * path "/". */
static bool cgroup_is_root(void) {
    char text[2048];
    lc_sysret n = read_text("/proc/self/cgroup", text, sizeof text);
    if (n <= 0) return false;
    for (const char *line = text; *line; ) {
        const char *end = line;
        while (*end && *end != '\n') end++;
        const char *path = line;
        for (int colons = 0; path < end && colons < 2; path++)
            if (*path == ':') colons++;
        if (end - path != 1 || *path != '/') return false;
        line = *end ? end + 1 : end;
    }
    return true;
}

static void cgroup_unshare_body(void *arg) {
    (void)arg;
    char before[64], after[64];
    TEST_REQUIRE(link_of("/proc/self/ns/cgroup", before, sizeof before) > 0);
    TEST_ASSERT(same_text(before, caller_cgroup_ns));
    TEST_REQUIRE_EQ(lc_kernel_unshare(CLONE_NEWCGROUP), 0);
    TEST_REQUIRE(link_of("/proc/self/ns/cgroup", after, sizeof after) > 0);
    _test_print_text("  /proc/self/ns/cgroup: ");
    _test_print_text(before);
    _test_print_text(" before the unshare, ");
    _test_print_text(after);
    _test_print_text(" after\n");
    TEST_ASSERT(!same_text(before, after));
    TEST_ASSERT(cgroup_is_root());
}

static void cgroup_clone_body(void *arg) {
    (void)arg;
    char link[64];
    TEST_REQUIRE(link_of("/proc/self/ns/cgroup", link, sizeof link) > 0);
    TEST_ASSERT(!same_text(link, caller_cgroup_ns));
    TEST_ASSERT(cgroup_is_root());
}

static void test_clone_newcgroup(void) {
    TEST_REQUIRE(link_of("/proc/self/ns/cgroup", caller_cgroup_ns, sizeof caller_cgroup_ns) > 0);
    sandbox_options in_clone = { .flags = SANDBOX_DENY_SETGROUPS, .clone_flags = CLONE_NEWCGROUP };
    if (SANDBOX_RUN(cgroup_unshare_body, NULL, SANDBOX_DENY_SETGROUPS))
        SANDBOX_RUN_WITH(cgroup_clone_body, NULL, &in_clone);
}

/* ===== The time namespace =====
 *
 * unshare(CLONE_NEWTIME) leaves the body in its time namespace: only
 * /proc/self/ns/time_for_children names the new one. The offset written
 * to /proc/self/timens_offsets moves CLOCK_MONOTONIC of a child forked
 * after, which is in the new namespace, and once it is, the offsets are
 * fixed. setns(CLONE_NEWTIME) moves the body in too. */

#define OFFSET_SECONDS 86400

static int64_t monotonic_seconds(void) {
    lc_timespec now = {0};
    TEST_ASSERT_EQ(lc_kernel_get_clock(TEST_CLOCK_MONOTONIC, &now), 0);
    return now.seconds;
}

static void time_body(void *arg) {
    (void)arg;
    char time_ns[64], children_ns[64], link[64];
    if (link_of("/proc/self/ns/time", time_ns, sizeof time_ns) < 0)
        TEST_SKIP("no time namespaces here: the kernel is built without CONFIG_TIME_NS");
    lc_sysret ret = lc_kernel_unshare(CLONE_NEWTIME);
    if (ret == -LC_ERR_INVAL)
        TEST_SKIP("unshare(CLONE_NEWTIME) gives EINVAL: no CONFIG_TIME_NS");
    TEST_REQUIRE_EQ(ret, 0);
    TEST_ASSERT(link_of("/proc/self/ns/time", link, sizeof link) > 0 && same_text(link, time_ns));
    TEST_REQUIRE(link_of("/proc/self/ns/time_for_children", children_ns, sizeof children_ns) > 0);
    _test_print_text("  /proc/self/ns/time: ");
    _test_print_text(time_ns);
    _test_print_text(", and time_for_children after the unshare: ");
    _test_print_text(children_ns);
    lc_print_newline(TEST_FD);
    TEST_ASSERT(!same_text(children_ns, time_ns));

    static const char offsets[] = "monotonic 86400 0\n";
    lc_sysret fd = lc_kernel_open_file("/proc/self/timens_offsets", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_write_all((int32_t)fd, offsets, sizeof offsets - 1),
                   (lc_sysret)(sizeof offsets - 1));
    lc_kernel_close_file((int32_t)fd);

    int64_t start = monotonic_seconds();
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        _test_current_failed = 0;
        TEST_ASSERT(link_of("/proc/self/ns/time", link, sizeof link) > 0 && same_text(link, children_ns));
        int64_t ahead = monotonic_seconds() - start;
        TEST_ASSERT(ahead >= OFFSET_SECONDS && ahead < OFFSET_SECONDS + 60);
        lc_kernel_exit(_test_current_failed > 0 ? 1 : 0);
    }
    TEST_REQUIRE(pid > 0);
    int32_t status = -1;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT(monotonic_seconds() - start < 60);

    /* A process has entered it: its offsets stay. */
    fd = lc_kernel_open_file("/proc/self/timens_offsets", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_write_bytes((int32_t)fd, offsets, sizeof offsets - 1), -LC_ERR_ACCES);
    lc_kernel_close_file((int32_t)fd);

    /* setns: the body joins it, by an fd of it of the right kind. */
    fd = lc_kernel_open_file("/proc/self/ns/time_for_children", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    TEST_ASSERT_EQ(lc_kernel_setns((int32_t)fd, CLONE_NEWCGROUP), -LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_setns((int32_t)fd, CLONE_NEWTIME), 0);
    lc_kernel_close_file((int32_t)fd);
    TEST_ASSERT(link_of("/proc/self/ns/time", link, sizeof link) > 0 && same_text(link, children_ns));
    TEST_ASSERT(monotonic_seconds() - start >= OFFSET_SECONDS);
}

static void test_clone_newtime(void) {
    SANDBOX_RUN(time_body, NULL, SANDBOX_DENY_SETGROUPS);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, SCRATCH, 0755);
    if (made != 0 && made != -LC_ERR_EXIST) {
        _test_print_text("cannot make " SCRATCH "\n");
        return 1;
    }

    TEST_RUN(test_open_tree_opens_a_mount);
    TEST_RUN(test_move_mount_checks_privilege_first);
    TEST_RUN(test_mount_setattr_checks_flags_and_size_first);
    TEST_RUN(test_each_call_gives_enosys_under_a_filter);
    TEST_RUN(test_mount_setattr_alone_can_be_absent);
    TEST_RUN(test_open_tree_copies_and_move_mount_attaches);
    TEST_RUN(test_mount_setattr_changes_attributes);
    TEST_RUN(test_fallbacks_where_the_probes_find_none);
    TEST_RUN(test_idmapped_tmpfs);
    TEST_RUN(test_idmap_refusals);
    TEST_RUN(test_clone_newcgroup);
    TEST_RUN(test_clone_newtime);

    (void)lc_kernel_unlinkat(AT_FDCWD, SCRATCH, AT_REMOVEDIR);
    return test_main();
}
