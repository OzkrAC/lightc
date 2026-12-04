/*
 * test_math_exp — expf, exp2f, logf and log2f of <lightc/math.h>, in both
 * their forms, on their hard cases and on a sample of every float.
 *
 * Each function has two forms: the lc_ one, such as lc_expf, which a
 * program calls, and the same function under the standard name, expf,
 * which liblightc.a defines for the calls GCC makes for __builtin_expf
 * (decision N-a). tests/math_cases.h makes a test of each function,
 * test_expf and the others, which checks both forms on every case of the
 * function in tests/data/math_exp_cases.h. "build/math-sweep -c expf exp2f
 * logf log2f" wrote that file: the special values and subnormals of every
 * function of one float; the overflow and underflow thresholds, the inputs
 * around 1 and at the edges of the reductions' ranges; and the inputs whose
 * exact results lie nearest a halfway point between two floats, the
 * hardest to round, which "build/math-sweep -h" found over every float.
 * Each case holds the correctly rounded result, by the host's long double
 * function. These functions are correctly rounded, so the bound here is 0
 * ulps: a case passes only with the expected bits, or with a quiet NaN for
 * a NaN. tools/math-sweep.c's bound is 1 ulp, as it compares with the
 * host's float functions, which glibc does not round correctly.
 *
 * test_sample_hashes then hashes each function's results on 2^18 floats
 * spread over all of them, as "build/math-sweep -e 18" does, and compares
 * the hash with the one the sweep printed on x86_64: on aarch64 that
 * checks the same bits, on a sample, without the sweep's oracle. The tests
 * after it check the exact results, the NaNs, and that GCC's builtins call
 * these functions.
 */

#include "test.h"
#include <lightc/math.h>

/* The standard names, which no lightc header declares. */
float expf(float);
float exp2f(float);
float logf(float);
float log2f(float);

/* The functions, X(KIND, NAME, ULPS, RULE), as tools/math-sweep.c lists
 * them but for the bound, and their cases: tests/math_cases.h makes a
 * test of each. */
#define MATH_FUNCTIONS(X)                   \
    X(F_F,   expf,       0, NAN_QUIET)      \
    X(F_F,   exp2f,      0, NAN_QUIET)      \
    X(F_F,   logf,       0, NAN_QUIET)      \
    X(F_F,   log2f,      0, NAN_QUIET)
#define MATH_CASES_FILE "data/math_exp_cases.h"
#include "math_cases.h"

#define COUNT(a) (sizeof (a) / sizeof (a)[0])

/* --- The bits on a sample of every float --- */

/* tools/math-sweep.c's hash of one result of a function of one float. */
static uint64_t sweep_hash(uint32_t x, uint32_t result) {
    if ((result & 0x7fffffffu) > 0x7f800000u) result = 0x7fc00000u;   /* every NaN as one */
    uint64_t h = ((uint64_t)x * 0x9e3779b97f4a7c15u * 0xc2b2ae3d27d4eb4fu) ^ result;
    h *= 0xbf58476d1ce4e5b9u;
    return h ^ (h >> 31);
}

/* The hashes "build/math-sweep -e 18 expf exp2f logf log2f" printed on
 * x86_64, of the inputs i * 0x9e3779b1 for i below 2^18. */
static const struct {
    const char *name;
    float     (*lib)(float);
    float     (*lc)(float);
    uint64_t    hash;
} samples[] = {
    { "expf",  expf,  lc_expf,  0xe3503a4d87c0bcd3u },
    { "exp2f", exp2f, lc_exp2f, 0xc58ad367d9cbe625u },
    { "logf",  logf,  lc_logf,  0x601b52f6cf55226bu },
    { "log2f", log2f, lc_log2f, 0x308d54ff5f878b42u },
};

/* Each form of each function gives the sweep's hash on the sample. */
static void test_sample_hashes(void) {
    for (size_t f = 0; f < COUNT(samples); f++) {
        uint64_t lib = 0, lc = 0;
        for (uint32_t i = 0; i < (1u << 18); i++) {
            uint32_t x = i * 0x9e3779b1u;
            float v = lc_float_from_bits(x);
            lib += sweep_hash(x, lc_float_to_bits(samples[f].lib(v)));
            lc += sweep_hash(x, lc_float_to_bits(samples[f].lc(v)));
        }
        if (lib != samples[f].hash || lc != samples[f].hash) {
            _test_print_text("  ");
            _test_print_text(samples[f].name);
            _test_print_text(": hash ");
            lc_print_hex(TEST_FD, lib);
            _test_print_text(", lc_ form ");
            lc_print_hex(TEST_FD, lc);
            _test_print_text(", want ");
            lc_print_hex(TEST_FD, samples[f].hash);
            lc_print_newline(TEST_FD);
        }
        TEST_ASSERT_EQ(lib, samples[f].hash);
        TEST_ASSERT_EQ(lc, samples[f].hash);
    }
}

