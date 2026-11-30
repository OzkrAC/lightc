/*
 * test_file_map — a whole file mapped read-only with lc_file_map.
 *
 * lc_file_map opens a file, takes its size from statx of the fd, maps it
 * PROT_READ and MAP_PRIVATE, and closes the fd; a zero-length file gives
 * an empty map. These tests check what a map holds, its empty, missing,
 * sparse and huge cases, what is not a regular file, the flags, and what a
 * file that is replaced, written or truncated does to a live map. Two
 * tests stop the call at its statx with a seccomp filter that hands the
 * call to a process of the test's own (SECCOMP_RET_USER_NOTIF): one
 * renames another file over the path there, and one reads the flags of
 * the fd the call holds. In the faultinject build, the open, statx, mmap,
 * madvise and close are made to fail once each.
 *
 * Each test makes the files it needs under build/test_file_map.dir, from
 * the source root, where ninja test runs the suite; main removes them
 * before the first test and after the last, as a test that dies by the
 * signal it expects leaves its files.
 *
 * Under qemu-user, which runs no seccomp filter of a guest's, the two
 * tests that stop the call at its statx skip.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/socket.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

#define BASE     "build/test_file_map.dir"
#define MAPPED     BASE "/file"
#define OTHER    BASE "/other"
#define LINK     BASE "/link"
#define FIFO     BASE "/fifo"
#define SOCK     BASE "/sock"
#define SUBDIR      BASE "/dir"
#define SPARSE   BASE "/sparse"

/* --- seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them --- */

#define PR_SET_PDEATHSIG                  1
#define PR_SET_DUMPABLE                   4
#define PR_SET_NO_NEW_PRIVS               38
#define SECCOMP_SET_MODE_FILTER           1
#define SECCOMP_FILTER_FLAG_NEW_LISTENER  (1u << 3)
#define SECCOMP_RET_KILL_PROCESS          0x80000000u
#define SECCOMP_RET_USER_NOTIF            0x7fc00000u
#define SECCOMP_RET_ALLOW                 0x7fff0000u
#define SECCOMP_USER_NOTIF_FLAG_CONTINUE  (1u << 0)
#define BPF_LD_W_ABS                      0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K                         0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K                         0x06    /* BPF_RET | BPF_K */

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

typedef struct {
    int32_t  nr;
    uint32_t arch;
    uint64_t instruction_pointer;
    uint64_t args[6];
} seccomp_data;

typedef struct {
    uint64_t     id;
    uint32_t     pid;
    uint32_t     flags;
    seccomp_data data;
} seccomp_notif;

typedef struct {
    uint64_t id;
    int64_t  val;
    int32_t  error;
    uint32_t flags;
} seccomp_notif_resp;

_Static_assert(sizeof(seccomp_notif) == 80, "struct seccomp_notif is 80 bytes");
_Static_assert(sizeof(seccomp_notif_resp) == 24, "struct seccomp_notif_resp is 24 bytes");

/* _IOWR('!', 0, struct seccomp_notif) and _IOWR('!', 1, struct
 * seccomp_notif_resp), the same on both arches. */
#define SECCOMP_IOCTL_NOTIF_RECV  0xc0502100u
#define SECCOMP_IOCTL_NOTIF_SEND  0xc0182101u

/* --- Files --- */

static void remove_base(void) {
    static const char *const files[] = { MAPPED, OTHER, LINK, FIFO, SOCK, SPARSE };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
        (void)lc_kernel_unlinkat(AT_FDCWD, files[i], 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, SUBDIR, AT_REMOVEDIR);
    (void)lc_kernel_unlinkat(AT_FDCWD, BASE, AT_REMOVEDIR);
}

static bool make_base(void) {
    lc_sysret ret = lc_kernel_mkdirat(AT_FDCWD, BASE, 0700);
    return ret == 0 || ret == -LC_ERR_EXIST;
}

/* The byte at offset i of a file that pattern_file writes. */
static uint8_t pattern(size_t i) {
    return (uint8_t)(i * 7 + 3);
}

/* Write size bytes to path: the pattern, or byte when it is not -1. */
static bool write_file(const char *path, size_t size, int32_t byte) {
    static uint8_t chunk[65536];
    lc_sysret fd = lc_kernel_open_file(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        size_t n = size - done < sizeof chunk ? size - done : sizeof chunk;
        for (size_t i = 0; i < n; i++) chunk[i] = byte < 0 ? pattern(done + i) : (uint8_t)byte;
        ok = lc_kernel_write_all((int32_t)fd, chunk, n) == (lc_sysret)n;
        done += n;
    }
    lc_kernel_close_file((int32_t)fd);
    return ok;
}

/* Does every byte of data[from, to) equal byte, or the pattern when it is
 * -1? */
