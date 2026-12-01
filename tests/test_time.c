/*
 * test_time.c — tests for lightc time functions, and for the files of a
 * process in /proc that <lightc/process.h> reads: lc_proc_path, and
 * lc_process_start_time, whose start time is a time of CLOCK_BOOTTIME.
 *
 * Two tests need a user namespace, and skip where none can be made, as
 * under qemu-user: one sets a time namespace's offsets, to see the boot
 * clock run ahead of the monotonic one by a known amount, and one mounts a
 * tmpfs on /proc in a sandbox of tests/sandbox.h, to give
 * lc_process_start_time stat lines that the kernel never writes.
 */

#include "sandbox.h"
#include <lightc/memory.h>    /* lc_auxv_get, LC_AT_CLKTCK */
#include <lightc/process.h>
#include <lightc/syscall.h>   /* LC_CLOCK_* */
#include <lightc/time.h>
#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

#define PR_SET_NAME  15   /* <linux/prctl.h> */

/* ===== lc_time_now_monotonic ===== */

static void test_monotonic_positive(void) {
    int64_t t = lc_time_now_monotonic();
    TEST_ASSERT(t > 0);
}

static void test_monotonic_nondecreasing(void) {
    int64_t t1 = lc_time_now_monotonic();
    int64_t t2 = lc_time_now_monotonic();
    TEST_ASSERT(t2 >= t1);
}

/* ===== lc_time_sleep_milliseconds ===== */

static void test_sleep_milliseconds(void) {
    int64_t start = lc_time_start_timer();
    lc_time_sleep_milliseconds(5);
    int64_t elapsed_us = lc_time_elapsed_microseconds(start);

    /* Should have elapsed at least ~4ms (allow small tolerance) */
    TEST_ASSERT(elapsed_us >= 4000);
    /* Should not have slept for more than 500ms (generous upper bound) */
    TEST_ASSERT(elapsed_us < 500000);
}

/* ===== lc_time_now_ns and lc_time_sleep_until ===== */

static void test_now_ns(void) {
    int64_t monotonic = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    int64_t realtime = lc_time_now_ns(LC_CLOCK_REALTIME);
    int64_t unix_now = lc_time_now_unix();
    TEST_ASSERT(monotonic > 0);
    TEST_ASSERT(realtime / 1000000000 >= unix_now - 2 && realtime / 1000000000 <= unix_now + 2);
    TEST_ASSERT_EQ(lc_time_now_ns(9999), (int64_t)0);   /* no such clock */
}

static void test_sleep_until(void) {
    int64_t start = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    lc_time_sleep_until(start - 1000000);   /* passed: returns at once */
    lc_time_sleep_until(0);
    TEST_ASSERT(lc_time_now_ns(LC_CLOCK_MONOTONIC) - start < 50000000);

    int64_t deadline = lc_time_now_ns(LC_CLOCK_MONOTONIC) + 10000000;   /* 10 ms */
    lc_time_sleep_until(deadline);
    int64_t after = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    TEST_ASSERT(after >= deadline);
    TEST_ASSERT(after - deadline < 500000000);
}

/* ===== lc_time_now (wall clock) ===== */

static void test_time_now_reasonable(void) {
    lc_date_time dt = lc_time_now();
    /* Year should be >= 2025 */
    TEST_ASSERT(dt.year >= 2025);
    /* Month in range */
    TEST_ASSERT(dt.month >= 1);
    TEST_ASSERT(dt.month <= 12);
    /* Day in range */
    TEST_ASSERT(dt.day >= 1);
    TEST_ASSERT(dt.day <= 31);
    /* Hour in range */
    TEST_ASSERT(dt.hour >= 0);
    TEST_ASSERT(dt.hour <= 23);
    /* Minute in range */
    TEST_ASSERT(dt.minute >= 0);
    TEST_ASSERT(dt.minute <= 59);
    /* Second in range */
    TEST_ASSERT(dt.second >= 0);
    TEST_ASSERT(dt.second <= 59);
}

