/*
 * test_math_hyp — tanhf, erff, powf, log1pf and expm1f of <lightc/math.h>,
 * in both their forms, on their hard cases and on a sample of every float.
 *
 * Each function has two forms: the lc_ one, such as lc_tanhf, which a
 * program calls, and the same function under the standard name, tanhf,
 * which liblightc.a defines for the calls GCC makes for __builtin_tanhf
 * (decision N-a). tests/math_cases.h makes a test of each function,
 * test_tanhf and the others, which checks both forms on every case of the
 * function in tests/data/math_hyp_cases.h. "build/math-sweep -c tanhf erff
 * log1pf expm1f powf" wrote that file: for the functions of one float, the
 * special values and subnormals, the thresholds where each becomes ±1, -1,
 * x or infinity, the edges of the branches and of the reductions, and the
 * inputs whose exact results lie nearest a halfway point between two
 * floats, the hardest to round, which "build/math-sweep -h" found over
 * every float; for powf, each of 31 special values with each, C23 Annex
 * F's cases among them, pairs at its thresholds and with exact results,
 * and random pairs from its hard regions. Each case holds the correctly
 * rounded result, by the host's long double function. tanhf, erff, log1pf
 * and expm1f are correctly rounded, so their bound here is 0 ulps: a case
 * passes only with the expected bits, or with a quiet NaN for a NaN.
 * powf's is 1 ulp, as it is not correctly rounded for every pair, though
 * it is on each of these. tools/math-sweep.c's bound is 2 ulps, the
 * item's, against the host's float functions.
 *
 * test_sample_hashes then hashes each function's results on 2^18 inputs
 * spread over all of them, as "build/math-sweep -e 18" does, and compares
 * the hash with the one the sweep printed on x86_64: on aarch64 that
 * checks the same bits, on a sample, without the sweep's oracle. The tests
 * after it check the exact results, powf's special values, the NaNs, the
 * odd functions' symmetry, and that GCC's builtins call these functions.
 */

#include "test.h"
#include <lightc/math.h>

/* The standard names, which no lightc header declares. */
float tanhf(float);
float erff(float);
float log1pf(float);
float expm1f(float);
float powf(float, float);

/* The functions, X(KIND, NAME, ULPS, RULE), as tools/math-sweep.c lists
 * them but for the bound, and their cases: tests/math_cases.h makes a
 * test of each. F_FFR is powf's kind there, of two floats on random
 * pairs, whose cases are those of F_FF. */
#define MATH_FUNCTIONS(X)                   \
    X(F_F,   tanhf,      0, NAN_QUIET)      \
    X(F_F,   erff,       0, NAN_QUIET)      \
    X(F_F,   log1pf,     0, NAN_QUIET)      \
    X(F_F,   expm1f,     0, NAN_QUIET)      \
    X(F_FFR, powf,       1, NAN_QUIET)
#define MATH_CASES_FILE "data/math_hyp_cases.h"
#include "math_cases.h"

#define COUNT(a) (sizeof (a) / sizeof (a)[0])

/* --- The bits on a sample of every float --- */

/* tools/math-sweep.c's hash of one result of a function of the floats of
 * bits x and y, y 0 for a function of one. */
static uint64_t sweep_hash(uint32_t x, uint32_t y, uint32_t result) {
    if ((result & 0x7fffffffu) > 0x7f800000u) result = 0x7fc00000u;   /* every NaN as one */
    uint64_t h = (((uint64_t)x * 0x9e3779b97f4a7c15u + y) * 0xc2b2ae3d27d4eb4fu) ^ result;
    h *= 0xbf58476d1ce4e5b9u;
    return h ^ (h >> 31);
}

/* The second argument that "build/math-sweep -e" pairs with the first
 * argument number i, by its spread_second. */
static uint32_t spread_second(uint32_t i) {
    uint32_t h = i * 0x85ebca6bu;
    h ^= h >> 15;
    h *= 0xc2b2ae35u;
    h ^= h >> 13;
    switch (h & 3) {
    case 0:  return lc_float_to_bits((float)((int32_t)((h >> 2) % 33) - 16));
    case 1:  return ((h & 4) << 29) | ((121 + (h >> 3) % 11) << 23) | (h >> 9);
    case 2:  return lc_float_to_bits((float)((int32_t)((h >> 2) % 32) - 16) + 0.5f);
    default: return h * 0x9e3779b1u;
    }
}