static bool bytes_are(const uint8_t *data, size_t from, size_t to, int32_t byte) {
    for (size_t i = from; i < to; i++)
        if (data[i] != (byte < 0 ? pattern(i) : (uint8_t)byte)) return false;
    return true;
}

/* How many fds the process has open. */
static int32_t open_fds(void) {
    int32_t count = 0;
    for (int32_t fd = 0; fd < 4096; fd++)
        if (lc_kernel_fcntl(fd, F_GETFD, 0) >= 0) count++;
    return count;
}

/* The pages the process has resident, the second field of
 * /proc/self/statm, or -1. */
static int64_t resident_pages(void) {
    uint8_t *data;
    size_t size;
    if (lc_file_read_all("/proc/self/statm", &data, &size).error != 0) return -1;
    size_t i = 0;
    while (i < size && data[i] != ' ') i++;
    int64_t pages = -1;
    for (i++; i < size && data[i] >= '0' && data[i] <= '9'; i++)
        pages = (pages < 0 ? 0 : pages * 10) + (data[i] - '0');
    lc_heap_free(data);
    return pages;
}

/* Make this process dump no core when it dies, as a death test's must
 * not: CI's runners dump one for each death. */
static void not_dumpable(void) {
    if (lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
        _test_print_text("  prctl(PR_SET_DUMPABLE, 0) failed\n");
}

/* ===== What a map holds ===== */

/* The map is the file: its size, its bytes from data, page-aligned, and
 * zeros from its end to the end of the page. The fd is closed before the
 * call returns. lc_file_unmap leaves the map empty, and a second unmap of
 * it is safe. */
static void test_map_holds_the_whole_file(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 10000, -1));
    int32_t fds = open_fds();

    lc_file_mapping m;
    lc_result r = lc_file_map(MAPPED, 0, &m);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, 10000);
    TEST_ASSERT_EQ(m.size, (size_t)10000);
    TEST_REQUIRE_NOT_NULL(m.data);
    TEST_ASSERT_EQ((uintptr_t)m.data % lc_runtime_page_size(), (uintptr_t)0);
    TEST_ASSERT(bytes_are(m.data, 0, 10000, -1));
    size_t page = lc_runtime_page_size();
    TEST_ASSERT(bytes_are(m.data, 10000, (10000 + page - 1) / page * page, 0));
    TEST_ASSERT_EQ(open_fds(), fds);

    lc_file_unmap(&m);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(m.size, (size_t)0);
    lc_file_unmap(&m);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(open_fds(), fds);
}

/* A zero-length file gives the empty map, with no error, where mmap of 0
 * bytes fails with EINVAL. */
static void test_map_empty_file(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 0, -1));
    int32_t fds = open_fds();

    lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
    lc_result r = lc_file_map(MAPPED, LC_FILE_MAP_WILLNEED | LC_FILE_MAP_POPULATE, &m);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(m.size, (size_t)0);
    TEST_ASSERT_EQ(open_fds(), fds);
    lc_file_unmap(&m);
    TEST_ASSERT_NULL(m.data);
}

/* A missing file, or a missing directory on the way to it, gives
 * LC_ERR_NOENT and leaves the map empty, whatever it held. */
static void test_map_missing_file(void) {
    TEST_REQUIRE(make_base());
    (void)lc_kernel_unlinkat(AT_FDCWD, MAPPED, 0);
    int32_t fds = open_fds();

    lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
    lc_result r = lc_file_map(MAPPED, 0, &m);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(m.size, (size_t)0);

    m = (lc_file_mapping){ .data = (const uint8_t *)MAPPED, .size = 99 };
    r = lc_file_map(BASE "/no/such/file", 0, &m);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(open_fds(), fds);
}

/* A symlink is followed, as an open follows it. */
static void test_map_follows_a_symlink(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 5000, -1));
    (void)lc_kernel_unlinkat(AT_FDCWD, LINK, 0);
    TEST_REQUIRE_EQ(lc_kernel_symlinkat("file", AT_FDCWD, LINK), 0);

    lc_file_mapping m;
    TEST_REQUIRE_OK(lc_file_map(LINK, 0, &m));
    TEST_ASSERT_EQ(m.size, (size_t)5000);
    TEST_ASSERT(bytes_are(m.data, 0, 5000, -1));
    lc_file_unmap(&m);
}

/* The map is read-only: a store to it is killed by SIGSEGV. */
static void test_map_is_read_only(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 100, 'r'));
    lc_file_mapping m;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &m));
    not_dumpable();
    TEST_EXPECT_SIGNAL(LC_SIGSEGV);
    *(volatile uint8_t *)(uintptr_t)m.data = 'w';
}

/* ===== Sizes ===== */

