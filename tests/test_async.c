/*
 * test_async.c — tests for lightc async I/O (io_uring).
 */

#include "test.h"
#include "uring_fault.h"
#include <lightc/async.h>
#include <lightc/signal.h>
#include <lightc/socket.h>
#include <lightc/syscall.h>
#include <lightc/string.h>
#include <lightc/time.h>

/* Every test needs io_uring as lightc uses it, from Linux 5.10 on (see
 * docs/contracts.html). main probes for it once, and without it each test
 * skips. */
static bool io_uring_available;
#define NO_IO_URING "io_uring not available (Linux 5.10+ required)"

/* ===== lc_async_ring_create / destroy ===== */

static void test_async_ring_create_destroy(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    lc_result_ptr r = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(r);
    TEST_ASSERT_NOT_NULL(r.value);

    lc_async_ring *ring = (lc_async_ring *)r.value;
    lc_async_ring_destroy(ring);
}

/* ===== Submit read/write via pipe ===== */

static void test_async_submit_read_write(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    /* Create a pipe: fds[0] = read end, fds[1] = write end */
    int32_t fds[2];
    lc_sysret pipe_ret = lc_kernel_create_pipe(fds, 0);
    TEST_ASSERT(pipe_ret >= 0);

    /* Create ring */
    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    /* Write data to the pipe synchronously */
    const char *msg = "hello async";
    size_t msg_len = lc_string_length(msg);
    lc_sysret wr = lc_kernel_write_bytes(fds[1], msg, msg_len);
    TEST_ASSERT_EQ(wr, (lc_sysret)msg_len);

    /* Submit async read from read end */
    char buf[64];
    lc_bytes_fill(buf, 0, sizeof(buf));
    lc_result sr = lc_async_submit_read(ring, fds[0], buf, (uint32_t)msg_len, (uint64_t)-1, 42);
    TEST_ASSERT_OK(sr);

    /* Flush and wait for completion */
    lc_async_result results[4];
    uint32_t n = lc_async_wait(ring, results, 4);
    TEST_ASSERT(n >= 1);

    /* Verify data matches */
    TEST_ASSERT_EQ(results[0].result, (int32_t)msg_len);
    TEST_ASSERT_STR_EQ(buf, msg_len, msg, msg_len);

    /* Cleanup */
    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/* ===== Tag matching across multiple ops ===== */

static void test_async_tag_matching(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    int32_t fds1[2], fds2[2];
    lc_sysret r1 = lc_kernel_create_pipe(fds1, 0);
    lc_sysret r2 = lc_kernel_create_pipe(fds2, 0);
    TEST_ASSERT(r1 >= 0);
    TEST_ASSERT(r2 >= 0);

    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    /* Write to both pipes */
    lc_kernel_write_bytes(fds1[1], "aaa", 3);
    lc_kernel_write_bytes(fds2[1], "bbb", 3);

    /* Submit reads with different tags */
    char buf1[8], buf2[8];
    lc_bytes_fill(buf1, 0, sizeof(buf1));
    lc_bytes_fill(buf2, 0, sizeof(buf2));

    lc_result s1 = lc_async_submit_read(ring, fds1[0], buf1, 3, (uint64_t)-1, 100);
    lc_result s2 = lc_async_submit_read(ring, fds2[0], buf2, 3, (uint64_t)-1, 200);
    TEST_ASSERT_OK(s1);
    TEST_ASSERT_OK(s2);

    /* Wait for both completions */
    lc_async_result results[4];
    uint32_t total = 0;
    while (total < 2) {
        uint32_t n = lc_async_wait(ring, results + total, 4 - total);
        total += n;
    }

    /* Verify both tags appear (order may vary) */
    bool found_100 = false;
    bool found_200 = false;
    for (uint32_t i = 0; i < total; i++) {
        if (results[i].tag == 100) found_100 = true;
        if (results[i].tag == 200) found_200 = true;
    }
    TEST_ASSERT(found_100);
    TEST_ASSERT(found_200);

    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds1[0]);
    lc_kernel_close_file(fds1[1]);
    lc_kernel_close_file(fds2[0]);
    lc_kernel_close_file(fds2[1]);
}

/* ===== Peek with no pending ops returns 0 ===== */

