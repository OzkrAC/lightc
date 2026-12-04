/*
 * test_userns.c — lc_userns_set_maps of <lightc/userns.h>: the checks it
 * makes before any write, the order of its writes and what it reports
 * when one fails, children it maps in new user namespaces, and the
 * rootless fixture of tests/sandbox.h, which maps its children with it,
 * running a static lightc program as pid 1 of a tmpfs root.
 *
 * The tests of the checks need no user namespace. They aim the call at the
 * suite's own process, pid 0, whose maps the kernel never lets anyone
 * write: maps that pass lightc's checks get the kernel's EPERM, and maps
 * that do not get LC_ERR_INVAL, with nothing written. The other tests make
 * children in new user namespaces, which need no privilege. Where none can
 * be made, as under qemu-user, whose clone refuses the namespace flags, or
 * where AppArmor gives them no capabilities, those tests print SKIP: with
 * the reason that tests/sandbox.h's sandbox_unavailable gives.
 *
 * Run as root, the suite checks what root may do where it differs: map
 * any id, and write a gid map without "deny".
 */

#include "test.h"
#include "sandbox.h"
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/memory.h>
#include <lightc/syscall.h>
#include <lightc/userns.h>

#define SCRATCH         "build/test_userns_scratch"
#define INIT_ARGUMENT   "--as-init"
#define MARKER_TEXT     "the tmpfs root"

#define ALL_WRITTEN (LC_USERNS_WROTE_SETGROUPS | LC_USERNS_WROTE_GID_MAP | LC_USERNS_WROTE_UID_MAP)

/* --- Helpers --- */

/* The caller's effective ids, which the one-id maps give uid 0 and gid 0. */
static uint32_t caller_uid, caller_gid;

/* Skips the test where user namespaces cannot be made, and notes the
 * caller's ids. */
#define REQUIRE_NAMESPACES()                                                \
    do {                                                                    \
        const char *why_ = sandbox_unavailable();                           \
        if (why_ != NULL) TEST_SKIP(why_);                                  \
        TEST_REQUIRE(sandbox_caller_ids(&caller_uid, &caller_gid));         \
    } while (0)

/* lc_userns_set_maps aimed at the suite's own process, which no map can be
 * written for: lightc's checks refuse the maps with LC_ERR_INVAL, or pass
 * them to the kernel, which refuses them with EPERM. Either way nothing is
 * written. */
#define CHECKS_REFUSE(uids, uid_count, gids, gid_count)                     \
    do {                                                                    \
        lc_result r_ = lc_userns_set_maps(0, uids, uid_count, gids, gid_count, 0); \
        TEST_ASSERT_EQ(r_.error, LC_ERR_INVAL);                             \
        TEST_ASSERT_EQ(r_.value, 0);                                        \
    } while (0)
#define CHECKS_PASS(uids, uid_count, gids, gid_count)                       \
    do {                                                                    \
        lc_result r_ = lc_userns_set_maps(0, uids, uid_count, gids, gid_count, 0); \
        TEST_ASSERT_EQ(r_.error, LC_ERR_PERM);                              \
        TEST_ASSERT_EQ(r_.value, 0);                                        \
    } while (0)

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

/* Whether path can be opened, so is there. */
static bool exists(const char *path) {
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;
    lc_kernel_close_file((int32_t)fd);
    return true;
}

/* "/proc/PID/NAME" into path. */
static const char *proc_file(char *path, size_t size, int32_t pid, const char *name) {
    lc_format f = lc_format_start(path, size);
    lc_format_add_text(&f, "/proc/");
    lc_format_add_signed(&f, pid);
    lc_format_add_char(&f, '/');
    lc_format_add_text(&f, name);
    lc_format_finish(&f);
    return path;
}

/* The numbers of an id map file, such as /proc/self/uid_map, three per
 * line, as the reader's namespace sees them. How many, or -1 if the file
 * cannot be read. */
static int32_t map_numbers(const char *path, uint32_t *numbers, int32_t max) {
    char buf[512];
    lc_sysret n = read_text(path, buf, sizeof buf);
    if (n < 0) return -1;
    int32_t count = 0;
    for (lc_sysret i = 0; i < n && count < max; ) {
        if (buf[i] < '0' || buf[i] > '9') {
            i++;
            continue;
        }
        uint64_t value = 0;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') value = value * 10 + (uint64_t)(buf[i++] - '0');
        numbers[count++] = (uint32_t)value;
    }
    return count;
}

