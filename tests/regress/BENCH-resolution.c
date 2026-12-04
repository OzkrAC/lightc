/*
 * BENCH-resolution — bench.h reports operations shorter than a nanosecond.
 *
 * bench.h worked out ns/op as the elapsed nanoseconds over the iterations,
 * in whole nanoseconds, and ops/sec as 1e9 over that. An operation shorter
 * than a nanosecond printed "0 ns/op" and "0 ops/sec", and one of 1.5 ns
 * printed "1 ns/op" and 1,000,000,000 ops/sec, half as much again as its
 * rate, so the benchmarks of the fastest functions showed nothing, or a
 * value off by up to 2x. bench.h now works out picoseconds per op, elapsed
 * * 1000 / iterations, prints them as ns/op to two decimals, and works out
 * ops/sec from the whole run, iterations * 1e9 / elapsed, in BENCH_RUN and
 * BENCH_RUN_N alike.
 *
 * The program runs BENCH_RUN and BENCH_RUN_N with their output on a pipe
 * and reads the line back. Three tests time a benchmark whose iterations
 * cost a set number of picoseconds on a clock of the program's own: the
 * link wraps lc_time_start_timer and lc_time_elapsed_nanoseconds
 * (BENCH-resolution.ldflags), and while that clock is on, fake_op moves it
 * on by the iterations times their cost, so what bench.h prints is exact
 * and the same on every machine. At 400 ps an op it is "0.40 ns/op" and
 * 2,500,000,000 ops/sec; before the fix, "0 ns/op" and "0 ops/sec". At
 * 1500 ps, "1.50 ns/op" and 666,666,667 ops/sec; before, "1 ns/op" and
 * 1,000,000,000. BENCH_RUN_N at 250 ps, "0.25 ns/op" and 4,000,000,000.
 *
 * The fourth runs the review's repro, bench/subns.c: a loop of one
 * dependent add an iteration, about a cycle, on the real clock. It must
 * print ns/op with two decimals, not 0.00, and an ops/sec that agrees with
 * them; before the fix it printed "0 ns/op" and "0 ops/sec" too. It takes
 * the half second or so that bench.h's calibration aims at.
 */

#include "test.h"
#include "../../bench/bench.h"
#include <lightc/string.h>
#include <lightc/syscall.h>

/* --- A clock of the program's own --- */

int64_t __real_lc_time_start_timer(void);
int64_t __real_lc_time_elapsed_nanoseconds(int64_t start);
int64_t __wrap_lc_time_start_timer(void);
int64_t __wrap_lc_time_elapsed_nanoseconds(int64_t start);

static bool fake_clock_on;
static int64_t fake_now_ns;
static int64_t fake_cost_ps;   /* what an iteration of fake_op costs */

int64_t __wrap_lc_time_start_timer(void) {
    return fake_clock_on ? fake_now_ns : __real_lc_time_start_timer();
}

int64_t __wrap_lc_time_elapsed_nanoseconds(int64_t start) {
    return fake_clock_on ? fake_now_ns - start : __real_lc_time_elapsed_nanoseconds(start);
}

/* A benchmark that takes fake_cost_ps an iteration on the fake clock. */
static void fake_op(bench_state *b) {
    fake_now_ns += b->iterations * fake_cost_ps / 1000;
}

/* --- What bench.h prints --- */

static char output[1024];

/* Runs `run` with fd 1 on a pipe, and reads what it wrote into output.
 * False when the fds cannot be set up. */
static bool capture(void (*run)(void)) {
    int32_t fds[2];
    if (lc_kernel_create_pipe(fds, O_CLOEXEC) < 0) return false;
    /* A free fd number for the copy of fd 1, which dup3 then replaces. */
    lc_sysret saved = lc_kernel_open_file("/dev/null", O_RDONLY | O_CLOEXEC, 0);
    if (saved < 0
        || lc_kernel_duplicate_fd(1, (int32_t)saved, O_CLOEXEC) < 0
        || lc_kernel_duplicate_fd(fds[1], 1, 0) < 0) {
        lc_kernel_close_file(fds[0]);
        lc_kernel_close_file(fds[1]);
        if (saved >= 0) lc_kernel_close_file((int32_t)saved);
        return false;
    }
    run();
    bool restored = lc_kernel_duplicate_fd((int32_t)saved, 1, 0) >= 0;
    lc_kernel_close_file((int32_t)saved);
    lc_kernel_close_file(fds[1]);
    lc_sysret n = lc_kernel_read_all(fds[0], output, sizeof(output) - 1);
    lc_kernel_close_file(fds[0]);
    output[n > 0 ? n : 0] = '\0';
    _test_print_text("  bench.h printed:");
    _test_print_text(output);
    return restored && n > 0;
}