#define GIB4         ((size_t)1 << 32)
#define SPARSE_SIZE  (GIB4 + 65536 + 7)

/*
 * A sparse file of 4 GiB and 64 KiB and 7 bytes, which holds three
 * writes: "head" at 0, "acrossGB" from 4 bytes below 4 GiB, and "theend!"
 * as its last 7 bytes. It is made with lseek and three small writes, and
 * its holes take no block: the test writes some 20 bytes, not 4 GiB, and
 * checks that the file it made holds under 1 MiB of blocks. The map is of
 * the whole, so a size cut to 32 bits would show, and reading its first
 * page, a page of a hole, the two pages at 4 GiB and its last page leaves
 * the process's resident memory within 16 MiB of what it was.
 */
static void test_map_sparse_file_over_4gib(void) {
    TEST_REQUIRE(make_base());
    lc_sysret fd = lc_kernel_open_file(SPARSE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    TEST_REQUIRE(fd >= 0);
    int32_t f = (int32_t)fd;

    /* A filesystem that keeps no holes would write the 4 GiB: try 1 MiB
     * first, and skip where that takes blocks. */
    lc_file_info info;
    bool holes = lc_kernel_write_all(f, "head", 4) == 4 &&
                 lc_kernel_seek_position(f, 1 << 20, SEEK_SET) == 1 << 20 &&
                 lc_kernel_write_all(f, "", 1) == 1 &&
                 lc_file_stat_fd(f, &info).error == 0 && info.blocks * 512 < (1 << 20);
    if (!holes) {
        lc_kernel_close_file(f);
        (void)lc_kernel_unlinkat(AT_FDCWD, SPARSE, 0);
        TEST_SKIP("the filesystem of build/ keeps no holes in a file");
    }
    bool written = lc_kernel_seek_position(f, (int64_t)GIB4 - 4, SEEK_SET) == (int64_t)GIB4 - 4 &&
                   lc_kernel_write_all(f, "acrossGB", 8) == 8 &&
                   lc_kernel_seek_position(f, (int64_t)SPARSE_SIZE - 7, SEEK_SET) == (int64_t)SPARSE_SIZE - 7 &&
                   lc_kernel_write_all(f, "theend!", 7) == 7 &&
                   lc_file_stat_fd(f, &info).error == 0;
    lc_kernel_close_file(f);
    TEST_REQUIRE(written);
    TEST_ASSERT_EQ(info.size, (uint64_t)SPARSE_SIZE);
    TEST_ASSERT(info.blocks * 512 < (1 << 20));

    int64_t before = resident_pages();
    lc_file_mapping m;
    lc_result r = lc_file_map(SPARSE, 0, &m);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, (int64_t)SPARSE_SIZE);
    TEST_ASSERT_EQ(m.size, SPARSE_SIZE);
    TEST_ASSERT(lc_string_equal((const char *)m.data, 4, "head", 4));
    TEST_ASSERT_EQ(m.data[GIB4 / 2], (uint8_t)0);
    TEST_ASSERT(lc_string_equal((const char *)m.data + GIB4 - 4, 8, "acrossGB", 8));
    TEST_ASSERT(lc_string_equal((const char *)m.data + SPARSE_SIZE - 7, 7, "theend!", 7));
    TEST_ASSERT_EQ(m.data[SPARSE_SIZE], (uint8_t)0);   /* past the end, in its page */
    int64_t after = resident_pages();
    TEST_ASSERT(before > 0 && after > 0);
    TEST_ASSERT(after - before < (int64_t)((16 << 20) / lc_runtime_page_size()));
    lc_file_unmap(&m);
    (void)lc_kernel_unlinkat(AT_FDCWD, SPARSE, 0);
}

/*
 * A file larger than the address space gives LC_ERR_NOMEM, from mmap: a
 * memfd, on tmpfs, which takes a file of 2^62 bytes and 1, with one byte
 * written at 2^62, through its /proc/self/fd link. No fd is left open.
 */
static void test_map_larger_than_address_space(void) {
    lc_sysret memfd = lc_kernel_memfd_create("test_file_map", MFD_CLOEXEC);
    TEST_REQUIRE(memfd >= 0);
    const int64_t far = (int64_t)1 << 62;
    TEST_REQUIRE_EQ(lc_kernel_seek_position((int32_t)memfd, far, SEEK_SET), far);
    TEST_REQUIRE_EQ(lc_kernel_write_all((int32_t)memfd, "x", 1), 1);
    char path[32] = "/proc/self/fd/";
    size_t n = lc_string_length(path);
    char digits[12];
    size_t d = 0;
    for (int64_t v = memfd; d == 0 || v > 0; v /= 10) digits[d++] = (char)('0' + v % 10);
    while (d > 0) path[n++] = digits[--d];
    path[n] = '\0';
    int32_t fds = open_fds();

    lc_file_mapping m = { .data = (const uint8_t *)path, .size = 99 };
    lc_result r = lc_file_map(path, 0, &m);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOMEM);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(m.size, (size_t)0);
    TEST_ASSERT_EQ(open_fds(), fds);
    lc_kernel_close_file((int32_t)memfd);
}

