/*
 * test_random — lc_random_bytes and lc_random_hex of <lightc/random.h>, and
 * lc_kernel_get_random beneath them.
 *
 * The statistics. In 1 MiB of uniform random bytes the count of each of the
 * 256 byte values is binomial, of n = 2^20 and p = 1/256: 4096 on average,
 * with a standard deviation of sqrt(n p (1 - p)) = 63.87. The tests allow
 * each value 3649 to 4543 times, seven standard deviations either side of
 * 4096. A uniform source falls outside that for a given value with a chance
 * of 3.3e-12, by the binomial's exact tails (4.8e-13 below, 2.9e-12 above),
 * so for any of the 256 with a chance below 8.6e-10 a MiB. The 64 Ki hex
 * digits of test_hex_digits_are_uniform hold each of the 16 digits 4096
 * times on average, with a standard deviation of 61.97, and are allowed
 * 3663 to 4529 of each, seven of them either side too: a chance below
 * 5.5e-11. So the two MiB and the digits fail a correct lightc with a chance
 * below 1.8e-9 a run of the suite. A byte value 11% more or less likely
 * than 1/256 fails them about half the time, and one 20% off nearly always.
 *
 * The refusal tests stand a seccomp filter in for a sandbox that refuses
 * getrandom, as test_probe does for a kernel without a feature: in a child
 * forked for it, a filter answers getrandom with EPERM, ENOSYS or errno 0,
 * allows exit and exit_group, and kills the process on any other call, so
 * a fallback to a file or a clock would kill it. qemu-user runs no guest's
 * seccomp filter, so there those three skip, as ci/qemu-skips.txt counts.
 */

#include "test.h"
#include <lightc/memory.h>
#include <lightc/random.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#ifdef LC_FAULTINJECT
#include <lightc/fault.h>
#endif

/* --- seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them --- */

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

/* struct itimerval: the interval, then the time to the first signal. */
typedef struct {
    int64_t interval_seconds;
    int64_t interval_microseconds;
    int64_t value_seconds;
    int64_t value_microseconds;
} test_itimerval;

/* --- Helpers --- */

#define MIB          ((size_t)1 << 20)
#define BIG          (64 * MIB)
#define LOW_BOUND    3649u     /* 4096 - 7 * 63.87, rounded in */
#define HIGH_BOUND   4543u     /* 4096 + 7 * 63.87, rounded in */

static uint8_t *map(size_t size) {
    void *p = lc_kernel_map_memory(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

/* The aligned 64-byte blocks of buf, whose size is a multiple of 64, that
 * are all zero: a block of random bytes is with a chance of 2^-512. */
static size_t zero_blocks(const uint8_t *buf, size_t size) {
    const uint64_t *words = (const uint64_t *)(const void *)buf;
    size_t zero = 0;
    for (size_t b = 0; b < size / 64; b++) {
        const uint64_t *w = words + 8 * b;
        if ((w[0] | w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]) == 0) zero++;
    }
    return zero;
}

/* Checks that each byte value is counted LOW_BOUND to HIGH_BOUND times in
 * the MiB at buf, and prints the fewest and the most. */
static void check_byte_counts(const uint8_t *buf) {
    uint32_t counts[256] = { 0 };
    for (size_t i = 0; i < MIB; i++) counts[buf[i]]++;
    uint32_t fewest = UINT32_MAX, most = 0, outside = 0;
    for (size_t v = 0; v < 256; v++) {
        if (counts[v] < fewest) fewest = counts[v];
        if (counts[v] > most) most = counts[v];
        if (counts[v] < LOW_BOUND || counts[v] > HIGH_BOUND) {
            _test_print_text("  byte value ");
            lc_print_unsigned(TEST_FD, v);
            _test_print_text(" came ");
            lc_print_unsigned(TEST_FD, counts[v]);
            _test_print_text(" times\n");
            outside++;
        }
    }
    _test_print_text("  each byte value came ");
    lc_print_unsigned(TEST_FD, fewest);
    _test_print_text(" to ");
    lc_print_unsigned(TEST_FD, most);
    _test_print_text(" times\n");
    TEST_ASSERT_EQ(outside, 0u);
}

static void print_ms(const char *what, int64_t ms) {
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(" in ");
    lc_print_signed(TEST_FD, ms);
    _test_print_text(" ms\n");
}

/* --- lc_kernel_get_random --- */

/* The pool of a running system is ready, so 32 bytes come whole with each
 * flag, and the kernel refuses a flag it does not know. */
static void test_kernel_get_random_flags(void) {
    uint8_t buf[32];
    TEST_ASSERT_EQ(lc_kernel_get_random(buf, sizeof buf, 0), (lc_sysret)sizeof buf);
    TEST_ASSERT_EQ(lc_kernel_get_random(buf, sizeof buf, LC_GRND_NONBLOCK), (lc_sysret)sizeof buf);
    TEST_ASSERT_EQ(lc_kernel_get_random(buf, sizeof buf, LC_GRND_INSECURE), (lc_sysret)sizeof buf);
    TEST_ASSERT_EQ(lc_kernel_get_random(buf, sizeof buf, 0x80), (lc_sysret)-LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_kernel_get_random(buf, 0, 0), (lc_sysret)0);
}

/* --- lc_random_bytes --- */

static void test_two_draws_differ(void) {
    uint8_t a[32] = { 0 }, b[32] = { 0 }, zero[32] = { 0 };
    TEST_REQUIRE_OK(lc_random_bytes(a, sizeof a));
    TEST_REQUIRE_OK(lc_random_bytes(b, sizeof b));
    TEST_ASSERT(lc_bytes_compare(a, b, sizeof a) != 0);
    TEST_ASSERT(lc_bytes_compare(a, zero, sizeof a) != 0);
}

static void test_one_call_has_every_byte_value_within_7_sd(void) {
    uint8_t *buf = map(MIB);
    TEST_REQUIRE(buf != NULL);
    lc_result r = lc_random_bytes(buf, MIB);
    TEST_REQUIRE_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 0);
    check_byte_counts(buf);
}