static void print_hash_failure(const char *name, uint64_t lib, uint64_t lc, uint64_t want) {
    _test_print_text("  ");
    _test_print_text(name);
    _test_print_text(": hash ");
    lc_print_hex(TEST_FD, lib);
    _test_print_text(", lc_ form ");
    lc_print_hex(TEST_FD, lc);
    _test_print_text(", want ");
    lc_print_hex(TEST_FD, want);
    lc_print_newline(TEST_FD);
}

/* The hashes "build/math-sweep -e 18 tanhf erff log1pf expm1f powf"
 * printed on x86_64, of the inputs i * 0x9e3779b1 for i below 2^18, and
 * for powf of the pairs of those with spread_second(i). */
static const struct {
    const char *name;
    float     (*lib)(float);
    float     (*lc)(float);
    uint64_t    hash;
} samples[] = {
    { "tanhf",  tanhf,  lc_tanhf,  0xf419960bfcdd8f58u },
    { "erff",   erff,   lc_erff,   0x5dc04b7b21938f07u },
    { "log1pf", log1pf, lc_log1pf, 0xca32f92d33e91b67u },
    { "expm1f", expm1f, lc_expm1f, 0x0c66d257a4687b1fu },
};
static const uint64_t powf_hash = 0xc9cafe451be3402cu;

/* Each form of each function gives the sweep's hash on the sample. */
static void test_sample_hashes(void) {
    for (size_t f = 0; f < COUNT(samples); f++) {
        uint64_t lib = 0, lc = 0;
        for (uint32_t i = 0; i < (1u << 18); i++) {
            uint32_t x = i * 0x9e3779b1u;
            float v = lc_float_from_bits(x);
            lib += sweep_hash(x, 0, lc_float_to_bits(samples[f].lib(v)));
            lc += sweep_hash(x, 0, lc_float_to_bits(samples[f].lc(v)));
        }
        if (lib != samples[f].hash || lc != samples[f].hash) print_hash_failure(samples[f].name, lib, lc, samples[f].hash);
        TEST_ASSERT_EQ(lib, samples[f].hash);
        TEST_ASSERT_EQ(lc, samples[f].hash);
    }
    uint64_t lib = 0, lc = 0;
    for (uint32_t i = 0; i < (1u << 18); i++) {
        uint32_t x = i * 0x9e3779b1u, y = spread_second(i);
        float u = lc_float_from_bits(x), v = lc_float_from_bits(y);
        lib += sweep_hash(x, y, lc_float_to_bits(powf(u, v)));
        lc += sweep_hash(x, y, lc_float_to_bits(lc_powf(u, v)));
    }
    if (lib != powf_hash || lc != powf_hash) print_hash_failure("powf", lib, lc, powf_hash);
    TEST_ASSERT_EQ(lib, powf_hash);
    TEST_ASSERT_EQ(lc, powf_hash);
}

/* --- Exact results --- */

static volatile float zero_f = 0.0f;
static volatile uint32_t negative_zero_bits = 0x80000000u, signalling_bits = 0x7fa00000u;

/* A float through a volatile, so that GCC cannot fold what is done with
 * it; -0 is made from its bits, as -ffast-math would fold -0.0f to +0. */
static float opaque(float x) {
    return zero_f + x;
}

/*
 * ±0 gives ±0 from tanhf, erff, log1pf and expm1f; the saturated values
 * are exact: tanhf and erff ±1, expm1f -1, and the infinities; powf of 2
 * and each integer power that gives a float is that power of 2 exactly,
 * subnormals too, and 10^k exactly up to 10^10; x^2 is x times x rounded
 * once, and x^1 is x; the powers halfway between two floats go to the
 * even one, of integers and of y = 1.5 and 1.25; x^(1/2) is the square
 * root, correctly rounded.
 */