/* Whether the map file holds the one line inside, outside, count. */
static bool map_is(const char *path, uint32_t inside, uint32_t outside, uint32_t count) {
    uint32_t numbers[6];
    return map_numbers(path, numbers, 6) == 3 && numbers[0] == inside && numbers[1] == outside &&
           numbers[2] == count;
}

/* Whether the map file holds no line: the map is not written. */
static bool map_empty(const char *path) {
    uint32_t numbers[3];
    return map_numbers(path, numbers, 3) == 0;
}

/* The lowest fd not open, which a call that leaks none leaves as it was. */
static int32_t lowest_free_fd(void) {
    lc_sysret fd = lc_kernel_open_file("/proc/self/status", O_RDONLY | O_CLOEXEC, 0);
    if (fd >= 0) lc_kernel_close_file((int32_t)fd);
    return (int32_t)fd;
}

/* --- Children in new user namespaces ---
 *
 * ns_child_make clones a child with CLONE_NEWUSER, which waits for the
 * test to map it. ns_child_finish then starts it, or lets it go without
 * starting it, and returns its wait status. A started child runs its body,
 * whose checks print FAIL lines as a test's do, and exits 1 if one failed,
 * otherwise 0; one let go exits CHILD_NOT_STARTED. If the test's process
 * dies first, the child's read sees the pipe closed and it exits too.
 */

#define CHILD_NOT_STARTED 78

typedef struct {
    int32_t pid;
    int32_t go;     /* the pipe's write end, which starts the child */
} ns_child;

/* The child's copies, set before the clone. */
static void  (*child_body)(void);
static int32_t child_pipe[2];
static uint8_t child_stack[64 * 1024];   /* the child runs on its own copy */

static int ns_child_main(void *unused) {
    (void)unused;
    lc_kernel_close_file(child_pipe[1]);
    char go = 0;
    if (lc_kernel_read_retry(child_pipe[0], &go, 1) != 1) return CHILD_NOT_STARTED;
    _test_current_failed = 0;
    child_body();
    return _test_current_failed > 0 ? 1 : 0;
}

static bool ns_child_make(ns_child *c, void (*body)(void)) {
    if (lc_kernel_create_pipe(child_pipe, O_CLOEXEC) < 0) return false;
    child_body = body;
    lc_sysret pid = lc_kernel_clone(CLONE_NEWUSER | SIGCHLD, child_stack + sizeof child_stack,
                                    ns_child_main, NULL);
    lc_kernel_close_file(child_pipe[0]);
    if (pid < 0) {
        lc_kernel_close_file(child_pipe[1]);
        return false;
    }
    c->pid = (int32_t)pid;
    c->go = child_pipe[1];
    return true;
}