/* ===== lc_time_now_unix ===== */

static void test_time_unix_reasonable(void) {
    int64_t epoch = lc_time_now_unix();
    /* 2025-01-01 00:00:00 UTC = 1735689600 */
    TEST_ASSERT(epoch > 1735689600LL);
}

/* ===== lc_time_from_unix / lc_time_to_unix round-trip ===== */

static void test_time_from_to_unix_roundtrip(void) {
    int64_t epoch = lc_time_now_unix();
    lc_date_time dt = lc_time_from_unix(epoch);
    int64_t back = lc_time_to_unix(&dt);
    TEST_ASSERT_EQ(epoch, back);
}

/* ===== lc_time_elapsed_milliseconds ===== */

static void test_elapsed_milliseconds(void) {
    int64_t start = lc_time_start_timer();
    lc_time_sleep_milliseconds(10);
    int64_t ms = lc_time_elapsed_milliseconds(start);
    TEST_ASSERT(ms >= 5);
    TEST_ASSERT(ms < 500);
}

/* ===== lc_time_monotonic_ms and lc_time_boottime_ms ===== */

/* Each reads its clock, in whole milliseconds rounded down: between two
 * readings of it in nanoseconds. */
static void test_monotonic_ms_reads_the_monotonic_clock(void) {
    int64_t before = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    int64_t ms = lc_time_monotonic_ms();
    int64_t after = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    TEST_ASSERT(before > 0);
    TEST_ASSERT(ms >= before / 1000000);
    TEST_ASSERT(ms <= after / 1000000);
}

static void test_boottime_ms_reads_the_boot_clock(void) {
    int64_t before = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    int64_t ms = lc_time_boottime_ms();
    int64_t after = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    TEST_ASSERT(before > 0);
    TEST_ASSERT(ms >= before / 1000000);
    TEST_ASSERT(ms <= after / 1000000);
}

/* CLOCK_BOOTTIME is CLOCK_MONOTONIC plus the time spent suspended, outside
 * a time namespace that offsets one of them, as the suites run: read after
 * the monotonic clock, it is never behind it. Over a sleep both go on, and
 * the boot clock by as much as the monotonic one at least, give or take
 * the millisecond each rounds down. */
static void test_boottime_runs_ahead_of_monotonic(void) {
    int64_t boot_start = lc_time_boottime_ms();
    int64_t mono_start = lc_time_monotonic_ms();
    int64_t boot_then = lc_time_boottime_ms();
    TEST_ASSERT(boot_then >= mono_start);

    lc_time_sleep_milliseconds(20);
    int64_t mono_end = lc_time_monotonic_ms();
    int64_t boot_end = lc_time_boottime_ms();
    TEST_ASSERT(mono_end - mono_start >= 20);
    TEST_ASSERT(boot_end - boot_start >= mono_end - mono_start - 1);
}

/* The clock ticks of a start time: lc_auxv_get(LC_AT_CLKTCK) a second. */
static int64_t ticks_per_second(void) {
    lc_result r = lc_auxv_get(LC_AT_CLKTCK);
    return r.error == 0 && r.value > 0 ? r.value : 100;
}

/* A time of CLOCK_BOOTTIME in clock ticks, rounded down, as the kernel
 * gives a start time. */
static int64_t ticks_of(int64_t boottime_ns) {
    return boottime_ns / (1000000000 / ticks_per_second());
}

/* What a child in a time namespace sees, sent to its parent. */
typedef struct {
    int64_t monotonic_ms;
    int64_t boottime_ms;
    int64_t start_time;     /* its own, read as lc_process_start_time(0) */
    int64_t start_error;
} clocks_seen;

/* The offsets the time namespace gives its clocks: whole seconds. */
#define NS_MONOTONIC_S  600
#define NS_BOOTTIME_S   3600

