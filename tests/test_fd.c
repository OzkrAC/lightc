/*
 * test_fd.c — the descriptors of eventfd, signalfd and timerfd, and the
 * wrappers of tgkill and sigaltstack.
 *
 * Each module function that makes one of the three descriptors makes it
 * close-on-exec unless its INHERIT flag is given, and blocking unless its
 * NONBLOCK flag is: /proc/self/fdinfo shows the flags the kernel gave it.
 *
 * Some tests measure time. On a loaded machine a timer may expire late,
 * never early, so each checks only a lower bound of what took time.
 */

#include "test.h"
#include <lightc/event.h>
#include <lightc/format.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>

#define SI_TKILL     (-6)   /* the si_code of a signal tgkill sent (<asm-generic/siginfo.h>) */
#define ITIMER_REAL  0

#define MS  1000000LL       /* nanoseconds */

/* ===== /proc/self/fdinfo ===== */

static char fdinfo_text[4096];

/* The number after `key` at the start of a line of /proc/self/fdinfo/fd,
 * in base 8, 10 or 16, in *value; false when there is none. */
static bool fdinfo_field(int32_t fd, const char *key, uint32_t base, uint64_t *value) {
    char path[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/fdinfo/");
    lc_format_add_signed(&f, fd);
    lc_format_finish(&f);
    lc_sysret file = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (file < 0) return false;
    lc_sysret n = lc_kernel_read_all((int32_t)file, fdinfo_text, sizeof fdinfo_text);
    lc_kernel_close_file((int32_t)file);
    if (n <= 0) return false;

    size_t length = (size_t)n, key_length = lc_string_length(key);
    for (size_t i = 0; i + key_length <= length; i++) {
        if (i > 0 && fdinfo_text[i - 1] != '\n') continue;
        if (lc_bytes_compare(fdinfo_text + i, key, key_length) != 0) continue;
        size_t j = i + key_length;
        while (j < length && (fdinfo_text[j] == ' ' || fdinfo_text[j] == '\t')) j++;
        uint64_t number = 0;
        size_t digits = 0;
        for (; j < length; j++, digits++) {
            char c = fdinfo_text[j];
            uint32_t d = c >= '0' && c <= '9' ? (uint32_t)(c - '0')
                       : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a' + 10) : base;
            if (d >= base) break;
            number = number * base + d;
        }
        if (digits == 0) return false;
        *value = number;
        return true;
    }
    return false;
}

/* The flags fdinfo shows for fd have O_CLOEXEC just when cloexec is true,
 * and O_NONBLOCK just when nonblock is. */
static void check_flags(int32_t fd, bool cloexec, bool nonblock) {
    uint64_t flags = 0;
    TEST_REQUIRE(fdinfo_field(fd, "flags:", 8, &flags));
    TEST_ASSERT_EQ((flags & O_CLOEXEC) != 0, cloexec);
    TEST_ASSERT_EQ((flags & O_NONBLOCK) != 0, nonblock);
}

/* ===== Signal masks ===== */

static lc_signal_set set_of(int32_t a, int32_t b, int32_t c) {
    lc_signal_set set = lc_signal_set_empty();
    int32_t signals[] = { a, b, c };
    for (size_t i = 0; i < 3; i++)
        if (signals[i] != 0) (void)lc_signal_set_add(&set, signals[i]);
    return set;
}

/* Block set in this thread, and keep the mask before in *old. */
static bool block(lc_signal_set set, uint64_t *old) {
    return lc_kernel_set_signal_mask(LC_SIG_BLOCK, &set.bits, old) == 0;
}

/* Take every signal of set still pending, then put the mask old back, so
 * that none is left to take its default action once unblocked. */
static void drain_and_restore(lc_signal_set set, uint64_t old) {
    lc_result fd = lc_signal_fd_create(set, LC_SIGNAL_FD_NONBLOCK);
    if (lc_is_ok(fd)) {
        lc_signal_info info[4];
        while (lc_signal_fd_read((int32_t)fd.value, info, 4).value > 0) {}
        lc_kernel_close_file((int32_t)fd.value);
    }
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &old, NULL);
}

/* ===== eventfd ===== */