/* The pieces take each size from 1 to 4097 in turn, in the order of a
 * stride of 1031, which is prime to 4097, until the MiB is full. */
static void test_pieces_have_every_byte_value_within_7_sd(void) {
    uint8_t *buf = map(MIB + 64);
    TEST_REQUIRE(buf != NULL);
    lc_bytes_fill(buf + MIB, 0x5a, 64);
    size_t at = 0, pieces = 0, smallest = 4097, failed = 0;
    for (uint64_t i = 0; at < MIB; i++) {
        size_t size = 1 + (size_t)(i * 1031 % 4097);
        if (size > MIB - at) size = MIB - at;
        if (size < smallest) smallest = size;
        if (lc_random_bytes(buf + at, size).error != 0) failed++;
        at += size;
        pieces++;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, pieces);
    _test_print_text(" pieces, the smallest ");
    lc_print_unsigned(TEST_FD, smallest);
    _test_print_text(" bytes\n");
    TEST_ASSERT_EQ(failed, (size_t)0);
    check_byte_counts(buf);
    size_t guard_changed = 0;
    for (size_t i = 0; i < 64; i++) guard_changed += buf[MIB + i] != 0x5a;
    TEST_ASSERT_EQ(guard_changed, (size_t)0);
}

/* Each length is drawn 8 times into zeroed bytes and the draws or'd
 * together: a byte that was written stays 0 in all 8 with a chance of
 * 2^-64, so one still 0 was never written. The 64 bytes past each draw
 * must keep what they held. The lengths are those of the kernel's paths:
 * up to 32 bytes, its one block, its blocks of 64, and the pages it checks
 * for signals between. */
static void test_each_length_fills_exactly(void) {
    static uint8_t one[8193 + 64], seen[8193];
    size_t unfilled = 0, overrun = 0, failed = 0, lengths = 0;
    for (size_t len = 0; len <= 8193; len++) {
        if (len > 128 && len < 4032) len = 4032;
        if (len > 4160 && len < 8190) len = 8190;
        lengths++;
        lc_bytes_fill(seen, 0, len);
        for (int k = 0; k < 8; k++) {
            lc_bytes_fill(one, 0, len);
            lc_bytes_fill(one + len, 0x5a, 64);
            lc_result r = lc_random_bytes(one, len);
            if (r.error != 0 || r.value != 0) failed++;
            for (size_t i = 0; i < 64; i++) overrun += one[len + i] != 0x5a;
            for (size_t i = 0; i < len; i++) seen[i] |= one[i];
        }
        for (size_t i = 0; i < len; i++) unfilled += seen[i] == 0;
    }
    _test_print_text("  ");
    lc_print_unsigned(TEST_FD, lengths);
    _test_print_text(" lengths, 8 draws each\n");
    TEST_ASSERT_EQ(failed, (size_t)0);
    TEST_ASSERT_EQ(unfilled, (size_t)0);
    TEST_ASSERT_EQ(overrun, (size_t)0);
}

