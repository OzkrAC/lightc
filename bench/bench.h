/*
 * bench.h — minimal self-hosted benchmark harness for lightc.
 *
 * Freestanding: uses only lightc facilities. No libc.
 *
 * Usage:
 *   #include "bench.h"
 *
 *   void bench_something(bench_state *b) {
 *       for (int64_t i = 0; i < b->iterations; i++) {
 *           // ... code to benchmark ...
 *       }
 *   }
 *
 *   int main(int argc, char **argv, char **envp) {
 *       (void)argc; (void)argv; (void)envp;
 *       BENCH_SUITE("my benchmarks");
 *       BENCH_RUN("operation name", bench_something);
 *       return 0;
 *   }
 *
 * The harness auto-calibrates iteration count so each benchmark runs
 * for approximately BENCH_TARGET_MS milliseconds, then reports:
 *   - ns/op   (nanoseconds per operation, with two decimals)
 *   - ops/sec (operations per second)
 *
 * Both come from the run's whole elapsed time and iteration count, not one
 * from the other: ns/op is elapsed * 1000 / iterations, in picoseconds,
 * printed to two decimals of a nanosecond, and ops/sec is
 * iterations * 1e9 / elapsed. So an operation that takes less than a
 * nanosecond prints, say, 0.27 ns/op and 3,703,703,703 ops/sec, where
 * whole nanoseconds would print 0 for both, and one of 1.5 ns prints
 * 666,666,666 ops/sec, not the 1,000,000,000 that 1 ns/op would give.
 * The products are formed in two 64-bit words (_bench_mul_div), so neither
 * can overflow, and no libgcc helper is called.
 */

#ifndef LIGHTC_BENCH_H
#define LIGHTC_BENCH_H

#include <lightc/print.h>
#include <lightc/string.h>
#include <lightc/time.h>
#include <lightc/types.h>

/* --- Configuration --- */

/* Target wall time per benchmark in milliseconds */
#define BENCH_TARGET_MS 500

/* Minimum iterations for calibration probe */
#define BENCH_MIN_ITERS 8

/* Output fd */
#define BENCH_FD 1

/* --- State passed to benchmark functions --- */

typedef struct {
    int64_t iterations;  /* number of iterations to run */
} bench_state;

/* Benchmark function signature */
typedef void (*bench_func)(bench_state *b);

/* What one timed run measured: how many iterations, in how long. */
typedef struct {
    int64_t iterations;
    int64_t elapsed_ns;
} bench_sample;

/* --- Internal helpers --- */

static inline void _bench_print(const char *s) {
    lc_print_string(BENCH_FD, s, lc_string_length(s));
}

/*
 * Right-align a number in a field of `width` characters.
 * Prints leading spaces then the number.
 */
static inline void _bench_print_number_padded(int64_t value, int width) {
    /* Count digits */
    int64_t tmp = value < 0 ? -value : value;
    int digits = 1;
    while (tmp >= 10) { tmp /= 10; digits++; }
    if (value < 0) digits++;

    for (int i = digits; i < width; i++)
        lc_print_char(BENCH_FD, ' ');
    lc_print_signed(BENCH_FD, value);
}

/*
 * Print with thousands separators: 1234567 -> 1,234,567
 */
static inline void _bench_print_thousands(int64_t value) {
    if (value < 0) {
        lc_print_char(BENCH_FD, '-');
        value = -value;
    }
    if (value < 1000) {
        lc_print_signed(BENCH_FD, value);
        return;
    }

    /* Extract groups of 3 digits, print recursively */
    int64_t groups[7]; /* enough for 10^21 */
    int ngroups = 0;
    while (value > 0) {
        groups[ngroups++] = value % 1000;
        value /= 1000;
    }

    /* Print most significant group (no leading zeros) */
    lc_print_signed(BENCH_FD, groups[ngroups - 1]);

    /* Print remaining groups with leading zeros */
    for (int i = ngroups - 2; i >= 0; i--) {
        lc_print_char(BENCH_FD, ',');
        int64_t g = groups[i];
        if (g < 100) lc_print_char(BENCH_FD, '0');
        if (g < 10)  lc_print_char(BENCH_FD, '0');
        lc_print_signed(BENCH_FD, g);
    }
}

/*
 * floor(a * b / c) for c > 0, or INT64_MAX when that does not fit. The
 * product is formed in two 64-bit words from 32-bit halves, and divided a
 * bit at a time, shifting one word by a constant at each step: an
 * unsigned __int128 would have GCC call libgcc's __udivti3, and at -Os its
 * shift helpers too, which lightc does not link.
 */