static int32_t ns_child_finish(ns_child *c, bool start) {
    if (start) (void)lc_kernel_write_all(c->go, "g", 1);
    lc_kernel_close_file(c->go);
    int32_t status = -1;
    while (lc_kernel_wait_for_child(c->pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

/* The child's files, as the test sees them from outside. */
static const char *child_file(const ns_child *c, const char *name) {
    static char path[64];
    return proc_file(path, sizeof path, c->pid, name);
}

/* What a child mapped with the caller's ids as 0 sees. */
static void sees_uid_0_body(void) {
    uint32_t ids[4];
    TEST_ASSERT_EQ(lc_kernel_getuid(), 0u);
    TEST_ASSERT(sandbox_status_ids("Uid:", ids) && ids[0] == 0 && ids[1] == 0 && ids[2] == 0);
    TEST_ASSERT(sandbox_status_ids("Gid:", ids) && ids[0] == 0 && ids[1] == 0 && ids[2] == 0);
}

/* ===== Children mapped by lc_userns_set_maps ===== */

/* A CLONE_NEWUSER child that the test maps, its uid and gid 0 the
 * caller's, sees uid 0 and gid 0, its maps as written, and setgroups
 * denied: setgroups fails with EPERM. value has a bit for each file. */
static void child_body_mapped(void) {
    sees_uid_0_body();
    TEST_ASSERT(map_is("/proc/self/uid_map", 0, caller_uid, 1));
    TEST_ASSERT(map_is("/proc/self/gid_map", 0, caller_gid, 1));
    TEST_ASSERT(holds("/proc/self/setgroups", "deny\n"));
    TEST_ASSERT_EQ(lc_kernel_setgroups(0, NULL), -LC_ERR_PERM);
}

static void test_userns_child_sees_uid_0(void) {
    REQUIRE_NAMESPACES();
    ns_child c;
    TEST_REQUIRE(ns_child_make(&c, child_body_mapped));
    lc_id_range uids[1] = { { 0, caller_uid, 1 } }, gids[1] = { { 0, caller_gid, 1 } };
    lc_result r = lc_userns_set_maps(c.pid, uids, 1, gids, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, ALL_WRITTEN);
    TEST_ASSERT_EQ(ns_child_finish(&c, r.error == LC_OK), 0);
}

/* pid 0 is the caller: after unshare(CLONE_NEWUSER) a process maps its
 * own namespace, through /proc/self. The test's process is single-threaded,
 * as unshare needs. */
static void test_userns_maps_itself_with_pid_0(void) {
    REQUIRE_NAMESPACES();
    TEST_REQUIRE_EQ(lc_kernel_unshare(CLONE_NEWUSER), 0);
    TEST_ASSERT(map_empty("/proc/self/uid_map"));
    lc_id_range uids[1] = { { 0, caller_uid, 1 } }, gids[1] = { { 0, caller_gid, 1 } };
    lc_result r = lc_userns_set_maps(0, uids, 1, gids, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, ALL_WRITTEN);
    child_body_mapped();
}

/* "deny" is a flag, not a default: without it setgroups stays allowed.
 * Then an unprivileged caller's gid map is refused with EPERM, and as the
 * gid map goes before the uid map nothing is written, so the same call
 * with the flag maps the child in full. Root may write a gid map without
 * "deny", so there the first call maps it. */
static void child_body_uid_only(void) {
    TEST_ASSERT_EQ(lc_kernel_getuid(), 0u);
    TEST_ASSERT(holds("/proc/self/setgroups", "allow\n"));
    TEST_ASSERT(map_empty("/proc/self/gid_map"));
}

static void test_userns_deny_is_a_flag(void) {
    REQUIRE_NAMESPACES();
    lc_id_range uids[1] = { { 0, caller_uid, 1 } }, gids[1] = { { 0, caller_gid, 1 } };

    ns_child c;
    TEST_REQUIRE(ns_child_make(&c, child_body_uid_only));
    lc_result r = lc_userns_set_maps(c.pid, uids, 1, NULL, 0, 0);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, LC_USERNS_WROTE_UID_MAP);
    TEST_ASSERT_EQ(ns_child_finish(&c, r.error == LC_OK), 0);

    TEST_REQUIRE(ns_child_make(&c, sees_uid_0_body));
    r = lc_userns_set_maps(c.pid, uids, 1, gids, 1, 0);
    if (caller_uid == 0) {
        TEST_ASSERT_EQ(r.error, LC_OK);
        TEST_ASSERT_EQ(r.value, LC_USERNS_WROTE_GID_MAP | LC_USERNS_WROTE_UID_MAP);
        TEST_ASSERT(holds(child_file(&c, "setgroups"), "allow\n"));
    } else {
        TEST_ASSERT_EQ(r.error, LC_ERR_PERM);
        TEST_ASSERT_EQ(r.value, 0);
        TEST_ASSERT(map_empty(child_file(&c, "uid_map")));
        TEST_ASSERT(map_empty(child_file(&c, "gid_map")));
        r = lc_userns_set_maps(c.pid, uids, 1, gids, 1, LC_USERNS_DENY_SETGROUPS);
        TEST_ASSERT_EQ(r.error, LC_OK);
        TEST_ASSERT_EQ(r.value, ALL_WRITTEN);
        TEST_ASSERT(holds(child_file(&c, "setgroups"), "deny\n"));
    }
    TEST_ASSERT_EQ(ns_child_finish(&c, r.error == LC_OK), 0);
}

/* A write the kernel refuses after others went through: value says what
 * was written, which the target keeps. Here the uid map was written
 * before, so the second call writes "deny" and the gid map, then fails
 * with EPERM at the uid map, and a third with the uid map alone writes
 * nothing. The child then has both maps, and setgroups denied. No call
 * leaves an fd open. */
static void test_userns_partial_failure_says_what_was_written(void) {
    REQUIRE_NAMESPACES();
    lc_id_range uids[1] = { { 0, caller_uid, 1 } }, gids[1] = { { 0, caller_gid, 1 } };
    ns_child c;
    TEST_REQUIRE(ns_child_make(&c, child_body_mapped));
    int32_t free_fd = lowest_free_fd();

    lc_result r = lc_userns_set_maps(c.pid, uids, 1, NULL, 0, 0);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, LC_USERNS_WROTE_UID_MAP);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);

    r = lc_userns_set_maps(c.pid, uids, 1, gids, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_ERR_PERM);
    TEST_ASSERT_EQ(r.value, LC_USERNS_WROTE_SETGROUPS | LC_USERNS_WROTE_GID_MAP);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);
    TEST_ASSERT(map_is(child_file(&c, "gid_map"), 0, caller_gid, 1));
    TEST_ASSERT(holds(child_file(&c, "setgroups"), "deny\n"));

    r = lc_userns_set_maps(c.pid, uids, 1, NULL, 0, 0);
    TEST_ASSERT_EQ(r.error, LC_ERR_PERM);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);
    TEST_ASSERT_EQ(ns_child_finish(&c, true), 0);
}