/* What is written to an eventfd reads back, summed, and the read empties it. */
static void test_event_fd_write_reads_back(void) {
    lc_result fd = lc_event_fd_create(0, 0);
    TEST_REQUIRE_OK(fd);
    int32_t e = (int32_t)fd.value;

    TEST_ASSERT_OK(lc_event_fd_write(e, 5));
    TEST_ASSERT_OK(lc_event_fd_write(e, 7));
    uint64_t count = 0;
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, (uint64_t)12);
    uint64_t left = 1;
    TEST_ASSERT(fdinfo_field(e, "eventfd-count:", 16, &left));
    TEST_ASSERT_EQ(left, (uint64_t)0);

    lc_kernel_close_file(e);
}

/* The counter starts at initial. A non-blocking read of 0 gives 0, the
 * counter stops at UINT64_MAX - 1, and UINT64_MAX is no amount. */
static void test_event_fd_initial_and_non_blocking(void) {
    lc_result fd = lc_event_fd_create(3, LC_EVENT_FD_NONBLOCK);
    TEST_REQUIRE_OK(fd);
    int32_t e = (int32_t)fd.value;

    uint64_t count = 99;
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, (uint64_t)3);
    count = 99;
    lc_result empty = lc_event_fd_read(e, &count);
    TEST_ASSERT_OK(empty);
    TEST_ASSERT_EQ(empty.value, 0);
    TEST_ASSERT_EQ(count, (uint64_t)0);

    TEST_ASSERT_OK(lc_event_fd_write(e, UINT64_MAX - 1));
    TEST_ASSERT_EQ(lc_event_fd_write(e, 1).error, LC_ERR_AGAIN);
    TEST_ASSERT_EQ(lc_event_fd_write(e, UINT64_MAX).error, LC_ERR_INVAL);
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, UINT64_MAX - 1);

    lc_kernel_close_file(e);
}

/* With LC_EVENT_FD_SEMAPHORE each read takes 1, and a NULL count only
 * takes. */
static void test_event_fd_semaphore(void) {
    lc_result fd = lc_event_fd_create(2, LC_EVENT_FD_SEMAPHORE | LC_EVENT_FD_NONBLOCK);
    TEST_REQUIRE_OK(fd);
    int32_t e = (int32_t)fd.value;

    uint64_t count = 0;
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, (uint64_t)1);
    TEST_ASSERT_OK(lc_event_fd_read(e, NULL));
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, (uint64_t)0);

    lc_kernel_close_file(e);
}

/* A blocking read waits for the write of another process. */
static void test_event_fd_read_waits_for_a_write(void) {
    lc_result fd = lc_event_fd_create(0, 0);
    TEST_REQUIRE_OK(fd);
    int32_t e = (int32_t)fd.value;

    lc_sysret child = lc_kernel_fork();
    if (child == 0) {
        lc_time_sleep_milliseconds(20);
        lc_kernel_exit(lc_is_ok(lc_event_fd_write(e, 9)) ? 0 : 1);
    }
    TEST_REQUIRE(child > 0);
    uint64_t count = 0;
    TEST_ASSERT_OK(lc_event_fd_read(e, &count));
    TEST_ASSERT_EQ(count, (uint64_t)9);
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)child, &status, 0);
    TEST_ASSERT_EQ(status, 0);

    lc_kernel_close_file(e);
}

/* A flag that is neither lightc's nor eventfd2's is the kernel's to refuse. */
static void test_event_fd_bad_flag(void) {
    TEST_ASSERT_EQ(lc_event_fd_create(0, 0x100).error, LC_ERR_INVAL);
}

/* ===== signalfd ===== */

/* A blocked SIGUSR1 that tgkill sends to this thread stays pending, and
 * the signalfd gives its record: tgkill's code, and this process as the
 * sender. */
static void test_signal_fd_tgkill_arrives(void) {
    lc_signal_set usr1 = set_of(LC_SIGUSR1, 0, 0);
    uint64_t old = 0;
    TEST_REQUIRE(block(usr1, &old));
    lc_result fd = lc_signal_fd_create(usr1, 0);
    TEST_ASSERT_OK(fd);

    int32_t pid = lc_kernel_get_process_id(), tid = lc_kernel_get_thread_id();
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, tid, LC_SIGUSR1), 0);

    lc_signal_info info = { 0 };
    lc_result r = lc_is_ok(fd) ? lc_signal_fd_read((int32_t)fd.value, &info, 1) : fd;
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);
    TEST_ASSERT_EQ(info.signal, (uint32_t)LC_SIGUSR1);
    TEST_ASSERT_EQ(info.code, SI_TKILL);
    TEST_ASSERT_EQ(info.pid, (uint32_t)pid);
    TEST_ASSERT_EQ(info.uid, lc_kernel_getuid());

    if (lc_is_ok(fd)) lc_kernel_close_file((int32_t)fd.value);
    drain_and_restore(usr1, old);
}