static void test_async_peek_empty(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    lc_async_result results[4];
    uint32_t n = lc_async_peek(ring, results, 4);
    TEST_ASSERT_EQ(n, (uint32_t)0);

    lc_async_ring_destroy(ring);
}

/* ===== Flush returns count of submitted ops ===== */

static void test_async_flush_count(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    int32_t fds[2];
    lc_sysret pr = lc_kernel_create_pipe(fds, 0);
    TEST_ASSERT(pr >= 0);

    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    /* Write some data so reads will complete */
    lc_kernel_write_bytes(fds[1], "xxxxxx", 6);

    /* Submit 3 reads */
    char buf1[4], buf2[4], buf3[4];
    lc_result s1 = lc_async_submit_read(ring, fds[0], buf1, 2, (uint64_t)-1, 1);
    lc_result s2 = lc_async_submit_read(ring, fds[0], buf2, 2, (uint64_t)-1, 2);
    lc_result s3 = lc_async_submit_read(ring, fds[0], buf3, 2, (uint64_t)-1, 3);
    TEST_ASSERT_OK(s1);
    TEST_ASSERT_OK(s2);
    TEST_ASSERT_OK(s3);

    uint32_t flushed = lc_async_flush(ring);
    TEST_ASSERT_EQ(flushed, (uint32_t)3);

    /* Drain completions */
    lc_async_result results[4];
    uint32_t total = 0;
    while (total < 3) {
        uint32_t n = lc_async_wait(ring, results + total, 4 - total);
        total += n;
    }

    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/* ===== Free slots decrease after submissions ===== */

static void test_async_free_slots(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    uint32_t initial_slots = lc_async_get_free_slots(ring);
    TEST_ASSERT(initial_slots > 0);

    /* Create a pipe for a valid fd target */
    int32_t fds[2];
    lc_sysret pr = lc_kernel_create_pipe(fds, 0);
    TEST_ASSERT(pr >= 0);

    /* Write data so read can succeed */
    lc_kernel_write_bytes(fds[1], "xx", 2);

    /* Submit one op */
    char buf[4];
    lc_result sr = lc_async_submit_read(ring, fds[0], buf, 2, (uint64_t)-1, 0);
    TEST_ASSERT_OK(sr);

    uint32_t after_slots = lc_async_get_free_slots(ring);
    TEST_ASSERT(after_slots < initial_slots);

    /* Flush and drain to leave ring clean */
    lc_async_result results[4];
    lc_async_wait(ring, results, 4);

    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/* ===== Multi-cycle flush accounting ===== */

/*
 * Stress the submission bookkeeping in lc_async_flush across many separate
 * flush cycles. Total ops (CYCLES*PER = 200) far exceed the ring size (8), so
 * sq_tail wraps repeatedly and sq_pending is published+reset on every flush.
 *
 * Each cycle submits PER reads, one flush per submit (so every flush must
 * report exactly 1 submitted), then fully drains PER completions and checks
 * each read returned 1 byte. A tail double-advance or a lost/duplicated entry
 * in flush would desync the ring: wrong submit counts, missing completions, or
 * a free-slot count that never returns to full. After each cycle the ring must
 * be fully reconciled (free slots back to the initial full count).
 */
static void test_async_multiflush_accounting(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);

    int32_t fds[2];
    lc_sysret pr = lc_kernel_create_pipe(fds, 0);
    TEST_ASSERT(pr >= 0);

    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_ASSERT_PTR_OK(rp);
    lc_async_ring *ring = (lc_async_ring *)rp.value;

    uint32_t initial_slots = lc_async_get_free_slots(ring);
    TEST_ASSERT(initial_slots > 0);

    const int CYCLES = 50;
    const int PER    = 4;
    char buf[8];

    for (int c = 0; c < CYCLES; c++) {
        for (int i = 0; i < PER; i++) {
            /* One byte in the pipe per read so the read completes immediately. */
            lc_sysret w = lc_kernel_write_bytes(fds[1], "x", 1);
            TEST_ASSERT_EQ(w, (lc_sysret)1);

            uint64_t tag = (uint64_t)(c * PER + i) + 1;  /* unique, non-zero */
            lc_result s = lc_async_submit_read(ring, fds[0], &buf[i], 1, (uint64_t)-1, tag);
            TEST_ASSERT_OK(s);

            uint32_t flushed = lc_async_flush(ring);
            TEST_ASSERT_EQ(flushed, (uint32_t)1);  /* exactly one submitted */
        }

        /* Drain exactly PER completions, bounded so a regression fails instead
         * of hanging CI. */
        int got = 0;
        int guard = 0;
        while (got < PER) {
            lc_async_result res[8];
            uint32_t n = lc_async_wait(ring, res, 8);
            for (uint32_t k = 0; k < n; k++) {
                TEST_ASSERT_EQ(res[k].result, (int32_t)1);  /* read one byte */
            }
            got += (int)n;
            TEST_ASSERT(++guard < 1000);  /* no infinite wait on regression */
        }

        /* Ring must be fully reconciled between cycles: everything submitted
         * (sq_head caught up to sq_tail) and nothing left pending. */
        TEST_ASSERT_EQ(lc_async_get_free_slots(ring), initial_slots);
    }

    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/* ===== lc_async_flush_ex / lc_async_wait_ex ===== */

#define IORING_OP_NOP 0

static bool queue_nop(lc_async_ring *ring, uint64_t tag) {
    return lc_is_ok(lc_async_submit_raw(ring, IORING_OP_NOP, -1, 0, 0, 0, 0, tag));
}

/* What has completed: the mask of tags 1 to 31, from up to 100 peeks that
 * flush what is still queued between them. */
static uint32_t drain(lc_async_ring *ring) {
    uint32_t seen = 0;
    for (int i = 0; i < 100; i++) {
        lc_async_result r[4];
        uint32_t n = lc_async_peek(ring, r, 4);
        for (uint32_t j = 0; j < n; j++)
            if (r[j].tag >= 1 && r[j].tag <= 31) seen |= 1u << (r[j].tag - 1);
        if (n == 0) (void)lc_async_flush_ex(ring);
    }
    return seen;
}

static void test_async_flush_ex_and_wait_ex(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    lc_result_ptr rp = lc_async_ring_create(8);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;

    lc_result none = lc_async_flush_ex(ring);
    TEST_ASSERT_EQ(none.value, (int64_t)0);
    TEST_ASSERT_EQ(none.error, 0);

    for (uint64_t tag = 1; tag <= 3; tag++) TEST_REQUIRE(queue_nop(ring, tag));
    lc_result f = lc_async_flush_ex(ring);
    TEST_ASSERT_EQ(f.value, (int64_t)3);
    TEST_ASSERT_EQ(f.error, 0);

    uint32_t seen = 0;
    for (int i = 0; i < 10 && seen != 7; i++) {
        lc_async_result r[8];
        lc_result w = lc_async_wait_ex(ring, r, 8);
        TEST_ASSERT_EQ(w.error, 0);
        for (int64_t j = 0; j < w.value; j++) seen |= 1u << (r[j].tag - 1);
    }
    TEST_ASSERT_EQ(seen, (uint32_t)7);
    lc_async_ring_destroy(ring);
}

/* A ring whose fd was closed by mistake: each enter fails with EBADF. The
 * _ex calls report it at once, and the wait does not block. */
static void test_async_ex_report_a_closed_ring(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    /* The ring's fd is the lowest free one when it is created. */
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    TEST_REQUIRE(probe >= 0);
    lc_kernel_close_file((int32_t)probe);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;
    lc_kernel_close_file((int32_t)probe);

    TEST_REQUIRE(queue_nop(ring, 1));
    lc_result f = lc_async_flush_ex(ring);
    TEST_ASSERT_EQ(f.value, (int64_t)0);
    TEST_ASSERT_EQ(f.error, LC_ERR_BADF);

    lc_async_result r[4];
    int64_t start = lc_time_now_monotonic();
    lc_result w = lc_async_wait_ex(ring, r, 4);
    TEST_ASSERT_EQ(w.value, (int64_t)0);
    TEST_ASSERT_EQ(w.error, LC_ERR_BADF);

    /* lc_async_wait cannot report it: it returns 0, and keeps it. */
    TEST_ASSERT_EQ(lc_async_wait(ring, r, 4), (uint32_t)0);
    TEST_ASSERT(lc_time_now_monotonic() - start < 1000000000);
    lc_async_ring_destroy(ring);
}

/* An error that lc_async_flush could not report is reported by the next
 * _ex call, once, and the queued SQEs still reach the kernel. In a child,
 * which tests/uring_fault.h's filter refuses flushes of two SQEs in. */
static int32_t kept_error(void) {
    lc_result_ptr rp = lc_async_ring_create(4);
    if (lc_ptr_is_err(rp)) return 10;
    lc_async_ring *ring = rp.value;
    if (!refuse_flushes_of(2)) return 11;
    if (!queue_nop(ring, 1) || !queue_nop(ring, 2)) return 12;
    if (lc_async_flush(ring) != 0) return 13;

    lc_async_result r[4];
    lc_result w = lc_async_wait_ex(ring, r, 4);   /* reported, without waiting */
    if (w.error != LC_ERR_AGAIN || w.value != 0) return 14;
    uint32_t seen = 0;
    for (int i = 0; i < 10 && seen != 3; i++) {
        w = lc_async_wait_ex(ring, r, 4);         /* its wait gets past the filter */
        if (w.error != 0) return 15;
        for (int64_t j = 0; j < w.value; j++) seen |= 1u << (r[j].tag - 1);
    }
    if (seen != 3) return 16;

    if (!queue_nop(ring, 3) || !queue_nop(ring, 4)) return 17;
    lc_result f = lc_async_flush_ex(ring);
    if (f.error != LC_ERR_AGAIN || f.value != 0) return 18;
    f = lc_async_flush_ex(ring);                  /* refused again, and said so */
    if (f.error != LC_ERR_AGAIN) return 19;
    return 0;
}

static void test_async_ex_report_a_kept_error(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    if (!uring_fault_works()) TEST_SKIP("seccomp filters do not work here");
    TEST_ASSERT_EQ(in_child(kept_error, 3), 0);
}

/* A full CQ that nothing reaps: a flush returns at once, whether the kernel
 * queued the NOP behind the overflow or refused it with EBUSY, and every
 * completion arrives once reaped. */
static void test_async_flush_ex_on_a_full_cq_returns(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    lc_result_ptr rp = lc_async_ring_create(1);   /* SQ 1, CQ 2 */
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;

    for (uint64_t tag = 1; tag <= 2; tag++) {
        TEST_REQUIRE(queue_nop(ring, tag));
        TEST_REQUIRE_EQ(lc_async_flush_ex(ring).value, (int64_t)1);
    }
    for (uint64_t tag = 3; tag <= 4; tag++) {
        TEST_REQUIRE(queue_nop(ring, tag));
        int64_t start = lc_time_now_monotonic();
        lc_result f = lc_async_flush_ex(ring);
        TEST_ASSERT(lc_time_now_monotonic() - start < 10000000);   /* 10 ms */
        TEST_ASSERT((f.value == 1 && f.error == 0) || f.error == LC_ERR_BUSY);
    }
    TEST_ASSERT_EQ(drain(ring), (uint32_t)0xf);
    lc_async_ring_destroy(ring);
}

/* A signal ends lc_async_wait_ex's wait, with no error: a loop that waits
 * can then see what the handler did. */
static volatile int32_t alarms;
static void on_alarm(int signo) { (void)signo; alarms++; }

static void test_async_wait_ex_returns_on_a_signal(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;
    TEST_REQUIRE(lc_is_ok(lc_signal_handle(LC_SIGALRM, on_alarm)));

    alarms = 0;
    int64_t timer[4] = { 0, 0, 0, 20000 };   /* struct itimerval: 20 ms, once */
    TEST_REQUIRE(lc_syscall3(SYS_setitimer, UF_ITIMER_REAL, (int64_t)timer, 0) == 0);
    lc_async_result r[4];
    lc_result w = lc_async_wait_ex(ring, r, 4);   /* nothing in flight: only the signal ends it */
    TEST_ASSERT_EQ(alarms, 1);
    TEST_ASSERT_EQ(w.error, 0);
    TEST_ASSERT_EQ(w.value, (int64_t)0);

    TEST_ASSERT(lc_is_ok(lc_signal_reset(LC_SIGALRM)));
    lc_async_ring_destroy(ring);
}

/* lc_async_wait waits again after a signal, where lc_async_wait_ex returns:
 * a timeout of 100 ms is queued and a SIGALRM comes at 20 ms, so the wait
 * must return the timeout's completion, -ETIME, after it has expired. */
#define IORING_OP_TIMEOUT 11

static void test_async_wait_retries_a_signal(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;
    TEST_REQUIRE(lc_is_ok(lc_signal_handle(LC_SIGALRM, on_alarm)));

    static int64_t timeout[2] = { 0, 100000000 };   /* struct __kernel_timespec: 100 ms */
    TEST_REQUIRE(lc_is_ok(lc_async_submit_raw(ring, IORING_OP_TIMEOUT, -1, (uint64_t)(uintptr_t)timeout,
                                              1, 0, 0, 7)));
    alarms = 0;
    int64_t start = lc_time_now_monotonic();
    int64_t timer[4] = { 0, 0, 0, 20000 };   /* struct itimerval: 20 ms, once */
    TEST_REQUIRE(lc_syscall3(SYS_setitimer, UF_ITIMER_REAL, (int64_t)timer, 0) == 0);
    lc_async_result r[4] = {0};
    uint32_t n = lc_async_wait(ring, r, 4);
    int64_t waited = lc_time_now_monotonic() - start;

    TEST_ASSERT_EQ(alarms, 1);
    TEST_ASSERT_EQ(n, (uint32_t)1);
    TEST_ASSERT_EQ(r[0].tag, (uint64_t)7);
    TEST_ASSERT_EQ(r[0].result, -LC_ERR_TIME);
    TEST_ASSERT(waited >= 90000000);   /* the timeout's, not the signal's */
    TEST_ASSERT(lc_is_ok(lc_signal_reset(LC_SIGALRM)));
    lc_async_ring_destroy(ring);
}

/* The ring's fd is close-on-exec, as the kernel makes every io_uring fd:
 * the fd of /proc/self/fd that is anon_inode:[io_uring] after the create
 * and not before must have FD_CLOEXEC. */
#define UF_F_GETFD    1
#define UF_FD_CLOEXEC 1

static bool is_ring_fd(int64_t fd) {
    char path[32] = "/proc/self/fd/";
    size_t at = 14;
    char digits[20];
    size_t n = 0;
    do { digits[n++] = (char)('0' + fd % 10); fd /= 10; } while (fd > 0);
    while (n > 0) path[at++] = digits[--n];
    path[at] = 0;
    char target[64];
    lc_sysret len = lc_kernel_readlinkat(AT_FDCWD, path, target, sizeof target);
    return len > 0 && lc_string_equal(target, (size_t)len, "anon_inode:[io_uring]", 21);
}

static void test_async_ring_fd_close_on_exec(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    static bool before[1024];
    for (int64_t fd = 0; fd < 1024; fd++) before[fd] = is_ring_fd(fd);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    int32_t found = 0;
    for (int64_t fd = 0; fd < 1024; fd++) {
        if (before[fd] || !is_ring_fd(fd)) continue;
        found++;
        TEST_ASSERT((lc_syscall3(SYS_fcntl, fd, UF_F_GETFD, 0) & UF_FD_CLOEXEC) != 0);
    }
    TEST_ASSERT_EQ(found, 1);
    lc_async_ring_destroy(rp.value);
}

/* ===== A child of fork has no mapping of the ring =====
 *
 * lc_async_ring_create marks the ring's SQ, CQ and SQE mappings
 * MADV_DONTFORK, so a child of fork has none of them: /proc/self/maps lists
 * the parent's, each of the [io_uring] inode, and none in the child. The
 * child's lc_async_ring_destroy unmaps nothing: a page the child maps at the
 * address of the parent's first mapping, which MAP_FIXED_NOREPLACE gets
 * only where nothing is mapped, is still there after it. A child that uses
 * the ring, as lc_async_get_free_slots reads it, dies of SIGSEGV, where it
 * shared the parent's ring before, and is made not dumpable first, so that
 * no core is dumped. The parent's ring works on through both.
 */

#define DF_MAP_FIXED_NOREPLACE 0x100000   /* <linux/mman.h>, Linux 4.17 */
#define DF_PR_SET_DUMPABLE     4          /* <linux/prctl.h> */

/* The mappings of an io_uring in /proc/self/maps, and in *first the start
 * of the first, or -1 when it cannot be read. */
static int32_t ring_mappings(uintptr_t *first) {
    static char maps[1 << 16];
    lc_sysret fd = lc_kernel_open_file("/proc/self/maps", O_RDONLY, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, maps, sizeof maps);
    lc_kernel_close_file((int32_t)fd);
    if (n <= 0 || n == (lc_sysret)sizeof maps) return -1;
    int32_t count = 0;
    for (int64_t line = 0; line < n; ) {
        int64_t end = line;
        while (end < n && maps[end] != '\n') end++;
        bool ring = false;
        for (int64_t i = line; i + 10 <= end && !ring; i++)
            ring = lc_string_equal(maps + i, 10, "[io_uring]", 10);
        if (ring) {
            if (count == 0 && first) {
                uintptr_t start = 0;
                for (int64_t i = line; i < end && maps[i] != '-'; i++) {
                    char c = maps[i];
                    start = start * 16 + (uintptr_t)(c <= '9' ? c - '0' : c - 'a' + 10);
                }
                *first = start;
            }
            count++;
        }
        line = end + 1;
    }
    return count;
}

static lc_async_ring *forked_ring;
static uintptr_t forked_ring_first;

/* In the child: no mapping, and a destroy that unmaps nothing. */
static int32_t child_without_the_ring(void) {
    if (ring_mappings(NULL) != 0) return 10;
    size_t page = lc_runtime_page_size();
    void *at = (void *)forked_ring_first;
    void *mine = lc_kernel_map_memory(at, page, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS | DF_MAP_FIXED_NOREPLACE, -1, 0);
    if (mine != at) return 11;   /* the parent's mapping is there */
    *(volatile uint32_t *)mine = 0x5a5a5a5a;
    lc_async_ring_destroy(forked_ring);
    return *(volatile uint32_t *)mine == 0x5a5a5a5a ? 0 : 12;   /* or SIGSEGV */
}

/* In the child: the ring's memory is not there to read. */
static int32_t child_that_uses_the_ring(void) {
    (void)lc_kernel_prctl(DF_PR_SET_DUMPABLE, 0, 0, 0, 0);
    (void)lc_async_get_free_slots(forked_ring);
    return 20;
}

/* The wait status of body run in a child of fork. */
static int32_t forked_status(int32_t (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(body());
    int32_t status = -1;
    if (pid > 0) (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    return status;
}

static void test_async_ring_not_in_a_forked_child(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    TEST_REQUIRE_EQ(ring_mappings(NULL), 0);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    forked_ring = rp.value;
    int32_t mapped = ring_mappings(&forked_ring_first);
    TEST_ASSERT(mapped == 2 || mapped == 3);   /* SQ and CQ, one with IORING_FEAT_SINGLE_MMAP, and SQEs */

    TEST_ASSERT_EQ(forked_status(child_without_the_ring), 0);   /* 10 to 12 name the check */
    int32_t used = forked_status(child_that_uses_the_ring);
    TEST_ASSERT_EQ(used & 0x7f, LC_SIGSEGV);

    TEST_ASSERT_EQ(ring_mappings(NULL), mapped);
    TEST_REQUIRE(queue_nop(forked_ring, 7));
    lc_async_result r[4];
    lc_result w = lc_async_wait_ex(forked_ring, r, 4);
    TEST_ASSERT_EQ(w.error, 0);
    TEST_ASSERT_EQ(w.value, (int64_t)1);
    if (w.value == 1) TEST_ASSERT_EQ(r[0].tag, (uint64_t)7);
    lc_async_ring_destroy(forked_ring);
    TEST_ASSERT_EQ(ring_mappings(NULL), 0);
}

#ifdef LC_FAULTINJECT
#include <lightc/fault.h>

/* A ring whose mappings cannot all be marked MADV_DONTFORK is not made: a
 * fault rule fails the first madvise, the SQ ring's, and then the second,
 * the SQEs' or the CQ ring's, and lc_async_ring_create returns its errno,
 * with no mapping and no fd of the ring left. */
static void test_async_ring_not_made_unless_kept_from_children(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    for (uint32_t nth = 1; nth <= 2; nth++) {
        lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
        TEST_REQUIRE(probe >= 0);
        lc_kernel_close_file((int32_t)probe);
        lc_fault_rule rule = { .nr = SYS_madvise, .nth = nth, .count = 1, .error = LC_ERR_PERM };
        lc_result armed = lc_fault_arm(&rule);
        TEST_REQUIRE_OK(armed);
        lc_result_ptr rp = lc_async_ring_create(4);
        uint64_t hits = lc_fault_hits(armed.value);
        lc_fault_disarm(armed.value);
        TEST_ASSERT_EQ(rp.error, LC_ERR_PERM);
        TEST_ASSERT_EQ(hits, (uint64_t)1);
        if (lc_ptr_is_ok(rp)) lc_async_ring_destroy(rp.value);
        TEST_ASSERT_EQ(ring_mappings(NULL), 0);
        lc_sysret next = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
        TEST_ASSERT_EQ(next, probe);   /* the ring's fd was closed */
        if (next >= 0) lc_kernel_close_file((int32_t)next);
    }
}
#endif /* LC_FAULTINJECT */

/* ===== Errors and signals that lightio's loop once ran into =====
 *
 * The lightc half of two defects that tests/regress found through
 * lightio, whose programs check the loop's half. */

/* xm-wait-swallows-errors: lc_async_wait returned 0 on any error but
 * EINTR, and a loop that took 0 for "nothing completed yet" waited again,
 * at once, for ever: once a stray close took the ring's fd, every enter
 * failed with EBADF, and the loop spun at full CPU, told nothing.
 * lc_async_wait_ex reports each failed enter. Here a read is in flight, as
 * a loop's would be, when the ring's fd is closed, and each of several
 * waits must report EBADF at once, never value 0 with error 0. */
static void test_async_wait_ex_reports_each_failed_enter(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    int32_t fds[2];
    TEST_REQUIRE(lc_kernel_create_pipe(fds, O_CLOEXEC) >= 0);
    /* The ring's fd is the lowest free one when it is created. */
    lc_sysret probe = lc_kernel_open_file("/dev/null", O_RDONLY, 0);
    TEST_REQUIRE(probe >= 0);
    lc_kernel_close_file((int32_t)probe);
    lc_result_ptr rp = lc_async_ring_create(4);
    TEST_REQUIRE(lc_ptr_is_ok(rp));
    lc_async_ring *ring = rp.value;

    static char buf[16];   /* the read may outlive this frame, until the ring goes */
    TEST_REQUIRE_OK(lc_async_submit_read(ring, fds[0], buf, sizeof buf, 0, 1));
    lc_result f = lc_async_flush_ex(ring);
    TEST_ASSERT_EQ(f.value, (int64_t)1);
    TEST_ASSERT_EQ(f.error, 0);
    lc_kernel_close_file((int32_t)probe);   /* a stray close of the ring's fd */

    int64_t start = lc_time_now_monotonic();
    for (int i = 0; i < 5; i++) {
        lc_async_result r[4];
        lc_result w = lc_async_wait_ex(ring, r, 4);
        TEST_ASSERT_EQ(w.error, LC_ERR_BADF);   /* the defect: 0, nothing yet */
        TEST_ASSERT_EQ(w.value, (int64_t)0);
    }
    TEST_ASSERT(lc_time_now_monotonic() - start < 1000000000);
    lc_async_ring_destroy(ring);
    lc_kernel_close_file(fds[0]);
    lc_kernel_close_file(fds[1]);
}

/* NET-uring-sigpipe: a send through io_uring to a socket whose peer has
 * gone raised SIGPIPE, as write(2) does, and SIGPIPE's default action ends
 * the process: one client could end a server. lc_async_submit_send always
 * adds MSG_NOSIGNAL, so the send completes with -EPIPE instead. In a child,
 * with SIGPIPE's default action, the client sends a byte, shuts down its
 * sending side and closes with SO_LINGER 0: the FIN puts the server's end
 * in CLOSE_WAIT, where the reset makes a send fail with EPIPE, the error
 * that raises SIGPIPE. The child sends until a send completes with -EPIPE,
 * and must live: with the defect it dies of SIGPIPE, exit 141 here. */

#define NS_SO_LINGER 13   /* <asm-generic/socket.h>, both arches */

static int32_t send_to_a_reset_peer(void) {
    (void)lc_signal_reset(LC_SIGPIPE);
    lc_socket_address addr = lc_socket_address_create(127, 0, 0, 1, 0);
    lc_result l = lc_socket_listen_on(&addr, 1);
    if (lc_is_err(l)) return 10;
    lc_socket_address bound;
    uint32_t size = sizeof bound;
    if (lc_kernel_getsockname((int32_t)l.value, &bound, &size) < 0) return 11;
    lc_result c = lc_socket_connect_to(127, 0, 0, 1, lc_network_to_host_16(bound.port));
    if (lc_is_err(c)) return 12;
    lc_result a = lc_socket_accept_flags((int32_t)l.value, NULL, NULL, 0);
    if (lc_is_err(a)) return 13;
    int32_t client = (int32_t)c.value, server = (int32_t)a.value;

    (void)lc_socket_send(client, "x", 1);
    (void)lc_socket_shutdown(client, LC_SHUT_WRITE);          /* FIN: the server's end in CLOSE_WAIT */
    struct { int32_t onoff, seconds; } linger = { 1, 0 };     /* the close resets */
    (void)lc_socket_set_option(client, LC_SOL_SOCKET, NS_SO_LINGER, &linger, sizeof linger);
    lc_socket_close(client);
    lc_time_sleep_milliseconds(50);                            /* the FIN and the reset arrive */

    lc_result_ptr rp = lc_async_ring_create(4);
    if (lc_ptr_is_err(rp)) return 14;
    lc_async_ring *ring = rp.value;
    int32_t sent = 1;
    for (int i = 0; i < 100 && sent != -LC_ERR_PIPE; i++) {
        if (lc_is_err(lc_async_submit_send(ring, server, "response\n", 9, 0, 7))) return 15;
        if (lc_async_flush_ex(ring).error != 0) return 16;
        lc_async_result r[4];
        lc_result w = lc_async_wait_ex(ring, r, 4);
        if (w.error != 0) return 17;
        for (int64_t j = 0; j < w.value; j++)
            if (r[j].tag == 7) sent = r[j].result;
    }
    return sent == -LC_ERR_PIPE ? 0 : 18;
}

static void test_async_send_to_a_reset_peer_raises_no_sigpipe(void) {
    if (!io_uring_available) TEST_SKIP(NO_IO_URING);
    TEST_ASSERT_EQ(in_child(send_to_a_reset_peer, 5), 0);   /* the defect: 141, SIGPIPE */
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    lc_result_ptr probe = lc_async_ring_create(4);
    io_uring_available = lc_ptr_is_ok(probe);
    if (io_uring_available) lc_async_ring_destroy(probe.value);

    /* ring create/destroy */
    TEST_RUN(test_async_ring_create_destroy);

    /* submit read/write via pipe */
    TEST_RUN(test_async_submit_read_write);

    /* tag matching across multiple ops */
    TEST_RUN(test_async_tag_matching);

    /* peek with no pending ops */
    TEST_RUN(test_async_peek_empty);

    /* flush returns submitted count */
    TEST_RUN(test_async_flush_count);

    /* free slots decrease after submissions */
    TEST_RUN(test_async_free_slots);

    /* multi-cycle flush accounting (tail/pending bookkeeping) */
    TEST_RUN(test_async_multiflush_accounting);

    /* the _ex calls report what io_uring_enter did */
    TEST_RUN(test_async_flush_ex_and_wait_ex);
    TEST_RUN(test_async_ex_report_a_closed_ring);
    TEST_RUN(test_async_ex_report_a_kept_error);
    TEST_RUN(test_async_flush_ex_on_a_full_cq_returns);
    TEST_RUN(test_async_wait_ex_returns_on_a_signal);
    TEST_RUN(test_async_wait_retries_a_signal);
    TEST_RUN(test_async_ring_fd_close_on_exec);
    TEST_RUN(test_async_ring_not_in_a_forked_child);
    TEST_RUN(test_async_wait_ex_reports_each_failed_enter);
    TEST_RUN(test_async_send_to_a_reset_peer_raises_no_sigpipe);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_async_ring_not_made_unless_kept_from_children);
#endif

    return test_main();
}
