/*
 * test_math_trig — sinf, cosf and sincosf of <lightc/math.h>, in both their
 * forms, on their hard cases and on a sample of every float.
 *
 * Each function has two forms: the lc_ one, such as lc_sinf, which a
 * program calls, and the same function under the standard name, sinf,
 * which liblightc.a defines for the calls GCC and clang make for
 * __builtin_sinf (decision N-a). tests/math_cases.h makes a test of sinf
 * and of cosf, which checks both forms on every case of the function in
 * tests/data/math_trig_cases.h. "build/math-sweep -c sinf cosf" wrote that
 * file: the special values and subnormals of every function of one float;
 * huge arguments, the floats nearest pi/2, pi and 2pi, and those nearest a
 * multiple of pi/2 over the whole range, where the reduced argument is
 * smallest; the edge of the reduction; the last floats whose sine is the
 * float and whose cosine is 1; and the inputs whose exact results lie
 * nearest a halfway point between two floats, the hardest to round, which
 * "build/math-sweep -h" found over every float. Each case holds the
 * correctly rounded result, by the host's long double function. These
 * functions are correctly rounded, so the bound here is 0 ulps: a case
 * passes only with the expected bits, or with a quiet NaN for a NaN.
 * tools/math-sweep.c's bound is 1 ulp, as it compares with the host's
 * float functions, which glibc does not round correctly.
 *
 * test_sincosf_cases checks both forms of sincosf on the same cases: the
 * sine of a case of sinf, and the cosine of one of cosf, must be its
 * result, and the other result lc_cosf's or lc_sinf's bits.
 * test_sample_hashes then hashes each function's results on 2^18 floats
 * spread over all of them, as "build/math-sweep -e 18" does, and compares
 * the hash with the one the sweep printed on x86_64: on aarch64 that
 * checks the same bits, on a sample, without the sweep's oracle. The tests
 * after it check the symmetries, the small arguments, the NaNs, and that
 * the builtins call these functions.
 */

#include "test.h"
#include <lightc/math.h>

/* The standard names, which no lightc header declares. */
float sinf(float);
float cosf(float);
void sincosf(float, float *, float *);

/* The functions, X(KIND, NAME, ULPS, RULE), as tools/math-sweep.c lists
 * them but for the bound, and their cases: tests/math_cases.h makes a
 * test of each. */
#define MATH_FUNCTIONS(X)                   \
    X(F_F,   sinf,       0, NAN_QUIET)      \
    X(F_F,   cosf,       0, NAN_QUIET)
#define MATH_CASES_FILE "data/math_trig_cases.h"
#include "math_cases.h"

#define COUNT(a) (sizeof (a) / sizeof (a)[0])

/* --- sincosf on the cases of sinf and cosf --- */

/* Both forms of sincosf, on every case of sinf and of cosf: the result of
 * the case, sine or cosine, by math_cases.h's rule, and the other result
 * the bits of lc_cosf or lc_sinf. */
static void test_sincosf_cases(void) {
    int found = 0;
    math_shown = 0;
    for (const math_case_f_f *c = math_f_f_cases; c->lib; c++) {
        bool sine = c->lib == sinf;
        if (!sine && c->lib != cosf) continue;
        found++;
        volatile uint32_t x = c->x;
        float v = lc_float_from_bits(x), lib_sine, lib_cosine, lc_sine, lc_cosine;
        sincosf(v, &lib_sine, &lib_cosine);
        lc_sincosf(v, &lc_sine, &lc_cosine);
        uint64_t in[1] = { c->x };
        math_check_float(sine ? "sincosf's sine" : "sincosf's cosine", in, 1, 0, NAN_QUIET,
                         lc_float_to_bits(sine ? lib_sine : lib_cosine),
                         lc_float_to_bits(sine ? lc_sine : lc_cosine), c->r);
        uint32_t other = lc_float_to_bits(sine ? lc_cosf(v) : lc_sinf(v));
        TEST_ASSERT_EQ(lc_float_to_bits(sine ? lib_cosine : lib_sine), other);
        TEST_ASSERT_EQ(lc_float_to_bits(sine ? lc_cosine : lc_sine), other);
    }
    TEST_ASSERT(found > 0);
}