/* Maps that the checks refuse leave the target as it was: no map, and
 * setgroups allowed although the call asked for "deny". The right maps
 * then go through. */
static void test_userns_refused_maps_write_nothing(void) {
    REQUIRE_NAMESPACES();
    ns_child c;
    TEST_REQUIRE(ns_child_make(&c, child_body_mapped));
    lc_id_range uids[1] = { { 0, caller_uid, 1 } }, gids[1] = { { 0, caller_gid, 1 } };
    lc_id_range overlap_inside[2] = { { 0, caller_uid, 1 }, { 0, caller_uid + 1, 1 } };
    lc_id_range overlap_outside[2] = { { 0, caller_gid, 1 }, { 1, caller_gid, 1 } };

    lc_result r = lc_userns_set_maps(c.pid, overlap_inside, 2, gids, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(r.value, 0);
    r = lc_userns_set_maps(c.pid, uids, 1, overlap_outside, 2, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT(map_empty(child_file(&c, "uid_map")));
    TEST_ASSERT(map_empty(child_file(&c, "gid_map")));
    TEST_ASSERT(holds(child_file(&c, "setgroups"), "allow\n"));

    r = lc_userns_set_maps(c.pid, uids, 1, gids, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(ns_child_finish(&c, r.error == LC_OK), 0);
}

/* ===== The checks, against the kernel =====
 *
 * Each map below, written raw to a new child's uid_map in one write, gets
 * EINVAL from the kernel exactly when lc_userns_set_maps refuses it with
 * LC_ERR_INVAL. A map the kernel parses it then refuses with EPERM, as the
 * caller may map no such ids, or takes, from root. The text of 4096 bytes
 * is the one difference, on a kernel whose pages are larger than 4 KiB,
 * which takes it: lightc holds every map to the smallest page.
 */

#define AGREE_LINES (LC_USERNS_MAP_MAX_LINES + 1)

static lc_id_range agree_ranges[AGREE_LINES];
static char        agree_text[8192];

/* The kernel's text of a map. Its length. */
static size_t agree_format(const lc_id_range *ranges, size_t count) {
    lc_format f = lc_format_start(agree_text, sizeof agree_text);
    for (size_t i = 0; i < count; i++) {
        lc_format_add_unsigned(&f, ranges[i].inside);
        lc_format_add_char(&f, ' ');
        lc_format_add_unsigned(&f, ranges[i].outside);
        lc_format_add_char(&f, ' ');
        lc_format_add_unsigned(&f, ranges[i].count);
        lc_format_add_char(&f, '\n');
    }
    lc_format_finish(&f);
    return lc_format_length(&f);
}

/* Lines 1000000000 + i, 2000000000 + i, 1: 24 bytes each, which no two
 * share an id of; then a last of `last` bytes, 15 or 16. */
static size_t wide_lines(size_t lines, size_t last) {
    for (size_t i = 0; i < lines; i++)
        agree_ranges[i] = (lc_id_range){ 1000000000u + (uint32_t)i, 2000000000u + (uint32_t)i, 1 };
    agree_ranges[lines] = (lc_id_range){ last == 15 ? 5u : 55u, 3000000000u, 1 };
    return lines + 1;
}

static void nothing_body(void) {}

static void test_userns_checks_agree_with_the_kernel(void) {
    REQUIRE_NAMESPACES();
    static const struct {
        const char *what;
        lc_id_range ranges[3];
        size_t      count;
    } cases[] = {
        { "one line", { { 0, 100000, 10 } }, 1 },
        { "adjacent lines", { { 0, 100000, 10 }, { 10, 100010, 10 } }, 2 },
        { "lines that cross", { { 0, 100010, 10 }, { 10, 100000, 10 } }, 2 },
        { "an inside id twice", { { 0, 100000, 10 }, { 9, 100100, 10 } }, 2 },
        { "an outside id twice", { { 0, 100000, 10 }, { 100, 100009, 10 } }, 2 },
        { "the first and the third overlap", { { 0, 100000, 10 }, { 20, 100020, 10 }, { 5, 100100, 1 } }, 3 },
        { "count 0", { { 0, 100000, 0 } }, 1 },
        { "inside 4294967295", { { 4294967295u, 100000, 1 } }, 1 },
        { "outside 4294967295", { { 0, 4294967295u, 1 } }, 1 },
        { "inside ends at 4294967294", { { 4294967200u, 100000, 95 } }, 1 },
        { "inside reaches 4294967295", { { 4294967200u, 100000, 96 } }, 1 },
        { "outside ends at 4294967294", { { 0, 4294967200u, 95 } }, 1 },
        { "outside reaches 4294967295", { { 0, 4294967200u, 96 } }, 1 },
        { "count wraps", { { 10, 100000, 4294967295u } }, 1 },
        { "every id", { { 0, 0, 4294967295u } }, 1 },
    };
    size_t page = lc_runtime_page_size();
    size_t total = sizeof cases / sizeof cases[0] + 4;
    for (size_t k = 0; k < total; k++) {
        const char *what;
        const lc_id_range *ranges = agree_ranges;
        size_t count;
        bool kernel_takes_4096 = false;
        if (k < sizeof cases / sizeof cases[0]) {
            what = cases[k].what;
            ranges = cases[k].ranges;
            count = cases[k].count;
        } else if (k == total - 4 || k == total - 3) {
            count = k == total - 4 ? LC_USERNS_MAP_MAX_LINES : LC_USERNS_MAP_MAX_LINES + 1;
            what = count == LC_USERNS_MAP_MAX_LINES ? "340 lines" : "341 lines";
            for (size_t i = 0; i < count; i++) agree_ranges[i] = (lc_id_range){ (uint32_t)i, (uint32_t)i, 1 };
        } else {
            bool longer = k == total - 1;
            count = wide_lines(170, longer ? 16 : 15);
            what = longer ? "a text of 4096 bytes" : "a text of 4095 bytes";
            kernel_takes_4096 = longer && page > 4096;
        }
        size_t length = agree_format(ranges, count);
        ns_child c;
        TEST_REQUIRE(ns_child_make(&c, nothing_body));
        lc_sysret fd = lc_kernel_open_file(child_file(&c, "uid_map"), O_WRONLY | O_CLOEXEC, 0);
        lc_sysret kernel = fd < 0 ? fd : lc_kernel_write_bytes((int32_t)fd, agree_text, length);
        if (fd >= 0) lc_kernel_close_file((int32_t)fd);
        TEST_ASSERT_EQ(ns_child_finish(&c, false), CHILD_NOT_STARTED << 8);
        lc_result lightc = lc_userns_set_maps(0, ranges, count, NULL, 0, 0);

        bool kernel_refuses = kernel == -LC_ERR_INVAL, lightc_refuses = lightc.error == LC_ERR_INVAL;
        bool agree = kernel_takes_4096 ? !kernel_refuses && lightc_refuses : kernel_refuses == lightc_refuses;
        if (!agree || (!kernel_refuses && kernel != -LC_ERR_PERM && kernel != (lc_sysret)length) ||
            (!lightc_refuses && lightc.error != LC_ERR_PERM)) {
            _test_fail_start(__FILE__, __LINE__, what);
            _test_print_text(": the kernel gave ");
            lc_print_signed(TEST_FD, kernel);
            _test_print_text(", lc_userns_set_maps ");
            _test_print_text(lc_error_name(lightc.error));
            lc_print_newline(TEST_FD);
        }
    }
}

/* ===== The checks, each before any write =====
 *
 * These aim lc_userns_set_maps at the suite's own process, with CHECKS_PASS
 * and CHECKS_REFUSE above, so they run where no user namespace can be
 * made.
 */

/* Two lines of one map that share an id inside, or one outside, wherever
 * they are in the map; adjacent lines share none. */
static void test_userns_overlapping_ranges(void) {
    lc_id_range inside[2] = { { 0, 100000, 10 }, { 9, 100100, 10 } };
    lc_id_range outside[2] = { { 0, 100000, 10 }, { 100, 100009, 10 } };
    lc_id_range contained[2] = { { 0, 100000, 100 }, { 50, 200000, 1 } };
    lc_id_range far_apart[4] = { { 0, 100000, 10 }, { 20, 100020, 10 }, { 40, 100040, 10 }, { 45, 200000, 1 } };
    lc_id_range same_line[2] = { { 7, 100007, 1 }, { 7, 100007, 1 } };
    lc_id_range adjacent[2] = { { 0, 100000, 10 }, { 10, 100010, 10 } };
    lc_id_range crossed[2] = { { 0, 100010, 10 }, { 10, 100000, 10 } };
    lc_id_range one[1] = { { 0, 100000, 1 } };

    CHECKS_REFUSE(inside, 2, NULL, 0);
    CHECKS_REFUSE(outside, 2, NULL, 0);
    CHECKS_REFUSE(contained, 2, NULL, 0);
    CHECKS_REFUSE(far_apart, 4, NULL, 0);
    CHECKS_REFUSE(same_line, 2, NULL, 0);
    CHECKS_REFUSE(NULL, 0, inside, 2);
    CHECKS_REFUSE(NULL, 0, outside, 2);
    CHECKS_REFUSE(one, 1, contained, 2);
    CHECKS_REFUSE(contained, 2, one, 1);

    CHECKS_PASS(adjacent, 2, NULL, 0);
    CHECKS_PASS(crossed, 2, NULL, 0);
    CHECKS_PASS(NULL, 0, adjacent, 2);
    /* The uid map and the gid map are two maps: one may hold the other's ids. */
    CHECKS_PASS(one, 1, one, 1);
}

/* A line of count 0, a map of count 0 or a NULL map with a count, and a
 * call with neither map. One map alone, given as NULL and 0 for the other,
 * is a call. */
static void test_userns_empty_maps_and_zero_counts(void) {
    lc_id_range zero[1] = { { 0, 100000, 0 } };
    lc_id_range zero_second[2] = { { 0, 100000, 1 }, { 1, 100001, 0 } };
    lc_id_range one[1] = { { 0, 100000, 1 } };

    CHECKS_REFUSE(zero, 1, NULL, 0);
    CHECKS_REFUSE(zero_second, 2, NULL, 0);
    CHECKS_REFUSE(one, 1, zero, 1);
    CHECKS_REFUSE(one, 0, one, 1);
    CHECKS_REFUSE(one, 1, one, 0);
    CHECKS_REFUSE(NULL, 1, one, 1);
    CHECKS_REFUSE(one, 1, NULL, 1);
    CHECKS_REFUSE(NULL, 0, NULL, 0);
    lc_result r = lc_userns_set_maps(0, NULL, 0, NULL, 0, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);

    CHECKS_PASS(one, 1, NULL, 0);
    CHECKS_PASS(NULL, 0, one, 1);
}

/* A line whose last id would be 4294967295, (uint32_t)-1, or past it,
 * inside or outside; one that ends at 4294967294 passes. */
static void test_userns_wrapping_ranges(void) {
    lc_id_range refused[][1] = {
        { { 4294967295u, 100000, 1 } }, { { 0, 4294967295u, 1 } },
        { { 4294967200u, 100000, 96 } }, { { 0, 4294967200u, 96 } },
        { { 1, 100000, 4294967295u } }, { { 10, 0, 4294967295u } },
        { { 4294967295u, 4294967295u, 4294967295u } },
    };
    lc_id_range passed[][1] = {
        { { 4294967200u, 100000, 95 } }, { { 0, 4294967200u, 95 } },
        { { 0, 0, 4294967295u } }, { { 4294967294u, 4294967294u, 1 } },
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        CHECKS_REFUSE(refused[i], 1, NULL, 0);
        CHECKS_REFUSE(NULL, 0, refused[i], 1);
    }
    for (size_t i = 0; i < sizeof passed / sizeof passed[0]; i++) {
        CHECKS_PASS(passed[i], 1, NULL, 0);
        CHECKS_PASS(NULL, 0, passed[i], 1);
    }
}

/* At most LC_USERNS_MAP_MAX_LINES lines, 340, in each map, of a text well
 * under 4 KiB. */
static void test_userns_line_limit(void) {
    static lc_id_range lines[LC_USERNS_MAP_MAX_LINES + 1];
    for (uint32_t i = 0; i <= LC_USERNS_MAP_MAX_LINES; i++) lines[i] = (lc_id_range){ i, i, 1 };
    TEST_ASSERT(agree_format(lines, LC_USERNS_MAP_MAX_LINES + 1) < 4096);
    CHECKS_PASS(lines, LC_USERNS_MAP_MAX_LINES, NULL, 0);
    CHECKS_PASS(NULL, 0, lines, LC_USERNS_MAP_MAX_LINES);
    CHECKS_PASS(lines, LC_USERNS_MAP_MAX_LINES, lines, LC_USERNS_MAP_MAX_LINES);
    CHECKS_REFUSE(lines, LC_USERNS_MAP_MAX_LINES + 1, NULL, 0);
    CHECKS_REFUSE(NULL, 0, lines, LC_USERNS_MAP_MAX_LINES + 1);
    CHECKS_REFUSE(lines, 1, lines, LC_USERNS_MAP_MAX_LINES + 1);
}

/* At most LC_USERNS_MAP_MAX_BYTES bytes of text in each map, 4095, of far
 * fewer lines than 340: 170 lines of 24 bytes, then one of 15 or 16. */
static void test_userns_text_limit(void) {
    size_t count = wide_lines(170, 15);
    TEST_ASSERT_EQ(agree_format(agree_ranges, count), (size_t)LC_USERNS_MAP_MAX_BYTES);
    CHECKS_PASS(agree_ranges, count, NULL, 0);
    CHECKS_PASS(NULL, 0, agree_ranges, count);
    count = wide_lines(170, 16);
    TEST_ASSERT_EQ(agree_format(agree_ranges, count), (size_t)LC_USERNS_MAP_MAX_BYTES + 1);
    CHECKS_REFUSE(agree_ranges, count, NULL, 0);
    CHECKS_REFUSE(NULL, 0, agree_ranges, count);
}

/* A flag lightc does not know and a pid below 0 are LC_ERR_INVAL; a pid
 * with no process gives open's LC_ERR_NOENT, with nothing written. */
static void test_userns_flags_and_pid(void) {
    lc_id_range one[1] = { { 0, 100000, 1 } };
    static const int32_t bad_flags[] = { 0x2, 0x4, 0x100, (int32_t)0x80000000u, -1 };
    for (size_t i = 0; i < sizeof bad_flags / sizeof bad_flags[0]; i++) {
        lc_result r = lc_userns_set_maps(0, one, 1, one, 1, bad_flags[i]);
        TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
        TEST_ASSERT_EQ(r.value, 0);
    }
    TEST_ASSERT_EQ(lc_userns_set_maps(-1, one, 1, NULL, 0, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_userns_set_maps(INT32_MIN, one, 1, NULL, 0, 0).error, LC_ERR_INVAL);

    /* Above the kernel's highest pid_max, 4194304, so no process has it. */
    int32_t free_fd = lowest_free_fd();
    lc_result r = lc_userns_set_maps(INT32_MAX, one, 1, one, 1, LC_USERNS_DENY_SETGROUPS);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOENT);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);
}

/* ===== The rootless fixture =====
 *
 * tests/sandbox.h maps its child with lc_userns_set_maps. Its body mounts
 * a tmpfs, copies this suite's own static program into it as /init,
 * mounts a proc of its pid namespace on /proc there, pivots into it,
 * takes the old root away, and execs /init, which runs as_init below as
 * pid 1: uid 0 and gid 0 of the one-id maps, setgroups denied, and only
 * the tmpfs and its proc in its root. Its exit status is the body's.
 */

static int as_init(void) {
    _test_current_failed = 0;
    TEST_ASSERT_EQ(lc_kernel_get_process_id(), 1);
    TEST_ASSERT(exists("/proc/1/status"));
    TEST_ASSERT(!exists("/proc/2/status"));
    sees_uid_0_body();
    uint32_t map[6];
    TEST_ASSERT_EQ(map_numbers("/proc/self/uid_map", map, 6), 3);
    TEST_ASSERT(map[0] == 0 && map[2] == 1);
    TEST_ASSERT_EQ(map_numbers("/proc/self/gid_map", map, 6), 3);
    TEST_ASSERT(map[0] == 0 && map[2] == 1);
    TEST_ASSERT(holds("/proc/self/setgroups", "deny\n"));
    TEST_ASSERT_EQ(lc_kernel_setgroups(0, NULL), -LC_ERR_PERM);
    TEST_ASSERT(holds("/marker", MARKER_TEXT));
    TEST_ASSERT(exists("/init"));
    TEST_ASSERT(!exists("/old"));
    TEST_ASSERT(!exists("/build"));
    return _test_current_failed > 0 ? 1 : 0;
}

static void init_body(void *arg) {
    (void)arg;
    uint8_t *image = NULL;
    size_t size = 0;
    TEST_REQUIRE_OK(lc_file_read_all("/proc/self/exe", &image, &size));
    TEST_REQUIRE_EQ(lc_kernel_mount("tmpfs", SCRATCH, "tmpfs", 0, "mode=0755"), 0);
    TEST_REQUIRE_EQ(lc_kernel_chdir(SCRATCH), 0);
    TEST_REQUIRE_OK(lc_file_write_all_flags("init", image, size, 0755, 0));
    lc_heap_free(image);
    TEST_REQUIRE_OK(lc_file_write_all("marker", MARKER_TEXT, sizeof MARKER_TEXT - 1));
    /* While the old root's /proc is in the namespace, which the kernel
     * needs to see before it lets a user namespace mount a proc. */
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "proc", 0755), 0);
    TEST_REQUIRE_EQ(lc_kernel_mount("proc", "proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL), 0);
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "old", 0755), 0);
    TEST_REQUIRE_EQ(lc_kernel_pivot_root(".", "old"), 0);
    TEST_REQUIRE_EQ(lc_kernel_chdir("/"), 0);
    TEST_REQUIRE_EQ(lc_kernel_umount("/old", MNT_DETACH), 0);
    TEST_REQUIRE_EQ(lc_kernel_unlinkat(AT_FDCWD, "/old", AT_REMOVEDIR), 0);
    char *argv[] = { "/init", INIT_ARGUMENT, NULL };
    char *envp[] = { NULL };
    lc_sysret ret = lc_kernel_execute("/init", argv, envp);
    TEST_ASSERT_EQ(ret, 0);     /* only reached when the exec failed */
}