/* ===== What is not a regular file ===== */

/* A directory gives LC_ERR_ISDIR; a FIFO, at once, and a device give
 * LC_ERR_NODEV; a socket gives LC_ERR_NXIO, from the open. None leaves an
 * fd open or the map filled. */
static void test_map_refuses_what_is_not_regular(void) {
    TEST_REQUIRE(make_base());
    (void)lc_kernel_mkdirat(AT_FDCWD, SUBDIR, 0700);
    (void)lc_kernel_unlinkat(AT_FDCWD, FIFO, 0);
    TEST_REQUIRE_EQ(lc_kernel_mknodat(AT_FDCWD, FIFO, S_IFIFO | 0600, 0), 0);
    (void)lc_kernel_unlinkat(AT_FDCWD, SOCK, 0);
    lc_result sock = lc_socket_open(LC_AF_UNIX, LC_SOCK_STREAM, 0);
    TEST_REQUIRE_OK(sock);
    struct { uint16_t family; char path[108]; } address = { .family = LC_AF_UNIX };
    lc_bytes_copy(address.path, SOCK, sizeof SOCK);
    TEST_REQUIRE_EQ(lc_syscall3(SYS_bind, sock.value, (int64_t)&address, sizeof address), 0);
    int32_t fds = open_fds();

    static const struct { const char *path; int32_t error; } cases[] = {
        { SUBDIR, LC_ERR_ISDIR },
        { BASE, LC_ERR_ISDIR },
        { FIFO, LC_ERR_NODEV },
        { "/dev/null", LC_ERR_NODEV },
        { SOCK, LC_ERR_NXIO },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
        lc_result r = lc_file_map(cases[i].path, LC_FILE_MAP_WILLNEED, &m);
        if (r.error != cases[i].error) {
            _test_print_text("  ");
            _test_print_text(cases[i].path);
            _test_print_text(":\n");
        }
        TEST_ASSERT_EQ(r.error, cases[i].error);
        TEST_ASSERT_NULL(m.data);
        TEST_ASSERT_EQ(m.size, (size_t)0);
        TEST_ASSERT_EQ(open_fds(), fds);
    }
    lc_kernel_close_file((int32_t)sock.value);
}

/* A file of /proc reports size 0, so it maps empty, whatever it holds:
 * lc_file_read_all reads it whole. */
static void test_map_proc_file_maps_empty(void) {
    lc_file_mapping m;
    lc_result r = lc_file_map("/proc/self/status", 0, &m);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(m.size, (size_t)0);
}

/* A sysfs attribute reports a page, but sysfs maps none: LC_ERR_NODEV,
 * from mmap, with no fd left open. */
static void test_map_sysfs_attribute_gives_nodev(void) {
    static const char path[] = "/sys/devices/system/cpu/online";
    lc_file_info info;
    if (lc_file_stat(path, &info).error != 0) TEST_SKIP("no /sys/devices/system/cpu/online");
    TEST_REQUIRE(info.size > 0);
    int32_t fds = open_fds();
    lc_file_mapping m;
    TEST_ASSERT_EQ(lc_file_map(path, 0, &m).error, LC_ERR_NODEV);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(open_fds(), fds);
}

/* ===== Flags and arguments ===== */

/* A flag lightc does not know, a NULL path or a NULL map gives
 * LC_ERR_INVAL, with no fd opened, and the map, when there is one, is
 * left empty. */
static void test_map_refuses_bad_arguments(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 100, 'a'));
    int32_t fds = open_fds();

    static const int32_t bad_flags[] = { 0x4, 0x80, (int32_t)0x80000000, -1 };
    for (size_t i = 0; i < sizeof bad_flags / sizeof bad_flags[0]; i++) {
        lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
        TEST_ASSERT_EQ(lc_file_map(MAPPED, bad_flags[i], &m).error, LC_ERR_INVAL);
        TEST_ASSERT_NULL(m.data);
        TEST_ASSERT_EQ(m.size, (size_t)0);
    }
    lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
    TEST_ASSERT_EQ(lc_file_map(NULL, 0, &m).error, LC_ERR_INVAL);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(lc_file_map(MAPPED, 0, NULL).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(open_fds(), fds);
}