/* len 0 is done before any call, so buf may be NULL; a NULL buf with a
 * length is the kernel's EFAULT. */
static void test_zero_length_and_null_buffer(void) {
    uint8_t buf[4] = { 0 };
    lc_result r = lc_random_bytes(NULL, 0);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_OK(lc_random_bytes(buf, 0));
    TEST_ASSERT_EQ(lc_random_bytes(NULL, 16).error, LC_ERR_FAULT);
}

/* A buffer whose second page cannot be written: the kernel writes the
 * first and returns short, then the call at the second page fails, and
 * lc_random_bytes returns that error. (Linux 5.10 and qemu-user fail the
 * first call already.) */
static void test_unwritable_page_gives_fault(void) {
    size_t page = lc_runtime_page_size();
    uint8_t *buf = map(2 * page);
    TEST_REQUIRE(buf != NULL);
    TEST_REQUIRE_EQ(lc_kernel_protect_memory(buf + page, page, PROT_READ), 0);
    lc_result r = lc_random_bytes(buf, 2 * page);
    TEST_ASSERT_EQ(r.error, LC_ERR_FAULT);
    TEST_ASSERT_EQ(r.value, 0);
    _test_print_text(zero_blocks(buf, page) == 0 ? "  the first page was written\n"
                                                 : "  the first page was not written\n");
}

static void test_64_mib_comes_back_whole(void) {
    uint8_t *buf = map(BIG);
    TEST_REQUIRE(buf != NULL);
    int64_t start = lc_time_start_timer();
    lc_result r = lc_random_bytes(buf, BIG);
    print_ms("64 MiB drawn", lc_time_elapsed_milliseconds(start));
    TEST_REQUIRE_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT_EQ(zero_blocks(buf, BIG), (size_t)0);
}

/* --- SIGALRM every millisecond --- */

static volatile int32_t alarms;
static volatile int32_t handler_failures;

/* Counts the signal, and draws 16 bytes of its own: lc_random_bytes keeps
 * no state, so a handler may call it while the code it interrupts is in
 * it. 16 bytes come whole from one call, and no signal ends it. */
static void on_alarm(int signo) {
    (void)signo;
    alarms = alarms + 1;
    uint8_t mine[16];
    if (lc_random_bytes(mine, sizeof mine).error != 0) handler_failures = handler_failures + 1;
}

/* SIGALRM every period_us microseconds, or none for 0. */
static lc_sysret set_timer(int64_t period_us) {
    test_itimerval timer = { 0, period_us, 0, period_us };
    return lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)&timer, 0);
}

/* lc_signal_handle installs the handler without SA_RESTART, so a signal
 * that came before a call wrote anything would end it with EINTR. First the
 * raw calls, to show that the signals make them short: on 6.x a call
 * returns at the end of the first page after a signal is pending, and on
 * 5.10 at its cap if not before, so 64 MiB takes more than one either way.
 * Then lc_random_bytes must fill the whole 64 MiB under the same signals. */