/* --- Exact results --- */

static volatile float zero_f = 0.0f;

/* 2^k for every integer k that gives a float, subnormals too, and its
 * log2 back, exactly; e^0 and 2^0 are 1, and ln 1 and log2 1 are +0. */
static void test_exact_results(void) {
    for (int k = -149; k <= 127; k++) {
        uint32_t power = k >= -126 ? (uint32_t)(k + 127) << 23 : 1u << (k + 149);
        float x = zero_f + (float)k, p = lc_float_from_bits(power);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_exp2f(x)), power);
        TEST_ASSERT_EQ(lc_float_to_bits(exp2f(x)), power);
        TEST_ASSERT_EXACT(lc_log2f(p), (float)k);
        TEST_ASSERT_EXACT(log2f(p), (float)k);
    }
    float zero = zero_f, one = zero_f + 1.0f;
    TEST_ASSERT_EXACT(lc_expf(zero), 1.0f);
    TEST_ASSERT_EXACT(lc_expf(-zero), 1.0f);
    TEST_ASSERT_EXACT(lc_exp2f(-zero), 1.0f);
    TEST_ASSERT_EQ(lc_float_to_bits(lc_logf(one)), 0u);
    TEST_ASSERT_EQ(lc_float_to_bits(logf(one)), 0u);
    TEST_ASSERT_EQ(lc_float_to_bits(lc_log2f(one)), 0u);
}

/* --- NaNs and infinities --- */

static volatile uint32_t nan_inputs[] = { 0x7fc00000u, 0xffc00000u, 0x7fa00000u, 0xff800001u, 0x7fffffffu };

static bool quiet_nan(float x) {
    return lc_float_isnan(x) && (lc_float_to_bits(x) & 0x00400000u);
}

/* A NaN in, signalling or quiet, gives a quiet NaN out, from every form;
 * the logarithms give one for every x below 0, -infinity and -0 aside. */
static void test_nans(void) {
    for (size_t i = 0; i < COUNT(nan_inputs); i++) {
        float x = lc_float_from_bits(nan_inputs[i]);
        TEST_ASSERT(quiet_nan(lc_expf(x)) && quiet_nan(expf(x)));
        TEST_ASSERT(quiet_nan(lc_exp2f(x)) && quiet_nan(exp2f(x)));
        TEST_ASSERT(quiet_nan(lc_logf(x)) && quiet_nan(logf(x)));
        TEST_ASSERT(quiet_nan(lc_log2f(x)) && quiet_nan(log2f(x)));
    }
    static volatile float negatives[] = { -0x1p-149f, -1.0f, -0x1.fffffep127f, -LC_INFINITY };
    for (size_t i = 0; i < COUNT(negatives); i++) {
        float x = negatives[i];
        TEST_ASSERT(quiet_nan(lc_logf(x)) && quiet_nan(logf(x)));
        TEST_ASSERT(quiet_nan(lc_log2f(x)) && quiet_nan(log2f(x)));
    }
    float inf = zero_f + LC_INFINITY;
    TEST_ASSERT_EXACT(lc_expf(inf), LC_INFINITY);
    TEST_ASSERT_EQ(lc_float_to_bits(lc_expf(-inf)), 0u);
    TEST_ASSERT_EQ(lc_float_to_bits(lc_exp2f(-inf)), 0u);
    TEST_ASSERT_EXACT(lc_logf(inf), LC_INFINITY);
    TEST_ASSERT_EXACT(lc_logf(-zero_f), -LC_INFINITY);
    TEST_ASSERT_EXACT(lc_log2f(zero_f), -LC_INFINITY);
}

/* --- The builtins --- */

static volatile float builtin_inputs[] = { 0.5f, -3.25f, 88.5f, -100.0f, 0x1p-140f, 7.0f };

/* GCC turns __builtin_expf into a call to expf, and so on, which links to
 * liblightc.a's, the lc_ function under its standard name. */
static void test_builtins_call_these(void) {
    for (size_t i = 0; i < COUNT(builtin_inputs); i++) {
        float x = builtin_inputs[i], a = x < 0 ? -x : x;
        TEST_ASSERT_EXACT(__builtin_expf(x), lc_expf(x));
        TEST_ASSERT_EXACT(__builtin_exp2f(x), lc_exp2f(x));
        TEST_ASSERT_EXACT(__builtin_logf(a), lc_logf(a));
        TEST_ASSERT_EXACT(__builtin_log2f(a), lc_log2f(a));
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    MATH_RUN_TESTS()

    TEST_RUN(test_sample_hashes);
    TEST_RUN(test_exact_results);
    TEST_RUN(test_nans);
    TEST_RUN(test_builtins_call_these);
    return test_main();
}