/* A read takes as many pending signals as it has room for, and the next
 * the rest; with none left a non-blocking one gives 0. fdinfo shows the
 * set the fd reads. */
static void test_signal_fd_reads_several(void) {
    lc_signal_set three = set_of(LC_SIGHUP, LC_SIGUSR1, SIGUSR2);
    uint64_t old = 0;
    TEST_REQUIRE(block(three, &old));
    lc_result fd = lc_signal_fd_create(three, LC_SIGNAL_FD_NONBLOCK);
    TEST_ASSERT_OK(fd);
    int32_t s = lc_is_ok(fd) ? (int32_t)fd.value : -1;

    uint64_t mask = 0;
    TEST_ASSERT(fdinfo_field(s, "sigmask:", 16, &mask));
    TEST_ASSERT_EQ(mask, three.bits);

    int32_t pid = lc_kernel_get_process_id(), tid = lc_kernel_get_thread_id();
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, tid, LC_SIGHUP), 0);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, tid, LC_SIGUSR1), 0);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, tid, SIGUSR2), 0);

    lc_signal_info info[4] = { 0 };
    lc_result first = lc_signal_fd_read(s, info, 2);
    TEST_ASSERT_OK(first);
    TEST_ASSERT_EQ(first.value, 2);
    lc_result second = lc_signal_fd_read(s, info + 2, 2);
    TEST_ASSERT_OK(second);
    TEST_ASSERT_EQ(second.value, 1);
    lc_result none = lc_signal_fd_read(s, info, 4);
    TEST_ASSERT_OK(none);
    TEST_ASSERT_EQ(none.value, 0);

    lc_signal_set got = lc_signal_set_empty();
    for (size_t i = 0; i < 3; i++) (void)lc_signal_set_add(&got, (int32_t)info[i].signal);
    TEST_ASSERT_EQ(got.bits, three.bits);

    TEST_ASSERT_EQ(lc_signal_fd_read(s, info, 0).error, LC_ERR_INVAL);
    if (s >= 0) lc_kernel_close_file(s);
    drain_and_restore(three, old);
}

/* ===== timerfd ===== */

/* A 20 ms timer, once: the read waits for it and gives one expiration, no
 * sooner than 20 ms after it was set. */
static void test_timer_fd_20ms_reads_one_expiration(void) {
    lc_result fd = lc_timer_fd_create(LC_CLOCK_MONOTONIC, 0);
    TEST_REQUIRE_OK(fd);
    int32_t t = (int32_t)fd.value;

    int64_t start = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    TEST_ASSERT_OK(lc_timer_fd_set(t, 20 * MS, 0, 0));
    lc_result r = lc_timer_fd_read(t);
    int64_t elapsed = lc_time_now_ns(LC_CLOCK_MONOTONIC) - start;
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);
    TEST_ASSERT(elapsed >= 20 * MS);

    lc_kernel_close_file(t);
}

/* A timer every 10 ms from 10 ms on has expired at least 5 times 55 ms
 * after it was set, and a read gives them all. */