static void test_64_mib_under_sigalrm_every_ms(void) {
    uint8_t *buf = map(BIG);
    TEST_REQUIRE(buf != NULL);
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGALRM, on_alarm));

    size_t done = 0, calls = 0, short_calls = 0, eintr = 0;
    TEST_REQUIRE_EQ(set_timer(1000), 0);
    while (done < BIG) {
        lc_sysret n = lc_kernel_get_random(buf + done, BIG - done, 0);
        if (n == -LC_ERR_INTR) {
            eintr++;
            continue;
        }
        if (n <= 0) break;
        calls++;
        if ((size_t)n < BIG - done) short_calls++;
        done += (size_t)n;
    }
    (void)set_timer(0);
    _test_print_text("  the raw calls: ");
    lc_print_unsigned(TEST_FD, calls);
    _test_print_text(" calls, ");
    lc_print_unsigned(TEST_FD, short_calls);
    _test_print_text(" short, ");
    lc_print_unsigned(TEST_FD, eintr);
    _test_print_text(" EINTR\n");
    TEST_REQUIRE_EQ(done, BIG);
    TEST_ASSERT(short_calls > 0);

    TEST_REQUIRE_EQ(lc_kernel_unmap_memory(buf, BIG), 0);
    buf = map(BIG);
    TEST_REQUIRE(buf != NULL);
    alarms = 0;
    handler_failures = 0;
    TEST_REQUIRE_EQ(set_timer(1000), 0);
    int64_t start = lc_time_start_timer();
    lc_result r = lc_random_bytes(buf, BIG);
    int64_t ms = lc_time_elapsed_milliseconds(start);
    (void)set_timer(0);
    int32_t seen = alarms;
    print_ms("64 MiB drawn", ms);
    _test_print_text("  under ");
    lc_print_signed(TEST_FD, seen);
    _test_print_text(" signals\n");
    TEST_REQUIRE_EQ(r.error, 0);
    TEST_ASSERT_EQ(r.value, 0);
    TEST_ASSERT(seen > 0);
    TEST_ASSERT_EQ(handler_failures, 0);
    TEST_ASSERT_EQ(zero_blocks(buf, BIG), (size_t)0);
}

/* --- lc_random_hex --- */

static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

/* Every size from 0 to 300, and about a page: each of the size bytes is a
 * digit, and the 16 bytes after them are as they were. */
static void test_hex_each_size(void) {
    static char buf[4097 + 16];
    size_t not_digits = 0, overrun = 0, failed = 0;
    for (size_t size = 0; size <= 4097; size++) {
        if (size > 300 && size < 4095) size = 4095;
        lc_bytes_fill(buf, 'x', size + 16);
        lc_result r = lc_random_hex(buf, size);
        if (r.error != 0 || r.value != 0) failed++;
        for (size_t i = 0; i < size; i++) not_digits += !is_hex_digit(buf[i]);
        for (size_t i = size; i < size + 16; i++) overrun += buf[i] != 'x';
    }
    TEST_ASSERT_EQ(failed, (size_t)0);
    TEST_ASSERT_EQ(not_digits, (size_t)0);
    TEST_ASSERT_EQ(overrun, (size_t)0);
}

/* 65536 digits, drawn in pieces of 1 to 97 digits, odd sizes among them,
 * whose last digit is the high bits of a byte alone: each of the 16
 * digits comes 3663 to 4529 times, seven standard deviations of 61.97
 * either side of 4096. */
static void test_hex_digits_are_uniform(void) {
    static char buf[65536];
    size_t at = 0, failed = 0;
    for (size_t size = 1; at < sizeof buf; size = size % 97 + 1) {
        if (size > sizeof buf - at) size = sizeof buf - at;
        if (lc_random_hex(buf + at, size).error != 0) failed++;
        at += size;
    }
    TEST_ASSERT_EQ(failed, (size_t)0);
    uint32_t counts[16] = { 0 }, not_digits = 0;
    for (size_t i = 0; i < sizeof buf; i++) {
        char c = buf[i];
        if (c >= '0' && c <= '9') counts[c - '0']++;
        else if (c >= 'a' && c <= 'f') counts[10 + c - 'a']++;
        else not_digits++;
    }
    TEST_ASSERT_EQ(not_digits, 0u);
    uint32_t fewest = UINT32_MAX, most = 0, outside = 0;
    for (size_t d = 0; d < 16; d++) {
        if (counts[d] < fewest) fewest = counts[d];
        if (counts[d] > most) most = counts[d];
        if (counts[d] < 3663 || counts[d] > 4529) outside++;
    }
    _test_print_text("  each digit came ");
    lc_print_unsigned(TEST_FD, fewest);
    _test_print_text(" to ");
    lc_print_unsigned(TEST_FD, most);
    _test_print_text(" times\n");
    TEST_ASSERT_EQ(outside, 0u);
}

/* lightbox's random_hex(out, 6), a run box's name: 12 digits, which the
 * caller ends with a NUL. */