static void test_exact_results(void) {
    float z = opaque(0.0f), nz = lc_float_from_bits(negative_zero_bits);
    float (*const keep_zeros[])(float) = { lc_tanhf, tanhf, lc_erff, erff, lc_log1pf, log1pf, lc_expm1f, expm1f };
    for (size_t i = 0; i < COUNT(keep_zeros); i++) {
        TEST_ASSERT_EQ(lc_float_to_bits(keep_zeros[i](z)), 0u);
        TEST_ASSERT_EQ(lc_float_to_bits(keep_zeros[i](nz)), 0x80000000u);
    }
    float inf = opaque(LC_INFINITY);
    TEST_ASSERT_EXACT(lc_tanhf(inf), 1.0f);
    TEST_ASSERT_EXACT(lc_tanhf(-inf), -1.0f);
    TEST_ASSERT_EXACT(lc_tanhf(opaque(20.0f)), 1.0f);
    TEST_ASSERT_EXACT(lc_erff(-inf), -1.0f);
    TEST_ASSERT_EXACT(lc_erff(opaque(4.0f)), 1.0f);
    TEST_ASSERT_EXACT(lc_expm1f(-inf), -1.0f);
    TEST_ASSERT_EXACT(lc_expm1f(opaque(-20.0f)), -1.0f);
    TEST_ASSERT_EXACT(lc_expm1f(inf), LC_INFINITY);
    TEST_ASSERT_EXACT(lc_log1pf(inf), LC_INFINITY);
    TEST_ASSERT_EXACT(lc_log1pf(opaque(-1.0f)), -LC_INFINITY);
    TEST_ASSERT_EXACT(log1pf(opaque(-1.0f)), -LC_INFINITY);

    float two = opaque(2.0f);
    for (int k = -149; k <= 127; k++) {
        uint32_t power = k >= -126 ? (uint32_t)(k + 127) << 23 : 1u << (k + 149);
        float y = opaque((float)k);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_powf(two, y)), power);
        TEST_ASSERT_EQ(lc_float_to_bits(powf(two, y)), power);
    }
    float ten = opaque(10.0f), exact = 1.0f;
    for (int k = 0; k <= 10; k++, exact *= 10.0f) {
        TEST_ASSERT_EXACT(lc_powf(ten, opaque((float)k)), exact);
        TEST_ASSERT_EXACT(powf(ten, opaque((float)k)), exact);
    }
    static volatile float squares[] = { 0x1.001p+0f, 4097.0f, 0x1.fffffep+0f, 3.0f, 0x1.8p-70f, 0x1.000002p+63f };
    for (size_t i = 0; i < COUNT(squares); i++) {
        float x = squares[i];
        TEST_ASSERT_EXACT(lc_powf(x, opaque(2.0f)), (float)((double)x * (double)x));
        TEST_ASSERT_EXACT(lc_powf(x, opaque(1.0f)), x);
        TEST_ASSERT_EXACT(lc_powf(-x, opaque(1.0f)), -x);
    }
    /* (1 + 2^-12)^2 and 4097^2 are halfway between two floats, and go to
     * the even one; 257^3 too, and -257^3 to its negation; and so are
     * 66049^1.5, which is 257^3, and 707281^1.25, which is 29^5. */
    TEST_ASSERT_EXACT(lc_powf(opaque(0x1.001p+0f), opaque(2.0f)), 0x1.002p+0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(4097.0f), opaque(2.0f)), 16785408.0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(257.0f), opaque(3.0f)), 16974592.0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(-257.0f), opaque(3.0f)), -16974592.0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(66049.0f), opaque(1.5f)), 16974592.0f);
    TEST_ASSERT_EXACT(powf(opaque(66049.0f), opaque(1.5f)), 16974592.0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(707281.0f), opaque(1.25f)), 20511148.0f);
    /* x^(1/2) is the square root, correctly rounded, and x^(1/4) of a
     * fourth power its root */
    TEST_ASSERT_EXACT(lc_powf(opaque(2.0f), opaque(0.5f)), 0x1.6a09e6p+0f);
    TEST_ASSERT_EXACT(lc_powf(opaque(0x1p-149f), opaque(0.5f)), 0x1.6a09e6p-75f);
    TEST_ASSERT_EXACT(lc_powf(opaque(81.0f), opaque(0.25f)), 3.0f);
}

/* --- powf's special values --- */

static bool quiet_nan(float x) {
    return lc_float_isnan(x) && (lc_float_to_bits(x) & 0x00400000u);
}

/* Both forms of powf give `want`, by its bits, or a quiet NaN for a NaN. */
static bool pow_gives(float x, float y, float want) {
    float a = lc_powf(x, y), b = powf(x, y);
    if (lc_float_isnan(want)) return quiet_nan(a) && quiet_nan(b);
    return lc_float_to_bits(a) == lc_float_to_bits(want) && lc_float_to_bits(b) == lc_float_to_bits(want);
}

/* C23 Annex F's pow, F.10.4.5, case by case: each argument is a volatile
 * read, so that GCC folds none of them. */