/*
 * In a time namespace whose boot clock is 3600 s ahead and whose monotonic
 * clock is 600 s ahead, a child sees each clock moved by its own offset, so
 * the boot clock runs 3000 s ahead of the monotonic one, whatever the two
 * were outside. A start time is a time of the boot clock as its reader's
 * namespace offsets it: the child reads its own 3600 s of ticks later than
 * its parent reads it from outside.
 *
 * The test's process makes a user namespace, to get the capabilities a
 * time namespace needs; unshare(CLONE_NEWTIME) moves only its later
 * children into the new one, whose offsets it sets before the first of
 * them starts.
 */
static void test_boottime_ahead_in_a_time_namespace(void) {
    const char *why = sandbox_unavailable();
    if (why != NULL) TEST_SKIP(why);
    TEST_REQUIRE_EQ(lc_kernel_unshare(CLONE_NEWUSER), 0);
    lc_sysret r = lc_kernel_unshare(CLONE_NEWTIME);
    if (r == -LC_ERR_INVAL) TEST_SKIP("no time namespaces: unshare(CLONE_NEWTIME) gives EINVAL without CONFIG_TIME_NS");
    TEST_REQUIRE_EQ(r, 0);
    static const char offsets[] = "monotonic 600 0\nboottime 3600 0\n";
    lc_sysret fd = lc_kernel_open_file("/proc/self/timens_offsets", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(fd >= 0);
    TEST_REQUIRE_EQ(lc_kernel_write_bytes((int32_t)fd, offsets, sizeof offsets - 1),
                    (lc_sysret)(sizeof offsets - 1));
    (void)lc_kernel_close_file((int32_t)fd);

    int32_t pipe_fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe_fds, O_CLOEXEC), 0);
    int64_t mono_before = lc_time_monotonic_ms();
    int64_t boot_before = lc_time_boottime_ms();
    int64_t boot_before_ns = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        clocks_seen seen = { .monotonic_ms = lc_time_monotonic_ms(), .boottime_ms = lc_time_boottime_ms() };
        lc_result own = lc_process_start_time(0);
        seen.start_time = own.value;
        seen.start_error = own.error;
        lc_kernel_exit(lc_kernel_write_all(pipe_fds[1], &seen, sizeof seen) == (lc_sysret)sizeof seen ? 0 : 1);
    }
    (void)lc_kernel_close_file(pipe_fds[1]);
    clocks_seen seen = { 0 };
    lc_sysret got = lc_kernel_read_all(pipe_fds[0], &seen, sizeof seen);
    /* The child has ended or is about to; it keeps its start time until it
     * is reaped. */
    lc_result outside = lc_process_start_time((int32_t)pid);
    int64_t mono_after = lc_time_monotonic_ms();
    int64_t boot_after = lc_time_boottime_ms();
    int64_t boot_after_ns = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    int32_t status = -1;
    TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
    TEST_ASSERT_EQ(status, 0);
    TEST_REQUIRE_EQ(got, (lc_sysret)sizeof seen);

    TEST_ASSERT(seen.monotonic_ms >= mono_before + NS_MONOTONIC_S * 1000);
    TEST_ASSERT(seen.monotonic_ms <= mono_after + NS_MONOTONIC_S * 1000);
    TEST_ASSERT(seen.boottime_ms >= boot_before + NS_BOOTTIME_S * 1000);
    TEST_ASSERT(seen.boottime_ms <= boot_after + NS_BOOTTIME_S * 1000);
    TEST_ASSERT(seen.boottime_ms - seen.monotonic_ms >= (NS_BOOTTIME_S - NS_MONOTONIC_S) * 1000);

    TEST_REQUIRE_EQ(seen.start_error, 0);
    TEST_REQUIRE_EQ(outside.error, 0);
    TEST_ASSERT(outside.value >= ticks_of(boot_before_ns));
    TEST_ASSERT(outside.value <= ticks_of(boot_after_ns));
    TEST_ASSERT_EQ(seen.start_time - outside.value, NS_BOOTTIME_S * ticks_per_second());
}

/* ===== lc_proc_path ===== */

