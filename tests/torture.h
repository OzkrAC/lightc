/*
 * torture.h — what the torture programs share: tests/torture_sync.c, and
 * the four heap lifecycle programs, tests/stress_heap_handoff.c,
 * stress_thread_exit.c, stress_fork_locks.c and stress_clone_vm.c. ninja
 * torture runs them all, and .github/workflows/torture.yml runs them each
 * night on x86_64 and native arm64.
 *
 * Each reads how long to run from LIGHTC_TORTURE_SECONDS, a whole number
 * of seconds. torture_sync spends that long in all, 12 s unless it is set.
 * A lifecycle program runs its tests in passes, each test of a pass in a
 * process of its own, as TEST_RUN runs it, and starts passes until that
 * long has passed since its first, one pass unless it is set; it stops at
 * the first pass in which a test failed, so that its output ends with that
 * failure. Any other value than a whole number ends the program with
 * status 2, as one that would quietly test less. In the faultinject build
 * each also seeds the chaos points with LC_CHAOS (test_chaos_init of
 * tests/test.h), which then yield or spin in lc_spinlock_acquire and in the
 * heap's remote frees.
 */

#ifndef LIGHTC_TEST_TORTURE_H
#define LIGHTC_TEST_TORTURE_H

#include "test.h"
#include <lightc/memory.h>
#include <lightc/time.h>

/* The whole number in the environment variable `name`, at most `limit`, or
 * `fallback` when it is unset or empty; anything else ends the program with
 * status 2. */
[[maybe_unused]] static uint64_t torture_env_number(const char *name, uint64_t fallback, uint64_t limit) {
    lc_result_ptr found = lc_env_get(name, lc_string_length(name));
    const char *value = found.error == 0 ? (const char *)found.value : "";
    if (*value == '\0') return fallback;
    uint64_t n = 0;
    for (const char *c = value; *c != '\0'; c++) {
        if (*c < '0' || *c > '9' || n > (limit - (uint64_t)(*c - '0')) / 10) {
            _test_print_text(name);
            _test_print_text("=");
            _test_print_text(value);
            _test_print_text(": not a whole number up to ");
            lc_print_unsigned(TEST_FD, limit);
            lc_print_newline(TEST_FD);
            lc_kernel_exit(2);
        }
        n = n * 10 + (uint64_t)(*c - '0');
    }
    return n;
}

/* LIGHTC_TORTURE_SECONDS, or `fallback` when it is unset. */
[[maybe_unused]] static uint64_t torture_seconds(uint64_t fallback) {
    return torture_env_number("LIGHTC_TORTURE_SECONDS", fallback, 99999999);
}

/* The passes of a lifecycle program: TORTURE_PASSES(seconds) { TEST_RUN...; }
 * runs the block once, then again while no test has failed and `seconds`
 * have not passed since it started, and prints how many passes it ran. */
typedef struct {
    int64_t start_ms;
    int64_t seconds;
    uint64_t passes;
} torture_passes;

[[maybe_unused]] static bool torture_pass_again(torture_passes *p) {
    if (p->passes++ == 0) return true;
    if (_test_failed > 0) return false;
    return lc_time_monotonic_ms() - p->start_ms < p->seconds * 1000;
}

[[maybe_unused]] static void torture_passes_done(const torture_passes *p) {
    _test_print_text("Passes: ");
    lc_print_unsigned(TEST_FD, p->passes - 1);
    _test_print_text(" in ");
    lc_print_signed(TEST_FD, (lc_time_monotonic_ms() - p->start_ms) / 1000);
    _test_print_text(" s\n");
}

#define TORTURE_PASSES(seconds)                                                        \
    for (torture_passes _torture = { lc_time_monotonic_ms(), (int64_t)(seconds), 0 };  \
         torture_pass_again(&_torture) || (torture_passes_done(&_torture), false);)

#endif /* LIGHTC_TEST_TORTURE_H */
