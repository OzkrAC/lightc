/*
 * RT-on-crash — a crash handler runs once, on a stack of its own, and the
 * process then dies by the signal that crashed it.
 *
 * lc_on_crash installed the program's handler as it was, for SIGSEGV,
 * SIGBUS and SIGABRT only, with no flag but the restorer. A handler that
 * returned went back to the instruction that had faulted, which faulted
 * again, and the handler ran again, without end: a crash became a hang at
 * full CPU, with no core. __builtin_trap's SIGILL (x86_64) or SIGTRAP
 * (aarch64), a division's SIGFPE and a seccomp filter's SIGSYS never
 * reached it. And no thread had an alternate signal stack, so a stack
 * overflow left the kernel no stack to push the handler's frame on: it
 * killed the process without running the handler. Now a trampoline of
 * lightc's runs the handler once, on the thread's alternate stack, then
 * ends the process by the signal's default action.
 *
 * Each case is a death test in TEST_RUN's child, which installs the
 * handler, makes itself not dumpable, so that no case waits for a core
 * where cores are dumped, and crashes: a store to address 0, written in
 * assembly so that the ubsan build's null check does not trap first,
 * __builtin_trap, and a recursion that runs into the guard below its
 * stack, each in main, in an lc_thread and in a coroutine; a failed
 * lc_assert; and on x86_64 a division by zero, as aarch64's division does
 * not trap. The handler checks, the first time it runs, that it got the
 * signal the case expects and runs on the alternate stack, then says with
 * TEST_EXPECT_SIGNAL that the process is to die by that signal and
 * returns. If it runs again, it fails the test and ends the process with
 * status 3, which no case expects; if it never runs, the process dies by
 * a signal the test did not expect.
 *
 * At 8957cfd each case fails: the store and the overflow's SIGSEGV run the
 * handler on the crashing stack, or not at all on an overflow, and a
 * handler that returns runs again; the trap and the division are not
 * handled; and there is no lc_assert, which this program then finds
 * missing, so that it still builds there.
 */

#include "test.h"
#include <lightc/coroutine.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <stdatomic.h>

#if __has_include(<lightc/assert.h>)
#include <lightc/assert.h>
#define HAVE_LC_ASSERT 1
#endif

#define PR_SET_DUMPABLE  4       /* <linux/prctl.h> */
#define RLIMIT_STACK     3       /* <asm-generic/resource.h>, both arches */

/* The signal __builtin_trap raises. */
#if defined(__x86_64__)
#define TRAP_SIGNAL LC_SIGILL    /* ud2 */
#elif defined(__aarch64__)
#define TRAP_SIGNAL LC_SIGTRAP   /* brk */
#endif

/* ===== The handler ===== */

static int expected_signal;
static _Atomic(int32_t) handler_runs;

static void on_crash(int signo) {
    if (atomic_fetch_add(&handler_runs, 1) != 0) {
        TEST_ASSERT(!"the crash handler runs once");
        lc_kernel_exit(3);
    }
    TEST_ASSERT_EQ(signo, expected_signal);
    lc_signal_stack stack = { 0 };
    TEST_ASSERT_EQ(lc_kernel_set_signal_stack(NULL, &stack), 0);
    TEST_ASSERT_EQ(stack.flags & SS_ONSTACK, SS_ONSTACK);
    TEST_EXPECT_SIGNAL(expected_signal);
}

/* Set the case up in the test's process: the handler, no core, and for a
 * recursion in main a stack limit of 1 MiB, so that it overflows soon
 * whatever `ulimit -s` says. */
static void expect_crash(int signo) {
    expected_signal = signo;
    atomic_store(&handler_runs, 0);
    (void)lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    uint64_t limit[2] = { 1024 * 1024, 1024 * 1024 };
    (void)lc_syscall4(SYS_prlimit64, 0, RLIMIT_STACK, (int64_t)limit, 0);
    (void)lc_on_crash(on_crash);
}

/* ===== The crashes ===== */

static void store_to_null(void) {
#if defined(__x86_64__)
    __asm__ volatile("movl $1, (%0)" :: "r"((uintptr_t)0) : "memory");
#elif defined(__aarch64__)
    __asm__ volatile("str wzr, [%0]" :: "r"((uintptr_t)0) : "memory");
#endif
}