static void test_timer_fd_periodic(void) {
    lc_result fd = lc_timer_fd_create(LC_CLOCK_MONOTONIC, LC_TIMER_FD_NONBLOCK);
    TEST_REQUIRE_OK(fd);
    int32_t t = (int32_t)fd.value;

    TEST_ASSERT_OK(lc_timer_fd_set(t, 10 * MS, 10 * MS, 0));
    lc_time_sleep_milliseconds(55);
    lc_result r = lc_timer_fd_read(t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT(r.value >= 5);

    lc_kernel_close_file(t);
}

/* With LC_TIMER_FD_ABSOLUTE the time is a deadline on the clock: the read
 * ends at it or after, and a deadline that has passed expires at once. */
static void test_timer_fd_absolute(void) {
    lc_result fd = lc_timer_fd_create(LC_CLOCK_MONOTONIC, 0);
    TEST_REQUIRE_OK(fd);
    int32_t t = (int32_t)fd.value;

    int64_t deadline = lc_time_now_ns(LC_CLOCK_MONOTONIC) + 20 * MS;
    TEST_ASSERT_OK(lc_timer_fd_set(t, deadline, 0, LC_TIMER_FD_ABSOLUTE));
    lc_result r = lc_timer_fd_read(t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);
    TEST_ASSERT(lc_time_now_ns(LC_CLOCK_MONOTONIC) >= deadline);

    TEST_ASSERT_OK(lc_timer_fd_set(t, 1, 0, LC_TIMER_FD_ABSOLUTE));
    r = lc_timer_fd_read(t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 1);

    lc_kernel_close_file(t);
}

/* A first time of 0 disarms the timer, and setting it again drops the
 * expirations not yet read. */
static void test_timer_fd_disarm_and_reset(void) {
    lc_result fd = lc_timer_fd_create(LC_CLOCK_MONOTONIC, LC_TIMER_FD_NONBLOCK);
    TEST_REQUIRE_OK(fd);
    int32_t t = (int32_t)fd.value;

    TEST_ASSERT_OK(lc_timer_fd_set(t, 1 * MS, 1 * MS, 0));
    TEST_ASSERT_OK(lc_timer_fd_set(t, 0, 1 * MS, 0));
    lc_time_sleep_milliseconds(5);
    lc_result r = lc_timer_fd_read(t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);

    TEST_ASSERT_OK(lc_timer_fd_set(t, 1 * MS, 0, 0));
    lc_time_sleep_milliseconds(5);
    TEST_ASSERT_OK(lc_timer_fd_set(t, 10000 * MS, 0, 0));
    r = lc_timer_fd_read(t);
    TEST_ASSERT_OK(r);
    TEST_ASSERT_EQ(r.value, 0);

    lc_kernel_close_file(t);
}

/* The two clocks lightc names: fdinfo shows each. Another clock, a
 * negative time and a flag that is no one's are refused. */
static void test_timer_fd_clocks_and_bad_arguments(void) {
    int32_t clocks[] = { LC_CLOCK_REALTIME, LC_CLOCK_MONOTONIC };
    for (size_t i = 0; i < 2; i++) {
        lc_result fd = lc_timer_fd_create(clocks[i], 0);
        TEST_ASSERT_OK(fd);
        if (lc_is_err(fd)) continue;
        uint64_t clock = 99;
        TEST_ASSERT(fdinfo_field((int32_t)fd.value, "clockid:", 10, &clock));
        TEST_ASSERT_EQ(clock, (uint64_t)clocks[i]);
        TEST_ASSERT_EQ(lc_timer_fd_set((int32_t)fd.value, -1, 0, 0).error, LC_ERR_INVAL);
        TEST_ASSERT_EQ(lc_timer_fd_set((int32_t)fd.value, 1 * MS, -1, 0).error, LC_ERR_INVAL);
        lc_kernel_close_file((int32_t)fd.value);
    }
    TEST_ASSERT_EQ(lc_timer_fd_create(12345, 0).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_timer_fd_create(LC_CLOCK_MONOTONIC, 0x100).error, LC_ERR_INVAL);
}

/* ===== Close-on-exec and non-blocking, for all three ===== */

static lc_result make_event_fd(int32_t flags)  { return lc_event_fd_create(0, flags); }
static lc_result make_signal_fd(int32_t flags) { return lc_signal_fd_create(set_of(SIGUSR2, 0, 0), flags); }
static lc_result make_timer_fd(int32_t flags)  { return lc_timer_fd_create(LC_CLOCK_MONOTONIC, flags); }

/* make's fd with no flags, with nonblock, with inherit and with both has
 * the flags they ask for: close-on-exec unless inherit. */
static void check_fd_flags(lc_result (*make)(int32_t), int32_t nonblock, int32_t inherit) {
    int32_t asks[] = { 0, nonblock, inherit, nonblock | inherit };
    for (size_t i = 0; i < 4; i++) {
        lc_result fd = make(asks[i]);
        TEST_ASSERT_OK(fd);
        if (lc_is_err(fd)) continue;
        check_flags((int32_t)fd.value, (asks[i] & inherit) == 0, (asks[i] & nonblock) != 0);
        lc_kernel_close_file((int32_t)fd.value);
    }
}

/* /proc/self/fdinfo shows O_CLOEXEC on the fd of each of the three, and
 * none with its INHERIT flag, and O_NONBLOCK only with its NONBLOCK flag. */
static void test_fds_close_on_exec_unless_inherit(void) {
    check_fd_flags(make_event_fd, LC_EVENT_FD_NONBLOCK, LC_EVENT_FD_INHERIT);
    check_fd_flags(make_signal_fd, LC_SIGNAL_FD_NONBLOCK, LC_SIGNAL_FD_INHERIT);
    check_fd_flags(make_timer_fd, LC_TIMER_FD_NONBLOCK, LC_TIMER_FD_INHERIT);
}

/* ===== A handled signal ends each wait with LC_ERR_INTR ===== */

static volatile int32_t alarms;
static int32_t wait_fd;
static void (*make_ready)(void);
static int32_t self_pid, self_tid;

/* What waits on wait_fd, and what then ends that wait. */
static lc_result event_read(void)  { return lc_event_fd_read(wait_fd, NULL); }
static lc_result event_write(void) { return lc_event_fd_write(wait_fd, 1); }
static lc_result signal_read(void) { lc_signal_info info; return lc_signal_fd_read(wait_fd, &info, 1); }
static lc_result timer_read(void)  { return lc_timer_fd_read(wait_fd); }
static void event_has_count(void)   { (void)lc_event_fd_write(wait_fd, 1); }
static void event_has_room(void)    { (void)lc_event_fd_read(wait_fd, NULL); }
static void signal_is_pending(void) { (void)lc_kernel_send_thread_signal(self_pid, self_tid, SIGUSR2); }
static void timer_has_expired(void) { (void)lc_timer_fd_set(wait_fd, 1, 0, 0); }

/* SIGALRM every 20 ms until the wait ends: one that comes before the call
 * waits leaves the next to end the wait. After 2 s the handler ends the
 * wait itself, so a call that waits on after a signal then succeeds, which
 * fails the test, instead of hanging it. */
static void count_alarm(int signo) {
    (void)signo;
    if (++alarms == 100) make_ready();
}

static void periodic_alarm(int64_t ms) {
    int64_t timer[4] = { 0, ms * 1000, 0, ms * 1000 };   /* struct itimerval */
    (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)timer, 0);
}