static void test_hex_as_lightbox_draws_a_name(void) {
    char name[13];
    lc_bytes_fill(name, 'x', sizeof name);
    TEST_REQUIRE_OK(lc_random_hex(name, 12));
    name[12] = '\0';
    TEST_ASSERT_EQ(lc_string_length(name), (size_t)12);
    for (size_t i = 0; i < 12; i++) TEST_ASSERT(is_hex_digit(name[i]));
    TEST_ASSERT_OK(lc_random_hex(NULL, 0));
    TEST_ASSERT_EQ(lc_random_hex(NULL, 2).error, LC_ERR_FAULT);
}

/* --- Under a seccomp filter that refuses getrandom --- */

#define CHILD_SECONDS 5

/* What the child under the filter found, on a page it shares with the test. */
typedef struct {
    int32_t filtered;      /* the filter is in place */
    int32_t empty_bytes;   /* lc_random_bytes(NULL, 0)'s error */
    int32_t empty_hex;     /* lc_random_hex(NULL, 0)'s error */
    int32_t bytes_error;
    int64_t bytes_value;
    int32_t bytes_untouched;
    int32_t hex_error;
    int32_t hex_untouched;
    int64_t raw;           /* lc_kernel_get_random's return */
    int32_t done;
} refusal_report;

static volatile refusal_report *report;
static int32_t refusal_errno;

/* Runs body() in a forked child, under a watchdog of CHILD_SECONDS.
 * Returns the child's exit status, or 128 plus the signal that killed it:
 * 159 is SIGSYS, from the filter, and 142 the watchdog's SIGALRM. -1 if
 * the fork failed. */
static int32_t in_child(void (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        int64_t watchdog[4] = { 0, 0, CHILD_SECONDS, 0 };   /* struct itimerval, once */
        (void)lc_syscall3(SYS_setitimer, ITIMER_REAL, (int64_t)watchdog, 0);
        body();
        lc_kernel_exit(0);
    }
    if (pid < 0) return -1;
    int32_t status = 0;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    return (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 0xff;
}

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
    return in_child(install_allow_all) == 0;
}

/* Answers getrandom with refusal_errno, allows exit and exit_group, and
 * kills the process on any other call. The offsets are those of struct
 * seccomp_data: nr at 0, arch at 4. Then draws with each function, and
 * reports what each did on the shared page, which takes no system call. */
static void refused_body(void) {
    const bpf_insn filter[] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
        { BPF_LD_W_ABS, 0, 0, 0 },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_getrandom },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | (uint32_t)refusal_errno },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_exit_group },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_JEQ_K, 0, 1, (uint32_t)SYS_exit },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL_PROCESS },
    };
    bpf_program program = { (uint16_t)(sizeof filter / sizeof filter[0]), filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) lc_kernel_exit(3);
    if (lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, &program) != 0) lc_kernel_exit(3);
    report->filtered = 1;

    report->empty_bytes = lc_random_bytes(NULL, 0).error;
    report->empty_hex = lc_random_hex(NULL, 0).error;

    uint8_t bytes[64] = { 0 };
    lc_result r = lc_random_bytes(bytes, sizeof bytes);
    report->bytes_error = r.error;
    report->bytes_value = r.value;
    uint8_t any = 0;
    for (size_t i = 0; i < sizeof bytes; i++) any |= bytes[i];
    report->bytes_untouched = any == 0;

    char hex[16];
    for (size_t i = 0; i < sizeof hex; i++) hex[i] = 'x';
    report->hex_error = lc_random_hex(hex, sizeof hex).error;
    bool untouched = true;
    for (size_t i = 0; i < sizeof hex; i++) untouched = untouched && hex[i] == 'x';
    report->hex_untouched = untouched;

    report->raw = lc_kernel_get_random(bytes, sizeof bytes, 0);
    report->done = 1;
}

/* Draws under a filter that answers getrandom with errno: each function
 * returns `expected`, writes nothing and makes no other system call, and a
 * length of 0 still succeeds, as it makes none. */