/* lc_proc_path(buf, sizeof buf, pid, name) gives the path expected. */
static void expect_proc_path(int32_t pid, const char *name, const char *expected) {
    char buf[64];
    size_t length = lc_string_length(expected);
    lc_result r = lc_proc_path(buf, sizeof buf, pid, name);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, (int64_t)length);
    TEST_ASSERT_STR_EQ(buf, lc_string_length(buf), expected, length);
}

static void test_proc_path(void) {
    expect_proc_path(42, "stat", "/proc/42/stat");
    expect_proc_path(42, "/stat", "/proc/42/stat");     /* lightbox's "/stat" */
    expect_proc_path(42, "//stat", "/proc/42/stat");
    expect_proc_path(42, "ns/user", "/proc/42/ns/user");
    expect_proc_path(42, NULL, "/proc/42");
    expect_proc_path(42, "/", "/proc/42");
    expect_proc_path(0, "stat", "/proc/self/stat");
    expect_proc_path(0, NULL, "/proc/self");
    expect_proc_path(1, "stat", "/proc/1/stat");
    expect_proc_path(10, "fd", "/proc/10/fd");
    expect_proc_path(1000000, "stat", "/proc/1000000/stat");
    expect_proc_path(INT32_MAX, "timens_offsets", "/proc/2147483647/timens_offsets");
}

/* A pid below 0, an empty name and a ".." in name are refused, and leave
 * the empty string in buf; a NULL buf of a size above 0 too, with nothing
 * written. */
static void test_proc_path_refuses(void) {
    static const struct { int32_t pid; const char *name; } refused[] = {
        { -1, "stat" }, { -1, NULL }, { INT32_MIN, "stat" },
        { 42, "" }, { 42, ".." }, { 42, "../1/stat" }, { 42, "/../../etc/passwd" },
        { 42, "fd/../stat" }, { 0, ".." },
    };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        char buf[64] = "not empty";
        lc_result r = lc_proc_path(buf, sizeof buf, refused[i].pid, refused[i].name);
        TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
        TEST_ASSERT_EQ(r.value, 0);
        TEST_ASSERT_EQ(buf[0], '\0');
    }
    TEST_ASSERT_EQ(lc_proc_path(NULL, 1, 42, "stat").error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_proc_path(NULL, 1, 42, NULL).error, LC_ERR_INVAL);
}

/* For every size from 0 to one past the path's, with and without a name:
 * a size that holds the path and its NUL gives it; a smaller one gives
 * LC_ERR_NAMETOOLONG with the length needed and the empty string, never a
 * cut path; and no byte at or past size is written. A size of 0 with a
 * NULL buf measures. */
static void test_proc_path_never_cuts_or_overruns(void) {
    static const struct { int32_t pid; const char *name; const char *path; } cases[] = {
        { 2147483647, "stat", "/proc/2147483647/stat" },
        { 7, NULL, "/proc/7" },
        { 0, "ns/pid", "/proc/self/ns/pid" },
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        size_t length = lc_string_length(cases[c].path);
        lc_result measured = lc_proc_path(NULL, 0, cases[c].pid, cases[c].name);
        TEST_ASSERT_EQ(measured.error, LC_ERR_NAMETOOLONG);
        TEST_ASSERT_EQ(measured.value, (int64_t)length);
        for (size_t size = 0; size <= length + 1; size++) {
            char buf[64];
            lc_bytes_fill(buf, 0x5a, sizeof buf);
            lc_result r = lc_proc_path(buf, size, cases[c].pid, cases[c].name);
            if (size > length) {
                TEST_ASSERT_EQ(r.error, 0);
                TEST_ASSERT_EQ(r.value, (int64_t)length);
                TEST_ASSERT_STR_EQ(buf, length, cases[c].path, length);
                TEST_ASSERT_EQ(buf[length], '\0');
            } else {
                TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
                TEST_ASSERT_EQ(r.value, (int64_t)length);
                if (size > 0) TEST_ASSERT_EQ(buf[0], '\0');
            }
            /* Past the path and its NUL, or past the NUL of the empty
             * string, no byte is written. */
            size_t written = size > length ? length + 1 : (size > 0 ? 1 : 0);
            size_t overrun = 0;
            for (size_t i = written; i < sizeof buf; i++)
                if (buf[i] != 0x5a) overrun++;
            TEST_ASSERT_EQ(overrun, (size_t)0);
        }
    }
}