/* LC_FILE_MAP_WILLNEED gives the same map. */
static void test_map_willneed(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 1 << 20, -1));
    int32_t fds = open_fds();
    lc_file_mapping m;
    lc_result r = lc_file_map(MAPPED, LC_FILE_MAP_WILLNEED, &m);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, 1 << 20);
    TEST_ASSERT_EQ(m.size, (size_t)1 << 20);
    TEST_ASSERT(bytes_are(m.data, 0, 1 << 20, -1));
    TEST_ASSERT_EQ(open_fds(), fds);
    lc_file_unmap(&m);
}

/*
 * LC_FILE_MAP_POPULATE maps every page of the file before the call
 * returns, so the process's resident memory grows by the file's size
 * before any read; without it, it grows by none of it. The file, just
 * written, is in the page cache, so a page counts once it is mapped.
 */
static void test_map_populate_maps_every_page(void) {
    TEST_REQUIRE(make_base());
    const size_t size = (size_t)8 << 20;
    TEST_REQUIRE(write_file(MAPPED, size, -1));
    const int64_t pages = (int64_t)(size / lc_runtime_page_size());

    int64_t before = resident_pages();
    lc_file_mapping lazy;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &lazy));
    int64_t after_lazy = resident_pages();
    lc_file_mapping populated;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, LC_FILE_MAP_POPULATE, &populated));
    int64_t after_populated = resident_pages();
    TEST_REQUIRE(before > 0 && after_lazy > 0 && after_populated > 0);
    TEST_ASSERT(after_lazy - before < pages / 4);
    TEST_ASSERT(after_populated - after_lazy >= pages - pages / 16);
    TEST_ASSERT_EQ(populated.size, size);
    TEST_ASSERT(bytes_are(populated.data, 0, size, -1));
    lc_file_unmap(&lazy);
    lc_file_unmap(&populated);
}

/* ===== The file under a live map ===== */

/* A file renamed over the path leaves a map of the old one whole, and the
 * path's next map is of the new; the path removed leaves it whole too. */
static void test_map_keeps_a_file_replaced_after(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 5000, 'o'));
    TEST_REQUIRE(write_file(OTHER, 20000, 'n'));

    lc_file_mapping old;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &old));
    TEST_REQUIRE_EQ(lc_kernel_renameat2(AT_FDCWD, OTHER, AT_FDCWD, MAPPED, 0), 0);
    TEST_ASSERT_EQ(old.size, (size_t)5000);
    TEST_ASSERT(bytes_are(old.data, 0, 5000, 'o'));

    lc_file_mapping fresh;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &fresh));
    TEST_ASSERT_EQ(fresh.size, (size_t)20000);
    TEST_ASSERT(bytes_are(fresh.data, 0, 20000, 'n'));

    TEST_REQUIRE_EQ(lc_kernel_unlinkat(AT_FDCWD, MAPPED, 0), 0);
    TEST_ASSERT(bytes_are(old.data, 0, 5000, 'o'));
    TEST_ASSERT(bytes_are(fresh.data, 0, 20000, 'n'));
    lc_file_unmap(&old);
    lc_file_unmap(&fresh);
}

/* A write into the file in place shows in the map, which maps the page
 * cache's pages of the file. */
static void test_map_shows_a_write_in_place(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 8192, 'a'));
    lc_file_mapping m;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &m));
    TEST_REQUIRE(bytes_are(m.data, 0, 8192, 'a'));

    lc_sysret fd = lc_kernel_open_file(MAPPED, O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    bool written = lc_kernel_seek_position((int32_t)fd, 4096, SEEK_SET) == 4096 &&
                   lc_kernel_write_all((int32_t)fd, "XYZ", 3) == 3;
    lc_kernel_close_file((int32_t)fd);
    TEST_REQUIRE(written);
    TEST_ASSERT(lc_string_equal((const char *)m.data + 4096, 3, "XYZ", 3));
    TEST_ASSERT(bytes_are(m.data, 0, 4096, 'a'));
    TEST_ASSERT(bytes_are(m.data, 4099, 8192, 'a'));
    lc_file_unmap(&m);
}

/* A file truncated under the map, to 50 bytes and written again, reads
 * as 0 from its new end to the end of that page, and a read of the next
 * page, wholly past the end, is killed by SIGBUS. */