static void test_pow_special_values(void) {
    float nz = lc_float_from_bits(negative_zero_bits), z = opaque(0.0f), inf = opaque(LC_INFINITY);
    float nan = opaque(LC_NAN), snan = lc_float_from_bits(signalling_bits);
    float one = opaque(1.0f), half = opaque(0.5f), three = opaque(3.0f), two = opaque(2.0f);
    /* pow(x, ±0) = 1 and pow(+1, y) = 1, whatever the other, a quiet NaN
     * too; a signalling NaN gives a quiet NaN */
    float anything[] = { nan, inf, -inf, z, nz, two, -three, opaque(0x1p-149f) };
    for (size_t i = 0; i < COUNT(anything); i++) {
        TEST_ASSERT(pow_gives(anything[i], z, 1.0f));
        TEST_ASSERT(pow_gives(anything[i], nz, 1.0f));
        TEST_ASSERT(pow_gives(one, anything[i], 1.0f));
    }
    TEST_ASSERT(pow_gives(snan, z, LC_NAN));
    TEST_ASSERT(pow_gives(one, snan, LC_NAN));
    TEST_ASSERT(pow_gives(nan, one, LC_NAN));
    TEST_ASSERT(pow_gives(two, nan, LC_NAN));
    TEST_ASSERT(pow_gives(snan, two, LC_NAN));
    /* pow(-1, ±inf) = 1 */
    TEST_ASSERT(pow_gives(-one, inf, 1.0f));
    TEST_ASSERT(pow_gives(-one, -inf, 1.0f));
    /* pow(±0, y): odd integer y < 0 gives ±inf; other y < 0 +inf, -inf
     * too; odd integer y > 0 gives ±0; other y > 0 +0, +inf too */
    TEST_ASSERT(pow_gives(z, -three, LC_INFINITY));
    TEST_ASSERT(pow_gives(nz, -three, -LC_INFINITY));
    TEST_ASSERT(pow_gives(nz, -two, LC_INFINITY));
    TEST_ASSERT(pow_gives(nz, -half, LC_INFINITY));
    TEST_ASSERT(pow_gives(nz, -inf, LC_INFINITY));
    TEST_ASSERT(pow_gives(z, three, 0.0f));
    TEST_ASSERT(pow_gives(nz, three, nz));
    TEST_ASSERT(pow_gives(nz, two, 0.0f));
    TEST_ASSERT(pow_gives(nz, half, 0.0f));
    TEST_ASSERT(pow_gives(nz, inf, 0.0f));
    /* pow(x, -inf): +inf for |x| < 1, +0 for |x| > 1; pow(x, +inf) the
     * reverse */
    TEST_ASSERT(pow_gives(-half, -inf, LC_INFINITY));
    TEST_ASSERT(pow_gives(-two, -inf, 0.0f));
    TEST_ASSERT(pow_gives(half, inf, 0.0f));
    TEST_ASSERT(pow_gives(-two, inf, LC_INFINITY));
    /* pow(-inf, y): -0 for odd integer y < 0, +0 for other y < 0; -inf for
     * odd integer y > 0, +inf for other y > 0; pow(+inf, y): +0 for y < 0,
     * +inf for y > 0 */
    TEST_ASSERT(pow_gives(-inf, -three, nz));
    TEST_ASSERT(pow_gives(-inf, -two, 0.0f));
    TEST_ASSERT(pow_gives(-inf, three, -LC_INFINITY));
    TEST_ASSERT(pow_gives(-inf, half, LC_INFINITY));
    TEST_ASSERT(pow_gives(inf, -half, 0.0f));
    TEST_ASSERT(pow_gives(inf, opaque(0x1p-149f), LC_INFINITY));
    /* x < 0 finite and y finite and not an integer: a NaN; an integer y
     * gives the sign of x when it is odd, which floats of 2^24 and above
     * never are */
    TEST_ASSERT(pow_gives(-two, half, LC_NAN));
    TEST_ASSERT(pow_gives(opaque(-8.0f), opaque(1.0f / 3), LC_NAN));
    TEST_ASSERT(pow_gives(-two, three, -8.0f));
    TEST_ASSERT(pow_gives(-two, -three, -0.125f));
    TEST_ASSERT(pow_gives(-two, two, 4.0f));
    TEST_ASSERT(pow_gives(-one, opaque(0x1p24f), 1.0f));
    TEST_ASSERT(pow_gives(-one, opaque(16777215.0f), -1.0f));
    /* results beyond the range: ±infinity and ±0, by the sign rule */
    TEST_ASSERT(pow_gives(opaque(-1e30f), three, -LC_INFINITY));
    TEST_ASSERT(pow_gives(opaque(-1e30f), -three, nz));
    TEST_ASSERT(pow_gives(opaque(-1e-30f), three, nz));
    TEST_ASSERT(pow_gives(opaque(1e-30f), opaque(5.5f), 0.0f));
    TEST_ASSERT(pow_gives(two, opaque(128.0f), LC_INFINITY));
    TEST_ASSERT(pow_gives(two, opaque(-150.0f), 0.0f));
    TEST_ASSERT(pow_gives(two, opaque(-149.5f), 0x1p-149f));
}