/* ===== lc_process_start_time ===== */

/* The bytes of /proc/<pid>/stat as the kernel writes them, read by the
 * test itself: its length, or -1. */
static int64_t read_stat_line(int32_t pid, char *line, size_t size) {
    char path[32];
    if (lc_proc_path(path, sizeof path, pid, "stat").error) return -1;
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, line, size);
    (void)lc_kernel_close_file((int32_t)fd);
    return n;
}

/* Does text[0..length) hold the bytes of needle? */
static bool holds(const char *text, size_t length, const char *needle) {
    size_t n = lc_string_length(needle);
    for (size_t i = 0; i + n <= length; i++)
        if (lc_bytes_compare(text + i, needle, n) == 0) return true;
    return false;
}

/*
 * A child names itself, with prctl(PR_SET_NAME), as the kernel then shows
 * it in the second field of /proc/<pid>/stat: names that hold ") (", with
 * numbers that a parse from the first ')' would take for fields, a newline,
 * and a ')' at the end. Its start time is read from outside while it waits:
 * a time of the boot clock between the parent's readings of it before the
 * fork and after the read, in clock ticks, and no earlier than the
 * parent's own start time.
 */
static void test_start_time_of_a_child_named_with_parens(void) {
    static const char *const names[] = { "a) (b) 1 2 3 (c", ") (\n) (", "x)" };
    lc_result own = lc_process_start_time(0);
    TEST_REQUIRE_EQ(own.error, 0);
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        int32_t ready[2], hold[2];
        TEST_REQUIRE_EQ(lc_kernel_create_pipe(ready, O_CLOEXEC), 0);
        TEST_REQUIRE_EQ(lc_kernel_create_pipe(hold, O_CLOEXEC), 0);
        int64_t boot_before = lc_time_now_ns(LC_CLOCK_BOOTTIME);
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) {
            (void)lc_kernel_close_file(ready[0]);
            (void)lc_kernel_close_file(hold[1]);
            if (lc_kernel_prctl(PR_SET_NAME, (uint64_t)(uintptr_t)names[i], 0, 0, 0) != 0) lc_kernel_exit(2);
            /* Named: tell the parent, then wait until it has read. */
            if (lc_kernel_write_bytes(ready[1], "n", 1) != 1) lc_kernel_exit(3);
            char c;
            (void)lc_kernel_read_retry(hold[0], &c, 1);
            lc_kernel_exit(0);
        }
        (void)lc_kernel_close_file(ready[1]);
        (void)lc_kernel_close_file(hold[0]);
        char c = 0;
        TEST_ASSERT_EQ(lc_kernel_read_retry(ready[0], &c, 1), 1);

        char line[1024];
        int64_t n = read_stat_line((int32_t)pid, line, sizeof line);
        char shown[32] = "(";
        size_t name_length = lc_string_length(names[i]);
        lc_bytes_copy(shown + 1, names[i], name_length);
        lc_bytes_copy(shown + 1 + name_length, ")", 2);
        TEST_ASSERT(n > 0 && holds(line, (size_t)n, shown));

        lc_result started = lc_process_start_time((int32_t)pid);
        int64_t boot_after = lc_time_now_ns(LC_CLOCK_BOOTTIME);
        (void)lc_kernel_close_file(hold[1]);
        (void)lc_kernel_close_file(ready[0]);
        int32_t status = -1;
        TEST_ASSERT_EQ(lc_kernel_wait_for_child((int32_t)pid, &status, 0), pid);
        TEST_ASSERT_EQ(status, 0);

        TEST_ASSERT_EQ(started.error, 0);
        TEST_ASSERT(started.value >= ticks_of(boot_before));
        TEST_ASSERT(started.value <= ticks_of(boot_after));
        TEST_ASSERT(started.value >= own.value);
    }
}