static void check_refused(int32_t errno_value, int32_t expected) {
    if (!seccomp_works()) TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    report = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(report != MAP_FAILED);
    refusal_errno = errno_value;
    int32_t status = in_child(refused_body);
    if (status != 0) {
        _test_print_text("  the child under the filter ended with status ");
        lc_print_signed(TEST_FD, status);
        _test_print_text(status == 159 ? ": SIGSYS, a call the filter does not allow\n"
                         : status == 142 ? ": the watchdog's SIGALRM\n" : "\n");
    }
    TEST_ASSERT_EQ(status, 0);
    TEST_REQUIRE_EQ(report->filtered, 1);
    TEST_ASSERT_EQ(report->done, 1);
    TEST_ASSERT_EQ(report->empty_bytes, 0);
    TEST_ASSERT_EQ(report->empty_hex, 0);
    TEST_ASSERT_EQ(report->bytes_error, expected);
    TEST_ASSERT_EQ(report->bytes_value, (int64_t)0);
    TEST_ASSERT_EQ(report->bytes_untouched, 1);
    TEST_ASSERT_EQ(report->hex_error, expected);
    TEST_ASSERT_EQ(report->hex_untouched, 1);
    TEST_ASSERT_EQ(report->raw, (int64_t)-errno_value);
}

static void test_refused_with_eperm(void) { check_refused(LC_ERR_PERM, LC_ERR_PERM); }
static void test_refused_with_enosys(void) { check_refused(LC_ERR_NOSYS, LC_ERR_NOSYS); }

/* A filter's errno 0 makes getrandom return 0 bytes, for ever: LC_ERR_IO,
 * not a loop. */
static void test_refused_with_errno_0(void) { check_refused(0, LC_ERR_IO); }

/* --- Fault injection --- */

#ifdef LC_FAULTINJECT

/* EINTR on the first call only: the second fills the buffer. */
static void test_eintr_on_first_call_then_fills(void) {
    uint8_t buf[4096] = { 0 };
    lc_fault_reset();
    lc_fault_rule rule = { .nr = SYS_getrandom, .nth = 1, .count = 1, .error = LC_ERR_INTR };
    lc_result id = lc_fault_arm(&rule);
    lc_result r = lc_random_bytes(buf, sizeof buf);
    uint64_t hits = lc_fault_hits(id.value);
    lc_fault_reset();
    TEST_REQUIRE_EQ(id.error, 0);
    TEST_ASSERT_EQ(hits, 1u);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ(zero_blocks(buf, sizeof buf), (size_t)0);
}

/* Any other errno ends the draw at once, whichever call it comes on. */
static void test_error_on_first_call_ends_draw(void) {
    uint8_t buf[64] = { 0 };
    lc_fault_reset();
    lc_fault_rule rule = { .nr = SYS_getrandom, .nth = 1, .count = 0, .error = LC_ERR_NOSYS };
    lc_result id = lc_fault_arm(&rule);
    lc_result r = lc_random_bytes(buf, sizeof buf);
    lc_result h = lc_random_hex((char *)buf, 16);
    uint64_t hits = lc_fault_hits(id.value);
    lc_fault_reset();
    TEST_REQUIRE_EQ(id.error, 0);
    TEST_ASSERT_EQ(r.error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(h.error, LC_ERR_NOSYS);
    TEST_ASSERT_EQ(hits, 2u);
    TEST_ASSERT_EQ(zero_blocks(buf, sizeof buf), (size_t)1);
}

#endif /* LC_FAULTINJECT */

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    TEST_RUN(test_kernel_get_random_flags);
    TEST_RUN(test_two_draws_differ);
    TEST_RUN(test_one_call_has_every_byte_value_within_7_sd);
    TEST_RUN(test_pieces_have_every_byte_value_within_7_sd);
    TEST_RUN(test_each_length_fills_exactly);
    TEST_RUN(test_zero_length_and_null_buffer);
    TEST_RUN(test_unwritable_page_gives_fault);
    TEST_RUN(test_64_mib_comes_back_whole);
    TEST_RUN(test_64_mib_under_sigalrm_every_ms);
    TEST_RUN(test_hex_each_size);
    TEST_RUN(test_hex_digits_are_uniform);
    TEST_RUN(test_hex_as_lightbox_draws_a_name);
    TEST_RUN(test_refused_with_eperm);
    TEST_RUN(test_refused_with_enosys);
    TEST_RUN(test_refused_with_errno_0);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_eintr_on_first_call_then_fills);
    TEST_RUN(test_error_on_first_call_ends_draw);
#endif
    return test_main();
}