/* --- The bits on a sample of every float --- */

/* tools/math-sweep.c's hash of one result of a function of one float. */
static uint64_t sweep_hash(uint32_t x, uint32_t result) {
    if ((result & 0x7fffffffu) > 0x7f800000u) result = 0x7fc00000u;   /* every NaN as one */
    uint64_t h = ((uint64_t)x * 0x9e3779b97f4a7c15u * 0xc2b2ae3d27d4eb4fu) ^ result;
    h *= 0xbf58476d1ce4e5b9u;
    return h ^ (h >> 31);
}

/* The hashes "build/math-sweep -e 18 sinf cosf sincosf" printed on x86_64,
 * of the inputs i * 0x9e3779b1 for i below 2^18. sincosf's is the sum of
 * the hashes of its two results, so of sinf's and cosf's. */
#define SINF_HASH    0xd882419d4afbb858u
#define COSF_HASH    0xbc779055f1af96aeu
#define SINCOSF_HASH 0x94f9d1f33cab4f06u

static const struct {
    const char *name;
    float     (*lib)(float);
    float     (*lc)(float);
    uint64_t    hash;
} samples[] = {
    { "sinf", sinf, lc_sinf, SINF_HASH },
    { "cosf", cosf, lc_cosf, COSF_HASH },
};

static void print_hashes(const char *name, uint64_t lib, uint64_t lc, uint64_t want) {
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
        if (lib != samples[f].hash || lc != samples[f].hash) print_hashes(samples[f].name, lib, lc, samples[f].hash);
        TEST_ASSERT_EQ(lib, samples[f].hash);
        TEST_ASSERT_EQ(lc, samples[f].hash);
    }
    uint64_t lib = 0, lc = 0;
    for (uint32_t i = 0; i < (1u << 18); i++) {
        uint32_t x = i * 0x9e3779b1u;
        float s, c;
        sincosf(lc_float_from_bits(x), &s, &c);
        lib += sweep_hash(x, lc_float_to_bits(s)) + sweep_hash(x, lc_float_to_bits(c));
        lc_sincosf(lc_float_from_bits(x), &s, &c);
        lc += sweep_hash(x, lc_float_to_bits(s)) + sweep_hash(x, lc_float_to_bits(c));
    }
    if (lib != SINCOSF_HASH || lc != SINCOSF_HASH) print_hashes("sincosf", lib, lc, SINCOSF_HASH);
    TEST_ASSERT_EQ(lib, (uint64_t)SINCOSF_HASH);
    TEST_ASSERT_EQ(lc, (uint64_t)SINCOSF_HASH);
}

/* --- Symmetries and small arguments --- */

/* sin(-x) is -sin(x) and cos(-x) is cos(x), bit for bit, in each form, on
 * 2^16 floats spread over all of them but the NaNs. */
static void test_symmetries(void) {
    for (uint32_t i = 0; i < (1u << 16); i++) {
        uint32_t x = (i * 0x9e3779b1u) & 0x7fffffffu;
        if (x > 0x7f800000u) continue;
        float v = lc_float_from_bits(x), n = lc_float_from_bits(x | 0x80000000u);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_sinf(n)), lc_float_to_bits(lc_sinf(v)) ^ 0x80000000u);
        TEST_ASSERT_EQ(lc_float_to_bits(sinf(n)), lc_float_to_bits(sinf(v)) ^ 0x80000000u);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_cosf(n)), lc_float_to_bits(lc_cosf(v)));
        TEST_ASSERT_EQ(lc_float_to_bits(cosf(n)), lc_float_to_bits(cosf(v)));
    }
}

static volatile uint32_t small_inputs[] = {
    0x00000000u, 0x00000001u, 0x007fffffu, 0x00800000u, 0x0c000000u, 0x2f800000u,
    0x39000000u, 0x397fffffu, 0x39800000u,
};