/* Pid 0 is the caller, as is its own pid where /proc is of its pid
 * namespace; it started before now. */
static void test_start_time_of_the_caller(void) {
    lc_result self = lc_process_start_time(0);
    lc_result by_pid = lc_process_start_time(lc_kernel_get_process_id());
    TEST_REQUIRE_EQ(self.error, 0);
    TEST_ASSERT_EQ(by_pid.error, 0);
    TEST_ASSERT_EQ(self.value, by_pid.value);
    TEST_ASSERT(self.value <= ticks_of(lc_time_now_ns(LC_CLOCK_BOOTTIME)));
}

/* A child that has ended but is not reaped keeps its start time; once
 * reaped, its pid gives LC_ERR_SRCH, as does a pid above any pid_max. A
 * pid below 0 gives LC_ERR_INVAL. */
static void test_start_time_of_a_zombie_and_of_a_process_gone(void) {
    int64_t boot_before = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) lc_kernel_exit(0);
    lc_wait_status status;
    TEST_REQUIRE_EQ(lc_process_wait_pid((int32_t)pid, LC_WAIT_NOWAIT, &status).error, 0);
    TEST_ASSERT_EQ((int32_t)status.state, (int32_t)LC_CHILD_EXITED);
    lc_result zombie = lc_process_start_time((int32_t)pid);
    int64_t boot_after = lc_time_now_ns(LC_CLOCK_BOOTTIME);
    TEST_ASSERT_EQ(zombie.error, 0);
    TEST_ASSERT(zombie.value >= ticks_of(boot_before));
    TEST_ASSERT(zombie.value <= ticks_of(boot_after));

    TEST_REQUIRE_EQ(lc_process_wait_pid((int32_t)pid, 0, &status).value, pid);
    lc_result gone = lc_process_start_time((int32_t)pid);
    TEST_ASSERT_EQ(gone.error, LC_ERR_SRCH);
    TEST_ASSERT_EQ(gone.value, 0);
    TEST_ASSERT_EQ(lc_process_start_time(INT32_MAX).error, LC_ERR_SRCH);
    TEST_ASSERT_EQ(lc_process_start_time(-1).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_process_start_time(INT32_MIN).error, LC_ERR_INVAL);
}

/* --- Stat lines the kernel never writes, in a sandbox --- */

/* Fields 4 to 21, each after a space: 18 numbers. */
#define FIELDS_4_TO_21 " 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18"