static void test_map_truncated_file_faults_past_its_end(void) {
    TEST_REQUIRE(make_base());
    size_t page = lc_runtime_page_size();
    TEST_REQUIRE(write_file(MAPPED, 3 * page, 'a'));
    lc_file_mapping m;
    TEST_REQUIRE_OK(lc_file_map(MAPPED, 0, &m));
    TEST_REQUIRE_EQ(m.size, 3 * page);

    lc_sysret fd = lc_kernel_open_file(MAPPED, O_WRONLY | O_TRUNC | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    lc_sysret w = lc_kernel_write_all((int32_t)fd, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 50);
    lc_kernel_close_file((int32_t)fd);
    TEST_REQUIRE_EQ(w, 50);
    TEST_ASSERT(bytes_are(m.data, 0, 50, 'b'));
    TEST_ASSERT(bytes_are(m.data, 50, page, 0));
    TEST_ASSERT_EQ(m.size, 3 * page);   /* the map's size is still the old one */

    not_dumpable();
    TEST_EXPECT_SIGNAL(LC_SIGBUS);
    (void)*(volatile const uint8_t *)(m.data + page);
}

/* ===== The call stopped at its statx ===== */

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

/* What the process that takes the statx does there. */
enum { AT_STATX_RENAME, AT_STATX_READ_FLAGS };

/* The exit codes of that process: 0 when it did it. */
enum {
    HOOK_RECEIVE_FAILED = 10, HOOK_NOT_STATX, HOOK_SEND_FAILED,
    HOOK_RENAME_FAILED = 20,
    HOOK_NO_FDINFO = 30, HOOK_NOT_CLOSE_ON_EXEC, HOOK_NOT_READ_ONLY,
};

/* Writes value in decimal at *at in buf, and moves *at past it. */
static void put_decimal(char *buf, size_t *at, uint64_t value) {
    char digits[20];
    size_t n = 0;
    do digits[n++] = (char)('0' + value % 10); while ((value /= 10) > 0);
    while (n > 0) buf[(*at)++] = digits[--n];
}

/* The flags of fd in process pid, from its fdinfo's "flags:" line, in
 * octal, or -1. */
static int64_t fdinfo_flags(uint32_t pid, int32_t fd) {
    char path[64] = "/proc/";
    size_t at = lc_string_length(path);
    put_decimal(path, &at, pid);
    lc_bytes_copy(path + at, "/fdinfo/", 8);
    at += 8;
    put_decimal(path, &at, (uint64_t)fd);
    path[at] = '\0';

    uint8_t *data;
    size_t size;
    if (lc_file_read_all(path, &data, &size).error != 0) return -1;
    int64_t flags = -1;
    for (size_t i = 0; i + 6 <= size; i++) {
        if ((i == 0 || data[i - 1] == '\n') && lc_string_equal((const char *)data + i, 6, "flags:", 6)) {
            size_t j = i + 6;
            while (j < size && (data[j] == ' ' || data[j] == '\t')) j++;
            for (flags = 0; j < size && data[j] >= '0' && data[j] <= '7'; j++)
                flags = flags * 8 + (data[j] - '0');
            break;
        }
    }
    lc_heap_free(data);
    return flags;
}

/* The process that takes the statx from the listener, does what `what`
 * says, lets the statx go on, and exits with a HOOK_* code or 0. */
static _Noreturn void statx_hook(int32_t listener, int32_t what) {
    (void)lc_kernel_prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);
    seccomp_notif n;
    lc_sysret ret;
    do {
        lc_bytes_fill(&n, 0, sizeof n);
        ret = lc_kernel_device_control(listener, SECCOMP_IOCTL_NOTIF_RECV, &n);
    } while (ret == -LC_ERR_INTR);
    if (ret < 0) lc_kernel_exit(HOOK_RECEIVE_FAILED);
    if (n.data.nr != SYS_statx) lc_kernel_exit(HOOK_NOT_STATX);

    int32_t code = 0;
    if (what == AT_STATX_RENAME) {
        if (lc_kernel_renameat2(AT_FDCWD, OTHER, AT_FDCWD, MAPPED, 0) != 0) code = HOOK_RENAME_FAILED;
    } else {
        int64_t flags = fdinfo_flags(n.pid, (int32_t)n.data.args[0]);
        if (flags < 0) code = HOOK_NO_FDINFO;
        else if ((flags & O_CLOEXEC) == 0) code = HOOK_NOT_CLOSE_ON_EXEC;
        else if ((flags & O_ACCMODE) != O_RDONLY) code = HOOK_NOT_READ_ONLY;
    }

    seccomp_notif_resp resp = { .id = n.id, .val = 0, .error = 0, .flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE };
    if (lc_kernel_device_control(listener, SECCOMP_IOCTL_NOTIF_SEND, &resp) < 0) code = HOOK_SEND_FAILED;
    lc_kernel_exit(code);
}

/*
 * Map MAPPED with every statx of this process handed, through a seccomp
 * filter's listener, to a child that does `what` while the call waits in
 * it, then lets the statx go on. Sets *r and *m to what lc_file_map gave,
 * and returns the child's exit code, or -1 when the child did not end
 * within 5 s, as when the call made no statx. Skips the test where no
 * seccomp filter, or no listener, can be had.
 *
 * The filter stays on this process, and once the child has exited, every
 * statx of it fails with ENOSYS: the test must make none after this.
 */