/* wait, a call on fd that waits, ends with LC_ERR_INTR when a SIGALRM
 * comes; then, after ready, it succeeds at once. ready comes after the
 * handler's too, which the first call may have used, so the second never
 * waits. */
static void check_interrupted(int32_t fd, lc_result (*wait)(void), void (*ready)(void)) {
    wait_fd = fd;
    make_ready = ready;
    alarms = 0;
    periodic_alarm(20);
    lc_result r = wait();
    periodic_alarm(0);
    TEST_ASSERT_EQ(r.error, LC_ERR_INTR);
    TEST_ASSERT(alarms >= 1 && alarms < 100);
    ready();
    TEST_ASSERT_OK(wait());
}

/* lightc's handlers have no SA_RESTART, so a handled signal ends a read
 * that waits, and a write to a full event counter, and the caller decides
 * whether to wait again. The handler that ends the wait calls the
 * functions of the three fds, as a signal handler may. */
static void test_waits_end_with_intr(void) {
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGALRM, count_alarm));
    self_pid = lc_kernel_get_process_id();
    self_tid = lc_kernel_get_thread_id();

    lc_result e = lc_event_fd_create(0, 0);
    TEST_ASSERT_OK(e);
    if (lc_is_ok(e)) {
        check_interrupted((int32_t)e.value, event_read, event_has_count);
        TEST_ASSERT_OK(lc_event_fd_write((int32_t)e.value, UINT64_MAX - 1));
        check_interrupted((int32_t)e.value, event_write, event_has_room);
        lc_kernel_close_file((int32_t)e.value);
    }

    lc_signal_set usr2 = set_of(SIGUSR2, 0, 0);
    uint64_t old = 0;
    TEST_ASSERT(block(usr2, &old));
    lc_result s = lc_signal_fd_create(usr2, 0);
    TEST_ASSERT_OK(s);
    if (lc_is_ok(s)) {
        check_interrupted((int32_t)s.value, signal_read, signal_is_pending);
        lc_kernel_close_file((int32_t)s.value);
    }
    drain_and_restore(usr2, old);

    lc_result t = lc_timer_fd_create(LC_CLOCK_MONOTONIC, 0);
    TEST_ASSERT_OK(t);
    if (lc_is_ok(t)) {
        check_interrupted((int32_t)t.value, timer_read, timer_has_expired);
        lc_kernel_close_file((int32_t)t.value);
    }

    TEST_ASSERT_OK(lc_signal_reset(LC_SIGALRM));
}

/* ===== tgkill and sigaltstack ===== */

/* Signal 0 checks that a thread is there: this one is, a thread of
 * another process is not one of this process's, and ids of 0 or less are
 * refused. */