static const struct {
    const char *line;
    int32_t     error;
    int64_t     value;
} stat_lines[] = {
    /* The name ends at the last ')', whatever it holds. */
    { "9 (a) (b) 1 2 3 (c) S" FIELDS_4_TO_21 " 4321 23 24\n", 0, 4321 },
    { "9 (x)) S" FIELDS_4_TO_21 " 4321 23\n", 0, 4321 },
    { "9 (a\n) R 7 7) S" FIELDS_4_TO_21 " 4321 23\n", 0, 4321 },
    { "9 () S" FIELDS_4_TO_21 " 4321 23\n", 0, 4321 },
    /* Field 22 is a number from 0 to INT64_MAX that a space or a newline
     * ends. */
    { "9 (x) S" FIELDS_4_TO_21 " 0 23\n", 0, 0 },
    { "9 (x) S" FIELDS_4_TO_21 " 9223372036854775807 23\n", 0, INT64_MAX },
    { "9 (x) S" FIELDS_4_TO_21 " 4321\n", 0, 4321 },
    { "9 (x) S" FIELDS_4_TO_21 " 9223372036854775808 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 " 04321 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 " -1 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 " +1 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 " 43a1 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 "  23\n", LC_ERR_BADMSG, 0 },
    /* A field 22 that the file ends in could go on past what was read. */
    { "9 (x) S" FIELDS_4_TO_21 " 4321", LC_ERR_BADMSG, 0 },
    /* The fields before it: 3 to 21, one space apart, none empty, on one
     * line. */
    { "9 (x) S 1 2 3\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S" FIELDS_4_TO_21 "\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S  2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 4321 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x) S 1 2 3\n4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 4321 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x)S" FIELDS_4_TO_21 " 4321 23\n", LC_ERR_BADMSG, 0 },
    /* No name. */
    { "9 x S" FIELDS_4_TO_21 " 4321 23\n", LC_ERR_BADMSG, 0 },
    { "9 (x)", LC_ERR_BADMSG, 0 },
    { "", LC_ERR_BADMSG, 0 },
};

/* Make /proc/<pid>/stat a file of the length bytes of text, where /proc
 * is a tmpfs. */
static bool fake_stat(int32_t pid, const char *text, size_t length) {
    char directory[32], path[48];
    if (lc_proc_path(directory, sizeof directory, pid, NULL).error) return false;
    if (lc_proc_path(path, sizeof path, pid, "stat").error) return false;
    lc_sysret r = lc_kernel_mkdirat(AT_FDCWD, directory, 0755);
    if (r < 0 && r != -LC_ERR_EXIST) return false;
    lc_sysret fd = lc_kernel_open_file(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    bool written = lc_kernel_write_all((int32_t)fd, text, length) == (lc_sysret)length;
    (void)lc_kernel_close_file((int32_t)fd);
    return written;
}

/* A line of 9 (<name_length a's>) S, fields 4 to 21 and " 4321 23\n", in
 * line: its length. */
static size_t long_line(char *line, size_t name_length) {
    size_t n = 0;
    for (const char *p = "9 ("; *p != '\0'; p++) line[n++] = *p;
    for (size_t i = 0; i < name_length; i++) line[n++] = 'a';
    for (const char *p = ") S" FIELDS_4_TO_21 " 4321 23\n"; *p != '\0'; p++) line[n++] = *p;
    return n;
}

static void fake_stat_lines_body(void *arg) {
    (void)arg;
    TEST_REQUIRE_EQ(lc_kernel_mount("none", "/proc", "tmpfs", 0, NULL), 0);

    for (size_t i = 0; i < sizeof stat_lines / sizeof stat_lines[0]; i++) {
        int32_t pid = 100 + (int32_t)i;
        TEST_REQUIRE(fake_stat(pid, stat_lines[i].line, lc_string_length(stat_lines[i].line)));
        lc_result r = lc_process_start_time(pid);
        if (r.error != stat_lines[i].error || r.value != stat_lines[i].value)
            lc_print_line(1, stat_lines[i].line, lc_string_length(stat_lines[i].line));
        TEST_ASSERT_EQ(r.error, stat_lines[i].error);
        TEST_ASSERT_EQ(r.value, stat_lines[i].value);
    }

    /* It reads 1024 bytes. A name of 1100 bytes leaves no ')' in them. With
     * a name of 968, the space after field 22 is byte 1025, which is not
     * read, so its last digit could be followed by more; with one of 967,
     * that space is byte 1024, the last read. */
    static char line[1200];
    TEST_REQUIRE(fake_stat(200, line, long_line(line, 1100)));
    TEST_ASSERT_EQ(lc_process_start_time(200).error, LC_ERR_BADMSG);
    size_t length = long_line(line, 968);
    TEST_REQUIRE_EQ(length - lc_string_length(" 23\n"), (size_t)1024);   /* the offset of the space */
    TEST_REQUIRE(fake_stat(201, line, length));
    TEST_ASSERT_EQ(lc_process_start_time(201).error, LC_ERR_BADMSG);
    TEST_REQUIRE(fake_stat(202, line, long_line(line, 967)));
    lc_result r = lc_process_start_time(202);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 4321);

    /* Pid 0 reads /proc/self/stat; a pid with no directory is gone. */
    TEST_REQUIRE_EQ(lc_kernel_mkdirat(AT_FDCWD, "/proc/self", 0755), 0);
    TEST_REQUIRE(fake_stat(0, stat_lines[0].line, lc_string_length(stat_lines[0].line)));
    r = lc_process_start_time(0);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 4321);
    TEST_ASSERT_EQ(lc_process_start_time(300).error, LC_ERR_SRCH);
}