static void test_userns_fixture_runs_init_in_tmpfs_root(void) {
    SANDBOX_RUN(init_body, NULL, SANDBOX_DENY_SETGROUPS);
}

/* ===== Fault injection ===== */

#ifdef LC_FAULTINJECT
#include <lightc/fault.h>

/* Every file is opened before any is written: an open that fails, here
 * the second of two, gives its error, with no write made and no fd left
 * open. */
static void test_userns_opens_every_file_before_writing(void) {
    lc_id_range one[1] = { { 0, 100000, 1 } };
    int32_t free_fd = lowest_free_fd();
    lc_fault_reset();
    lc_fault_rule open_rule = { .nr = SYS_openat, .nth = 2, .count = 1, .error = LC_ERR_MFILE };
    lc_fault_rule write_rule = { .nr = SYS_write, .nth = 1, .count = 0, .error = LC_ERR_IO };
    lc_result open_id = lc_fault_arm(&open_rule), write_id = lc_fault_arm(&write_rule);
    lc_result r = lc_userns_set_maps(0, one, 1, one, 1, 0);
    uint64_t opens = lc_fault_hits(open_id.value), writes = lc_fault_hits(write_id.value);
    lc_fault_reset();
    TEST_REQUIRE(open_id.error == 0 && write_id.error == 0);
    TEST_ASSERT_EQ(r.error, LC_ERR_MFILE);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_EQ(opens, 1u);
    TEST_ASSERT_EQ(writes, 0u);
    TEST_ASSERT_EQ(lowest_free_fd(), free_fd);
}
#endif