typedef struct {
    bool    two_decimals;   /* ns/op is printed as digits, a point and two digits */
    int64_t centi_ns;       /* ns/op in hundredths */
    int64_t ops_per_sec;
} bench_line;

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* Reads "<ns> ns/op <ops> ops/sec" off the line in output. */
static bool parse(bench_line *line) {
    size_t length = lc_string_length(output);
    int64_t unit = lc_string_find_substring(output, length, " ns/op", 6);
    if (unit <= 0) return false;
    size_t start = (size_t)unit;
    while (start > 0 && (is_digit(output[start - 1]) || output[start - 1] == '.')) start--;
    if (start == (size_t)unit) return false;

    int64_t whole = 0, fraction = 0;
    int fraction_digits = -1;   /* -1 until the point */
    for (size_t i = start; i < (size_t)unit; i++) {
        char c = output[i];
        if (c == '.') {
            if (fraction_digits >= 0) return false;
            fraction_digits = 0;
        } else if (fraction_digits < 0) {
            whole = whole * 10 + (c - '0');
        } else {
            fraction = fraction * 10 + (c - '0');
            fraction_digits++;
        }
    }
    line->two_decimals = fraction_digits == 2;
    line->centi_ns = whole * 100 + (line->two_decimals ? fraction : 0);

    const char *c = output + unit + 6;
    while (*c == ' ') c++;
    if (!is_digit(*c)) return false;
    int64_t ops = 0;
    for (; is_digit(*c) || *c == ','; c++)
        if (*c != ',') ops = ops * 10 + (*c - '0');
    line->ops_per_sec = ops;
    return lc_string_find_substring(c, lc_string_length(c), " ops/sec", 8) == 0;
}

/* --- Runs on the fake clock --- */

static void run_fake(void) {
    fake_clock_on = true;
    BENCH_RUN("fake op", fake_op);
    fake_clock_on = false;
}

static void run_fake_n(void) {
    fake_clock_on = true;
    BENCH_RUN_N("fake op, 1,000,000 times", fake_op, 1000000);
    fake_clock_on = false;
}

static void test_sub_nanosecond_op(void) {
    fake_cost_ps = 400;
    TEST_REQUIRE(capture(run_fake));
    bench_line line;
    TEST_REQUIRE(parse(&line));
    TEST_ASSERT(line.two_decimals);
    TEST_ASSERT_EQ(line.centi_ns, 40);
    TEST_ASSERT_EQ(line.ops_per_sec, 2500000000);
}

static void test_rate_comes_from_the_whole_run(void) {
    fake_cost_ps = 1500;
    TEST_REQUIRE(capture(run_fake));
    bench_line line;
    TEST_REQUIRE(parse(&line));
    TEST_ASSERT(line.two_decimals);
    TEST_ASSERT_EQ(line.centi_ns, 150);
    /* 1e9 / 1.5 ns, to within the nanosecond the fake clock rounds the
     * run's time to. */
    TEST_ASSERT(line.ops_per_sec >= 666666000 && line.ops_per_sec <= 666667000);
}

static void test_bench_run_n(void) {
    fake_cost_ps = 250;
    TEST_REQUIRE(capture(run_fake_n));
    bench_line line;
    TEST_REQUIRE(parse(&line));
    TEST_ASSERT(line.two_decimals);
    TEST_ASSERT_EQ(line.centi_ns, 25);
    TEST_ASSERT_EQ(line.ops_per_sec, 4000000000);
}

/* --- The review's repro, on the real clock --- */

/* About a cycle an iteration: a dependent add the compiler cannot drop. */
static void bench_tiny(bench_state *b) {
    uint64_t x = 0;
    for (int64_t i = 0; i < b->iterations; i++) {
        x += (uint64_t)i;
        __asm__ volatile("" : "+r"(x));
    }
    __asm__ volatile("" :: "r"(x));
}

static void run_tiny(void) {
    BENCH_RUN("~1 cycle op", bench_tiny);
}

static void test_one_cycle_op_on_the_real_clock(void) {
    TEST_REQUIRE(capture(run_tiny));
    bench_line line;
    TEST_REQUIRE(parse(&line));
    TEST_ASSERT(line.two_decimals);
    /* 0.00 would take a clock above 200 GHz. */
    TEST_ASSERT(line.centi_ns > 0);
    TEST_ASSERT(line.ops_per_sec > 0);
    /* ops/sec * ns/op is 1e9, but for the rounding of ns/op to two
     * decimals, which is at most half a hundredth: so centi_ns * ops is
     * 1e11 give or take 0.5 * ops, and 0.6 * ops allows for the
     * truncations to picoseconds and to whole ops. */
    int64_t product = line.centi_ns * line.ops_per_sec;
    int64_t off = product > 100000000000 ? product - 100000000000 : 100000000000 - product;
    TEST_ASSERT(off * 10 <= line.ops_per_sec * 6);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_sub_nanosecond_op);
    TEST_RUN(test_rate_comes_from_the_whole_run);
    TEST_RUN(test_bench_run_n);
    TEST_RUN(test_one_cycle_op_on_the_real_clock);
    return test_main();
}