static void trap(void) {
    __builtin_trap();
}

/* Recursion until the stack runs into its guard; the flag, never false,
 * keeps the compiler from calling it infinite. */
static volatile bool keep_recursing = true;

[[gnu::noinline]] static int recurse(int depth) {
    volatile char frame[512];
    frame[0] = (char)depth;
    if (!keep_recursing) return frame[0];
    return recurse(depth + 1) + frame[0];
}

static void overflow(void) {
    (void)recurse(0);
}

/* ===== Where they crash: main, an lc_thread, a coroutine ===== */

static void (*crash_there)(void);

static int32_t crash_on_thread(void *arg) {
    (void)arg;
    crash_there();
    return 0;
}

static void in_thread(void (*crash)(void)) {
    crash_there = crash;
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create_with_stack(&thread, crash_on_thread, NULL, 64 * 1024));
    lc_thread_join(&thread);
}

static void crash_in_coroutine(void *arg) {
    (void)arg;
    crash_there();
}

static void in_coroutine(void (*crash)(void)) {
    crash_there = crash;
    lc_scheduler scheduler = lc_scheduler_create();
    TEST_REQUIRE(lc_coroutine_create(&scheduler, crash_in_coroutine, NULL) != NULL);
    lc_scheduler_run(&scheduler);
    lc_scheduler_destroy(&scheduler);
}

/* ===== The cases ===== */

static void test_null_store_in_main(void) {
    expect_crash(LC_SIGSEGV);
    store_to_null();
}

static void test_trap_in_main(void) {
    expect_crash(TRAP_SIGNAL);
    trap();
}

static void test_overflow_in_main(void) {
    expect_crash(LC_SIGSEGV);
    overflow();
}

static void test_null_store_in_a_thread(void) {
    expect_crash(LC_SIGSEGV);
    in_thread(store_to_null);
}

static void test_trap_in_a_thread(void) {
    expect_crash(TRAP_SIGNAL);
    in_thread(trap);
}

static void test_overflow_in_a_thread(void) {
    expect_crash(LC_SIGSEGV);
    in_thread(overflow);
}

static void test_null_store_in_a_coroutine(void) {
    expect_crash(LC_SIGSEGV);
    in_coroutine(store_to_null);
}

static void test_trap_in_a_coroutine(void) {
    expect_crash(TRAP_SIGNAL);
    in_coroutine(trap);
}

static void test_overflow_in_a_coroutine(void) {
    expect_crash(LC_SIGSEGV);
    in_coroutine(overflow);
}

static volatile int answer = 42;

static void test_failed_assert_dies_by_sigabrt(void) {
#ifdef HAVE_LC_ASSERT
    expect_crash(LC_SIGABRT);
    /* Its line goes to fd 2, which the suite's output does not show. */
    int32_t null = (int32_t)lc_kernel_open_file("/dev/null", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(null >= 0);
    TEST_REQUIRE(lc_kernel_duplicate_fd(null, 2, 0) == 2);
    lc_assert(answer == 41);
#else
    TEST_ASSERT(!"lc_assert of <lightc/assert.h> exists");
#endif
}

#if defined(__x86_64__)
static volatile uint32_t zero = 0;

/* divl itself, as the ubsan build checks a division by zero in C first. */
static void test_divide_by_zero_dies_by_sigfpe(void) {
    expect_crash(LC_SIGFPE);
    uint32_t quotient, remainder;
    __asm__ volatile("divl %2" : "=a"(quotient), "=d"(remainder) : "r"(zero), "a"(10u), "d"(0u));
    (void)quotient;
    (void)remainder;
}
#endif

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_null_store_in_main);
    TEST_RUN(test_trap_in_main);
    TEST_RUN(test_overflow_in_main);
    TEST_RUN(test_null_store_in_a_thread);
    TEST_RUN(test_trap_in_a_thread);
    TEST_RUN(test_overflow_in_a_thread);
    TEST_RUN(test_null_store_in_a_coroutine);
    TEST_RUN(test_trap_in_a_coroutine);
    TEST_RUN(test_overflow_in_a_coroutine);
    TEST_RUN(test_failed_assert_dies_by_sigabrt);
#if defined(__x86_64__)
    TEST_RUN(test_divide_by_zero_dies_by_sigfpe);
#endif
    return test_main();
}