/* The sine of a float of magnitude up to 2^-12 is that float, -0 for -0,
 * and its cosine is 1; past 2^-12 the cosine is below 1. */
static void test_small_arguments(void) {
    for (size_t i = 0; i < 2 * COUNT(small_inputs); i++) {
        uint32_t x = small_inputs[i / 2] | (i % 2 ? 0x80000000u : 0);
        float v = lc_float_from_bits(x), s, c;
        TEST_ASSERT_EQ(lc_float_to_bits(lc_sinf(v)), x);
        TEST_ASSERT_EQ(lc_float_to_bits(sinf(v)), x);
        TEST_ASSERT_EQ(lc_float_to_bits(lc_cosf(v)), 0x3f800000u);
        TEST_ASSERT_EQ(lc_float_to_bits(cosf(v)), 0x3f800000u);
        lc_sincosf(v, &s, &c);
        TEST_ASSERT_EQ(lc_float_to_bits(s), x);
        TEST_ASSERT_EQ(lc_float_to_bits(c), 0x3f800000u);
    }
    volatile uint32_t past = 0x39800001u;                /* the float after 2^-12 */
    TEST_ASSERT_EQ(lc_float_to_bits(lc_cosf(lc_float_from_bits(past))), 0x3f7fffffu);
}

/* --- NaNs and infinities --- */

static volatile uint32_t nan_inputs[] = {
    0x7fc00000u, 0xffc00000u, 0x7fa00000u, 0xff800001u, 0x7fffffffu, 0x7f800000u, 0xff800000u,
};

static bool quiet_nan(float x) {
    return lc_float_isnan(x) && (lc_float_to_bits(x) & 0x00400000u);
}

/* A NaN in, signalling or quiet, and an infinity of either sign, give a
 * quiet NaN out, from every form, sincosf's two results too. */
static void test_nans(void) {
    for (size_t i = 0; i < COUNT(nan_inputs); i++) {
        float x = lc_float_from_bits(nan_inputs[i]), s = 0.0f, c = 0.0f;
        TEST_ASSERT(quiet_nan(lc_sinf(x)) && quiet_nan(sinf(x)));
        TEST_ASSERT(quiet_nan(lc_cosf(x)) && quiet_nan(cosf(x)));
        lc_sincosf(x, &s, &c);
        TEST_ASSERT(quiet_nan(s) && quiet_nan(c));
        s = c = 0.0f;
        sincosf(x, &s, &c);
        TEST_ASSERT(quiet_nan(s) && quiet_nan(c));
    }
}

/* --- The builtins --- */

static volatile float builtin_inputs[] = { 0.5f, -3.25f, 1e5f, -0x1p100f, 0x1p-140f, 7.0f };

/* GCC and clang turn __builtin_sinf into a call to sinf, and so on, which
 * links to liblightc.a's, the lc_ function under its standard name; at -O2
 * both join the sine and the cosine of x below into one call of sincosf.
 * clang has __builtin_sincosf only from 20 on, so before that sincosf
 * itself is called. */
static void test_builtins_call_these(void) {
    for (size_t i = 0; i < COUNT(builtin_inputs); i++) {
        float x = builtin_inputs[i], s, c;
        TEST_ASSERT_EXACT(__builtin_sinf(x), lc_sinf(x));
        TEST_ASSERT_EXACT(__builtin_cosf(x), lc_cosf(x));
#if __has_builtin(__builtin_sincosf)
        __builtin_sincosf(x, &s, &c);
#else
        sincosf(x, &s, &c);
#endif
        TEST_ASSERT_EXACT(s, lc_sinf(x));
        TEST_ASSERT_EXACT(c, lc_cosf(x));
    }
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    MATH_RUN_TESTS()

    TEST_RUN(test_sincosf_cases);
    TEST_RUN(test_sample_hashes);
    TEST_RUN(test_symmetries);
    TEST_RUN(test_small_arguments);
    TEST_RUN(test_nans);
    TEST_RUN(test_builtins_call_these);
    return test_main();
}