/* --- NaNs --- */

static volatile uint32_t nan_inputs[] = { 0x7fc00000u, 0xffc00000u, 0x7fa00000u, 0xff800001u, 0x7fffffffu };

/* A NaN in, signalling or quiet, gives a quiet NaN out, from every form;
 * log1pf gives one for every x below -1, -infinity too. */
static void test_nans(void) {
    for (size_t i = 0; i < COUNT(nan_inputs); i++) {
        float x = lc_float_from_bits(nan_inputs[i]);
        TEST_ASSERT(quiet_nan(lc_tanhf(x)) && quiet_nan(tanhf(x)));
        TEST_ASSERT(quiet_nan(lc_erff(x)) && quiet_nan(erff(x)));
        TEST_ASSERT(quiet_nan(lc_log1pf(x)) && quiet_nan(log1pf(x)));
        TEST_ASSERT(quiet_nan(lc_expm1f(x)) && quiet_nan(expm1f(x)));
        TEST_ASSERT(quiet_nan(lc_powf(x, opaque(2.0f))) && quiet_nan(powf(opaque(2.0f), x)));
    }
    static volatile float below[] = { -0x1.000002p+0f, -2.0f, -0x1.fffffep127f, -LC_INFINITY };
    for (size_t i = 0; i < COUNT(below); i++) {
        float x = below[i];
        TEST_ASSERT(quiet_nan(lc_log1pf(x)) && quiet_nan(log1pf(x)));
    }
}

/* --- Odd functions --- */

/* tanhf and erff are odd: f(-x) is -f(x), bit for bit, on a sample of
 * every positive float. */
static void test_odd_symmetry(void) {
    for (uint32_t i = 0; i < (1u << 16); i++) {
        float x = lc_float_from_bits((i * 0x9e3779b1u) & 0x7fffffffu);
        if (lc_float_isnan(x)) continue;
        TEST_ASSERT_EQ(lc_float_to_bits(lc_tanhf(-x)), lc_float_to_bits(lc_tanhf(x)) ^ 0x80000000u);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_erff(-x)), lc_float_to_bits(lc_erff(x)) ^ 0x80000000u);
    }
}

/* --- The builtins --- */

static volatile float builtin_inputs[] = { 0.5f, -3.25f, 0x1p-20f, -0.75f, 0x1p-140f, 7.0f };

/* GCC turns __builtin_tanhf into a call to tanhf, and so on, which links
 * to liblightc.a's, the lc_ function under its standard name. */
static void test_builtins_call_these(void) {
    for (size_t i = 0; i < COUNT(builtin_inputs); i++) {
        float x = builtin_inputs[i], y = builtin_inputs[(i + 1) % COUNT(builtin_inputs)];
        TEST_ASSERT_EXACT(__builtin_tanhf(x), lc_tanhf(x));
        TEST_ASSERT_EXACT(__builtin_erff(x), lc_erff(x));
        TEST_ASSERT_EXACT(__builtin_log1pf(x), lc_log1pf(x));
        TEST_ASSERT_EXACT(__builtin_expm1f(x), lc_expm1f(x));
        TEST_ASSERT_EXACT(__builtin_powf(x < 0 ? -x : x, y), lc_powf(x < 0 ? -x : x, y));
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    MATH_RUN_TESTS()

    TEST_RUN(test_sample_hashes);
    TEST_RUN(test_exact_results);
    TEST_RUN(test_pow_special_values);
    TEST_RUN(test_nans);
    TEST_RUN(test_odd_symmetry);
    TEST_RUN(test_builtins_call_these);
    return test_main();
}