static void test_send_thread_signal_checks_the_thread(void) {
    int32_t pid = lc_kernel_get_process_id(), tid = lc_kernel_get_thread_id();
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, tid, 0), 0);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, -1, 0), -(lc_sysret)LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(0, tid, 0), -(lc_sysret)LC_ERR_INVAL);

    lc_sysret child = lc_kernel_fork();
    if (child == 0) {
        lc_time_sleep_milliseconds(10000);
        lc_kernel_exit(0);
    }
    TEST_REQUIRE(child > 0);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal(pid, (int32_t)child, 0), -(lc_sysret)LC_ERR_SRCH);
    TEST_ASSERT_EQ(lc_kernel_send_thread_signal((int32_t)child, (int32_t)child, 0), 0);
    (void)lc_kernel_send_signal((int32_t)child, SIGKILL);
    (void)lc_kernel_wait_for_child((int32_t)child, NULL, 0);
}

#define ALT_STACK_SIZE 65536

static lc_signal_stack thread_saw;
static lc_sysret thread_read;

static int32_t read_signal_stack(void *arg) {
    (void)arg;
    thread_read = lc_kernel_set_signal_stack(NULL, &thread_saw);
    return 0;
}

/* An alternate stack reads back as it was set, one too small is refused,
 * SS_DISABLE takes it away, and a thread of lc_thread_create starts with
 * one of its own, in its stack's mapping, not its creator's: a CLONE_VM
 * clone starts with none, and the thread sets its own. */
static void test_signal_stack_set_and_read_back(void) {
    lc_signal_stack before;
    TEST_REQUIRE_EQ(lc_kernel_set_signal_stack(NULL, &before), 0);
    void *base = lc_kernel_map_memory(NULL, ALT_STACK_SIZE, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(base != MAP_FAILED);

    lc_signal_stack stack = { .base = base, .flags = 0, .size = ALT_STACK_SIZE };
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(&stack, NULL), 0);
    lc_signal_stack now = { 0 };
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(NULL, &now), 0);
    TEST_ASSERT_EQ(now.base, base);
    TEST_ASSERT_EQ(now.size, (size_t)ALT_STACK_SIZE);
    TEST_ASSERT_EQ(now.flags, 0);

    lc_thread thread;
    TEST_ASSERT_OK(lc_thread_create(&thread, read_signal_stack, NULL));
    uintptr_t mapping = (uintptr_t)thread.stack_base, mapping_end = mapping + thread.stack_size;
    lc_thread_join(&thread);
    TEST_ASSERT_EQ(thread_read, 0);
    TEST_ASSERT_EQ(thread_saw.flags, 0);
    TEST_ASSERT((uintptr_t)thread_saw.base > mapping);
    TEST_ASSERT((uintptr_t)thread_saw.base + thread_saw.size < mapping_end);

    lc_signal_stack small = { .base = base, .flags = 0, .size = 1024 };
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(&small, NULL), -(lc_sysret)LC_ERR_NOMEM);

    lc_signal_stack off = { .base = NULL, .flags = SS_DISABLE, .size = 0 };
    lc_signal_stack was = { 0 };
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(&off, &was), 0);
    TEST_ASSERT_EQ(was.base, base);
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(NULL, &now), 0);
    TEST_ASSERT_EQ(now.flags, SS_DISABLE);

    if ((before.flags & SS_DISABLE) == 0) (void)lc_kernel_set_signal_stack(&before, NULL);
    (void)lc_kernel_unmap_memory(base, ALT_STACK_SIZE);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    TEST_RUN(test_event_fd_write_reads_back);
    TEST_RUN(test_event_fd_initial_and_non_blocking);
    TEST_RUN(test_event_fd_semaphore);
    TEST_RUN(test_event_fd_read_waits_for_a_write);
    TEST_RUN(test_event_fd_bad_flag);

    TEST_RUN(test_signal_fd_tgkill_arrives);
    TEST_RUN(test_signal_fd_reads_several);

    TEST_RUN(test_timer_fd_20ms_reads_one_expiration);
    TEST_RUN(test_timer_fd_periodic);
    TEST_RUN(test_timer_fd_absolute);
    TEST_RUN(test_timer_fd_disarm_and_reset);
    TEST_RUN(test_timer_fd_clocks_and_bad_arguments);

    TEST_RUN(test_fds_close_on_exec_unless_inherit);
    TEST_RUN(test_waits_end_with_intr);

    TEST_RUN(test_send_thread_signal_checks_the_thread);
    TEST_RUN(test_signal_stack_set_and_read_back);

    return test_main();
}