int main(int argc, char **argv, char **envp) {
    (void)envp;
    if (argc == 2 && lc_string_equal(argv[1], lc_string_length(argv[1]), INIT_ARGUMENT,
                                     sizeof INIT_ARGUMENT - 1))
        return as_init();

    test_init(argc, argv);
    lc_sysret made = lc_kernel_mkdirat(AT_FDCWD, SCRATCH, 0755);
    if (made != 0 && made != -LC_ERR_EXIST) {
        _test_print_text("cannot make " SCRATCH "\n");
        return 1;
    }

    TEST_RUN(test_userns_child_sees_uid_0);
    TEST_RUN(test_userns_maps_itself_with_pid_0);
    TEST_RUN(test_userns_deny_is_a_flag);
    TEST_RUN(test_userns_partial_failure_says_what_was_written);
    TEST_RUN(test_userns_refused_maps_write_nothing);
    TEST_RUN(test_userns_checks_agree_with_the_kernel);
    TEST_RUN(test_userns_overlapping_ranges);
    TEST_RUN(test_userns_empty_maps_and_zero_counts);
    TEST_RUN(test_userns_wrapping_ranges);
    TEST_RUN(test_userns_line_limit);
    TEST_RUN(test_userns_text_limit);
    TEST_RUN(test_userns_flags_and_pid);
    TEST_RUN(test_userns_fixture_runs_init_in_tmpfs_root);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_userns_opens_every_file_before_writing);
#endif

    (void)lc_kernel_unlinkat(AT_FDCWD, SCRATCH, AT_REMOVEDIR);
    return test_main();
}