static int32_t map_stopped_at_statx(int32_t what, lc_result *r, lc_file_mapping *m, bool *skipped) {
    static const bpf_insn trap_statx[6] = {
        { BPF_LD_W_ABS, 0, 0, 4 },                        /* arch */
        { BPF_JEQ_K, 0, 2, AUDIT_ARCH_THIS },
        { BPF_LD_W_ABS, 0, 0, 0 },                        /* nr */
        { BPF_JEQ_K, 1, 0, (uint32_t)SYS_statx },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_RET_K, 0, 0, SECCOMP_RET_USER_NOTIF },
    };
    *skipped = true;
    if (!seccomp_works()) return -1;
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return -1;
    bpf_program program = { 6, trap_statx };
    lc_sysret listener = lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER, &program);
    if (listener < 0) return -1;   /* before Linux 5.0 */
    *skipped = false;

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) statx_hook((int32_t)listener, what);
    lc_kernel_close_file((int32_t)listener);
    if (pid < 0) return -1;

    *r = lc_file_map(MAPPED, 0, m);

    int32_t status = 0;
    for (int32_t waited = 0; waited < 5000; waited++) {
        if (lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG) == pid)
            return (status & 0x7f) == 0 ? (status >> 8) & 0xff : -1;
        lc_time_sleep_milliseconds(1);
    }
    (void)lc_kernel_send_signal((int32_t)pid, SIGKILL);
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    return -1;
}

/*
 * A file renamed over the path while the call is between its open and
 * its statx: the map is of the file it opened, whole, with that file's
 * size, as statx is of the fd. A statx of the path would give the new
 * file's size, 20000 bytes, and the map would read past the old file's
 * end. Once the hook has exited, statx fails here, so the path's new
 * contents are read with lc_file_read_all, which makes none.
 */
static void test_map_replaced_between_open_and_statx(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 5000, 'o'));
    TEST_REQUIRE(write_file(OTHER, 20000, 'n'));

    lc_result r = lc_err(LC_ERR_INVAL);
    lc_file_mapping m = { 0 };
    bool skipped;
    int32_t hook = map_stopped_at_statx(AT_STATX_RENAME, &r, &m, &skipped);
    if (skipped) TEST_SKIP("no seccomp filter with a listener here: qemu-user runs no filter of a guest's");
    TEST_ASSERT_EQ(hook, 0);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(r.value, 5000);
    TEST_REQUIRE_EQ(m.size, (size_t)5000);
    TEST_ASSERT(bytes_are(m.data, 0, 5000, 'o'));
    lc_file_unmap(&m);

    uint8_t *now;
    size_t now_size;
    TEST_REQUIRE_OK(lc_file_read_all(MAPPED, &now, &now_size));
    TEST_ASSERT_EQ(now_size, (size_t)20000);
    TEST_ASSERT(bytes_are(now, 0, now_size, 'n'));
    lc_heap_free(now);
}

/* The fd the call holds while it works is open read-only and
 * close-on-exec, so a program that a thread execs meanwhile inherits
 * none: the fdinfo of the fd statx is given, read at that statx. */
static void test_map_fd_is_read_only_and_close_on_exec(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 5000, 'c'));

    lc_result r = lc_err(LC_ERR_INVAL);
    lc_file_mapping m = { 0 };
    bool skipped;
    int32_t hook = map_stopped_at_statx(AT_STATX_READ_FLAGS, &r, &m, &skipped);
    if (skipped) TEST_SKIP("no seccomp filter with a listener here: qemu-user runs no filter of a guest's");
    TEST_ASSERT_EQ(hook, 0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(m.size, (size_t)5000);
    lc_file_unmap(&m);
}

/* ===== Each step failed once, in the faultinject build ===== */

#ifdef LC_FAULTINJECT
static int64_t fail_next(int64_t nr, int32_t error) {
    lc_fault_rule rule = { .nr = nr, .nth = 1, .count = 1, .error = error };
    lc_result r = lc_fault_arm(&rule);
    return r.error ? -1 : r.value;
}

/* The open, statx and mmap failing give their errno, with the map empty
 * and no fd left open; madvise failing gives the map whole, as the advice
 * is not the call's; and a zero-length file makes no mmap at all. */