/* lc_process_start_time on the stat lines above, in a sandbox with a tmpfs
 * on /proc: each line is parsed as the comment above it says, and no byte
 * past those read. */
static void test_start_time_parses_after_the_last_paren(void) {
    SANDBOX_RUN(fake_stat_lines_body, NULL, SANDBOX_DENY_SETGROUPS);
}

#ifdef LC_FAULTINJECT
/* Arm a rule that fails call nth of system call nr with error: its id. */
static int64_t fail_call(int64_t nr, uint32_t nth, int32_t error) {
    lc_fault_rule rule = { .nr = nr, .nth = nth, .count = 1, .error = error };
    lc_result r = lc_fault_arm(&rule);
    return r.error ? -1 : r.value;
}

/* The open's ENOENT and the read's ESRCH, which /proc gives for a process
 * that is gone before the open or between it and the read, are both
 * LC_ERR_SRCH; the other errors of either come back as they are, and the
 * fd is closed after a read that failed. */
static void test_start_time_errors_of_its_calls(void) {
    static const struct { int64_t nr; int32_t error; int32_t expected; } steps[] = {
        { SYS_openat, LC_ERR_NOENT, LC_ERR_SRCH },
        { SYS_openat, LC_ERR_ACCES, LC_ERR_ACCES },
        { SYS_openat, LC_ERR_MFILE, LC_ERR_MFILE },
        { SYS_read, LC_ERR_SRCH, LC_ERR_SRCH },
        { SYS_read, LC_ERR_IO, LC_ERR_IO },
    };
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(probe >= 0);
    (void)lc_kernel_close_file((int32_t)probe);
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        lc_fault_reset();
        int64_t rule = fail_call(steps[i].nr, 1, steps[i].error);
        TEST_REQUIRE(rule >= 0);
        lc_result r = lc_process_start_time(0);
        TEST_ASSERT_EQ(lc_fault_hits(rule), 1);
        lc_fault_reset();
        TEST_ASSERT_EQ(r.error, steps[i].expected);
        TEST_ASSERT_EQ(r.value, 0);
        lc_sysret again = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
        TEST_ASSERT_EQ(again, probe);   /* the lowest fd is free again */
        (void)lc_kernel_close_file((int32_t)again);
    }
}
#endif

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* Monotonic clock */
    TEST_RUN(test_monotonic_positive);
    TEST_RUN(test_monotonic_nondecreasing);

    /* Sleep */
    TEST_RUN(test_sleep_milliseconds);
    TEST_RUN(test_now_ns);
    TEST_RUN(test_sleep_until);

    /* Wall clock */
    TEST_RUN(test_time_now_reasonable);
    TEST_RUN(test_time_unix_reasonable);

    /* Round-trip */
    TEST_RUN(test_time_from_to_unix_roundtrip);

    /* Elapsed */
    TEST_RUN(test_elapsed_milliseconds);

    /* Milliseconds of the monotonic and the boot clock */
    TEST_RUN(test_monotonic_ms_reads_the_monotonic_clock);
    TEST_RUN(test_boottime_ms_reads_the_boot_clock);
    TEST_RUN(test_boottime_runs_ahead_of_monotonic);
    TEST_RUN(test_boottime_ahead_in_a_time_namespace);

    /* A process's files in /proc */
    TEST_RUN(test_proc_path);
    TEST_RUN(test_proc_path_refuses);
    TEST_RUN(test_proc_path_never_cuts_or_overruns);
    TEST_RUN(test_start_time_of_a_child_named_with_parens);
    TEST_RUN(test_start_time_of_the_caller);
    TEST_RUN(test_start_time_of_a_zombie_and_of_a_process_gone);
    TEST_RUN(test_start_time_parses_after_the_last_paren);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_start_time_errors_of_its_calls);
#endif

    return test_main();
}