static inline int64_t _bench_mul_div(uint64_t a, uint64_t b, uint64_t c) {
    uint64_t a_lo = a & 0xFFFFFFFFu, a_hi = a >> 32;
    uint64_t b_lo = b & 0xFFFFFFFFu, b_hi = b >> 32;
    uint64_t lo_lo = a_lo * b_lo, lo_hi = a_lo * b_hi;
    uint64_t hi_lo = a_hi * b_lo, hi_hi = a_hi * b_hi;
    uint64_t middle = (lo_lo >> 32) + (lo_hi & 0xFFFFFFFFu) + (hi_lo & 0xFFFFFFFFu);
    uint64_t low = (lo_lo & 0xFFFFFFFFu) | (middle << 32);
    uint64_t high = hi_hi + (lo_hi >> 32) + (hi_lo >> 32) + (middle >> 32);

    if (high >= c) return INT64_MAX;   /* the quotient needs more than 64 bits */
    uint64_t remainder = high, quotient = 0;
    for (int bit = 63; bit >= 0; bit--) {
        uint64_t carry = remainder >> 63;
        remainder = (remainder << 1) | ((low >> bit) & 1);
        quotient <<= 1;
        if (carry != 0 || remainder >= c) {
            remainder -= c;
            quotient |= 1;
        }
    }
    return quotient > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)quotient;
}

/*
 * Run a benchmark function with auto-calibrated iteration count.
 * Returns the last run: its iterations and elapsed nanoseconds.
 */
static inline bench_sample _bench_run_calibrated(bench_func fn) {
    bench_state b;
    int64_t target_ns = (int64_t)BENCH_TARGET_MS * 1000000LL;

    /*
     * Calibration: start with a small iteration count, measure,
     * then scale up to hit the target time.
     */
    b.iterations = BENCH_MIN_ITERS;

    for (;;) {
        int64_t start = lc_time_start_timer();
        fn(&b);
        int64_t elapsed_ns = lc_time_elapsed_nanoseconds(start);

        /* If we ran long enough, report */
        if (elapsed_ns >= target_ns / 2 || b.iterations >= 1000000000LL) {
            return (bench_sample){ .iterations = b.iterations, .elapsed_ns = elapsed_ns };
        }

        /* Scale up: estimate iterations needed for target time */
        if (elapsed_ns <= 0) elapsed_ns = 1;
        int64_t next = b.iterations * target_ns / elapsed_ns;

        /* Grow by at least 2x to converge quickly, cap growth at 100x */
        if (next < b.iterations * 2) next = b.iterations * 2;
        if (next > b.iterations * 100) next = b.iterations * 100;
        if (next > 1000000000LL) next = 1000000000LL;

        b.iterations = next;
    }
}

/* Run a benchmark function for exactly `iterations` iterations. */
static inline bench_sample _bench_run_n(bench_func fn, int64_t iterations) {
    bench_state b;
    b.iterations = iterations;
    int64_t start = lc_time_start_timer();
    fn(&b);
    int64_t elapsed_ns = lc_time_elapsed_nanoseconds(start);
    return (bench_sample){ .iterations = iterations, .elapsed_ns = elapsed_ns };
}

/*
 * Print one result line: the label, ns/op to two decimals, from
 * picoseconds per op rounded to the nearest 10, and ops/sec. A run of no
 * iteration counts as one, and one that took no time as 1 ns, so neither
 * divides by zero.
 */
static inline void _bench_report(const char *label, bench_sample sample) {
    uint64_t iterations = sample.iterations > 0 ? (uint64_t)sample.iterations : 1;
    uint64_t elapsed_ns = sample.elapsed_ns > 0 ? (uint64_t)sample.elapsed_ns : 1;
    int64_t ps_per_op = _bench_mul_div(elapsed_ns, 1000, iterations);
    int64_t centi_ns = ps_per_op / 10 + (ps_per_op % 10 >= 5);
    int64_t ops_per_sec = _bench_mul_div(iterations, 1000000000ULL, elapsed_ns);

    /* The label, padded with spaces to 30 chars */
    _bench_print("  ");
    _bench_print(label);
    size_t label_len = lc_string_length(label);
    for (size_t p = label_len; p < 28; p++)
        lc_print_char(BENCH_FD, ' ');
    /* ns/op: whole nanoseconds in 8 places, as before, then two decimals */
    _bench_print_number_padded(centi_ns / 100, 8);
    lc_print_char(BENCH_FD, '.');
    lc_print_char(BENCH_FD, (char)('0' + centi_ns % 100 / 10));
    lc_print_char(BENCH_FD, (char)('0' + centi_ns % 10));
    _bench_print(" ns/op");
    /* ops/sec */
    _bench_print("    ");
    _bench_print_thousands(ops_per_sec);
    _bench_print(" ops/sec\n");
}

/* --- Public macros --- */

#define BENCH_SUITE(name)                           \
    do {                                            \
        _bench_print("\n");                         \
        _bench_print(name);                         \
        _bench_print("\n");                         \
        for (size_t _i = 0; _i < lc_string_length(name); _i++) \
            lc_print_char(BENCH_FD, '-');            \
        _bench_print("\n");                         \
    } while (0)

/*
 * BENCH_RUN("label", function)
 *
 * Output format:
 *   label                           1234.56 ns/op    810,005 ops/sec
 *   tiny op                            0.27 ns/op    3,703,703,703 ops/sec
 */
#define BENCH_RUN(label, fn) _bench_report((label), _bench_run_calibrated(fn))

/*
 * BENCH_RUN_N("label", function, custom_iterations)
 *
 * Run with a fixed iteration count (skip calibration).
 * Useful when calibration doesn't make sense (e.g., setup-heavy benchmarks).
 */
#define BENCH_RUN_N(label, fn, n) _bench_report((label), _bench_run_n((fn), (n)))

#endif /* LIGHTC_BENCH_H */