static void test_map_fault_steps(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 10000, -1));
    int32_t fds = open_fds();

    static const struct { int64_t nr; int32_t error; } steps[] = {
        { SYS_openat, LC_ERR_MFILE }, { SYS_statx, LC_ERR_IO }, { SYS_mmap, LC_ERR_NOMEM },
    };
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        int64_t rule = fail_next(steps[i].nr, steps[i].error);
        TEST_REQUIRE(rule >= 0);
        lc_file_mapping m = { .data = (const uint8_t *)MAPPED, .size = 99 };
        lc_result r = lc_file_map(MAPPED, LC_FILE_MAP_WILLNEED, &m);
        uint64_t hits = lc_fault_hits(rule);
        lc_fault_reset();
        TEST_ASSERT_EQ(hits, (uint64_t)1);
        TEST_ASSERT_EQ(r.error, steps[i].error);
        TEST_ASSERT_NULL(m.data);
        TEST_ASSERT_EQ(m.size, (size_t)0);
        TEST_ASSERT_EQ(open_fds(), fds);
    }

    int64_t rule = fail_next(SYS_madvise, LC_ERR_PERM);
    TEST_REQUIRE(rule >= 0);
    lc_file_mapping m;
    lc_result r = lc_file_map(MAPPED, LC_FILE_MAP_WILLNEED, &m);
    uint64_t hits = lc_fault_hits(rule);
    lc_fault_reset();
    TEST_ASSERT_EQ(hits, (uint64_t)1);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT_EQ(m.size, (size_t)10000);
    TEST_ASSERT(bytes_are(m.data, 0, 10000, -1));
    TEST_ASSERT_EQ(open_fds(), fds);
    lc_file_unmap(&m);

    /* Without LC_FILE_MAP_WILLNEED, no madvise. */
    rule = fail_next(SYS_madvise, LC_ERR_PERM);
    TEST_REQUIRE(rule >= 0);
    r = lc_file_map(MAPPED, 0, &m);
    hits = lc_fault_hits(rule);
    lc_fault_reset();
    TEST_ASSERT_EQ(hits, (uint64_t)0);
    TEST_ASSERT_OK(r);
    lc_file_unmap(&m);

    /* A zero-length file: every mmap would fail, and none is made. */
    TEST_REQUIRE(write_file(MAPPED, 0, -1));
    lc_fault_rule every = { .nr = SYS_mmap, .nth = 1, .count = 0, .error = LC_ERR_NOMEM };
    lc_result armed = lc_fault_arm(&every);
    TEST_REQUIRE_OK(armed);
    r = lc_file_map(MAPPED, LC_FILE_MAP_POPULATE, &m);
    hits = lc_fault_hits(armed.value);
    lc_fault_reset();
    TEST_ASSERT_EQ(hits, (uint64_t)0);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_NULL(m.data);
    TEST_ASSERT_EQ(open_fds(), fds);
}

/* A close that fails changes nothing: the map is made, and whole. The
 * rule fails the close without making it, so its fd stays open here, as
 * Linux's own close never leaves one. */
static void test_map_close_failing_keeps_the_map(void) {
    TEST_REQUIRE(make_base());
    TEST_REQUIRE(write_file(MAPPED, 10000, -1));
    int64_t rule = fail_next(SYS_close, LC_ERR_IO);
    TEST_REQUIRE(rule >= 0);
    lc_file_mapping m;
    lc_result r = lc_file_map(MAPPED, 0, &m);
    uint64_t hits = lc_fault_hits(rule);
    lc_fault_reset();
    TEST_ASSERT_EQ(hits, (uint64_t)1);
    TEST_REQUIRE_OK(r);
    TEST_ASSERT(bytes_are(m.data, 0, 10000, -1));
    lc_file_unmap(&m);
}
#endif

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    remove_base();

    /* What a map holds */
    TEST_RUN(test_map_holds_the_whole_file);
    TEST_RUN(test_map_empty_file);
    TEST_RUN(test_map_missing_file);
    TEST_RUN(test_map_follows_a_symlink);
    TEST_RUN(test_map_is_read_only);

    /* Sizes */
    TEST_RUN(test_map_sparse_file_over_4gib);
    TEST_RUN(test_map_larger_than_address_space);

    /* What is not a regular file */
    TEST_RUN(test_map_refuses_what_is_not_regular);
    TEST_RUN(test_map_proc_file_maps_empty);
    TEST_RUN(test_map_sysfs_attribute_gives_nodev);

    /* Flags and arguments */
    TEST_RUN(test_map_refuses_bad_arguments);
    TEST_RUN(test_map_willneed);
    TEST_RUN(test_map_populate_maps_every_page);

    /* The file under a live map */
    TEST_RUN(test_map_keeps_a_file_replaced_after);
    TEST_RUN(test_map_shows_a_write_in_place);
    TEST_RUN(test_map_truncated_file_faults_past_its_end);

    /* The call stopped at its statx */
    TEST_RUN(test_map_replaced_between_open_and_statx);
    TEST_RUN(test_map_fd_is_read_only_and_close_on_exec);

#ifdef LC_FAULTINJECT
    TEST_RUN(test_map_fault_steps);
    TEST_RUN(test_map_close_failing_keeps_the_map);
#endif

    remove_base();
    return test_main();
}
