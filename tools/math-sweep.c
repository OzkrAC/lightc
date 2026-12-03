/*
 * math-sweep — lightc's math functions against the host's libm, and its
 * decimal parsers against the host's strtod and strtof.
 *
 * For each function of the table below, this compares lightc's results
 * with the oracle's, the host libm's function of the same name (decision
 * N-d: this tool, unlike the library and its tests, links libc and libm).
 * It compares two forms of each: the library's function of the standard
 * name, floorf, as GCC calls it, and the lc_ function of <lightc/math.h>,
 * lc_floorf, as a program on lightc compiles it. A float function of one
 * argument is checked on all 2^32 floats. One of two arguments is checked
 * on every float as the first, each paired with two second arguments,
 * one of a list of special values and one drawn from the float. fmaf, and
 * every double function, are checked on random samples, drawn from kinds
 * of input that reach their hard cases, the same samples whatever the
 * threads. So is powf, of the kind F_FFR, on random pairs drawn to reach
 * its hard regions.
 *
 * ninja math-sweep builds it, as build/math-sweep, from this file twice
 * and the library's math objects, which tools/math-objects.sh renames:
 * floorf becomes lightc_floorf, so that libm's floorf stays the oracle.
 * Compiled with -DMATH_SWEEP_LC and the library's flags, this file is
 * freestanding, and wraps each lc_ function in an extern sweep_lc_NAME;
 * its calls to standard names are renamed too, so that a builtin that GCC
 * did not inline lands in lightc's function, not in libm's. Compiled
 * without it, the rest of this file is the tool, a hosted program. Neither
 * ninja, ninja test nor the library builds it.
 *
 * What is compared, by the RULE of a function's line:
 *
 *   NAN_QUIET  the bits, but a NaN result matches any NaN of the oracle's,
 *              and lightc's must be quiet;
 *   NAN_BITS   the bits, NaNs too: fabsf and copysignf only change the
 *              sign bit;
 *   MIN, MAX   NAN_QUIET, but for two zeros lightc's rule stands for the
 *              oracle's, which C leaves open: -0 from fmin if either is -0,
 *              +0 from fmax if either is +0;
 *   SATURATE   lrintf: for a NaN 0, and for 2^63 and beyond LONG_MAX or
 *              LONG_MIN, lightc's rule, where C gives no value;
 *
 * and ULPS, the most ulps lightc may be from the oracle, is 0 for the
 * exact functions, which then must give the oracle's bits. The ulp distance
 * is test.h's: the steps between two finite values of a type, +0 and -0
 * being one; an infinity matches only itself. A zero matches only a value
 * of its own sign: never the other zero, whatever the bound, and a nonzero
 * value only within the bound and of the zero's sign. So the oracle's -0
 * passes a result of -2^-149 under a bound of 1, but not +0 or +2^-149
 * under any bound, and an oracle's 2^-149 passes +0 but not -0. Two nonzero
 * values are as far apart as the steps between them, across zero too:
 * 2^-149 and -2^-149 are 2. frexpf's exponent must be the oracle's too.
 * sincosf, of kind V_FPP, is checked on every float: each of its two
 * results against the oracle's sincosf, by its rule and bound, and both
 * against the bits of lightc's sinf and cosf (PAIRS below), which it must
 * give.
 * For F_FFR, a pair where both forms are beyond the bound of the oracle
 * still passes when they give the correctly rounded result by the
 * reference, the host's long double function (EXTRAS below), which then
 * stands for the oracle: glibc's powf gives the largest float for some
 * pairs whose exact power rounds to infinity. The line counts such pairs
 * "by the reference".
 *
 * Each line reports, for a function, the inputs checked, the mismatches of
 * each form, how many lightc's rule decided, the largest ulp distance, a
 * hash of the library form's results and the time. The hash is the same
 * on any machine that gives the same results, with every NaN counted as
 * one value, as NaN payloads differ between the arches: nightly runs
 * compare it between x86_64 and aarch64. A mismatch prints its inputs and
 * results, the first few of each function. The exit status is 1 when any
 * function had a mismatch.
 *
 * The compiler helpers of src/compiler_rt.c, which convert _Float16 and
 * __bf16 and count bits, are swept too, after the functions: each on every
 * input it takes, or on samples where an input has 64 bits, against the
 * CPU's instruction for it where there is one and a reference written here
 * where not, bit for bit. A NAME may be a helper's, such as __truncsfhf2,
 * and -l lists them after the functions. "The compiler helpers" below says
 * how.
 *
 * lc_parse_f64 and lc_parse_f32 of src/parse.c are swept last, against
 * strtod and strtof, on the hard cases of tests/data/parse_float_cases.h
 * and on random texts: "The decimal parsers" below says how. A NAME may be
 * a parser's, and -l lists them after the helpers.
 *
 * .github/workflows/nightly.yml runs the whole sweep each night through
 * ci/math-sweep.sh, on x86_64 and on a native aarch64 runner, and fails
 * when the hash of a function, a helper or a parser differs between the
 * two.
 *
 * Usage:
 *   build/math-sweep [-t THREADS] [-n LOG2] [-e LOG2] [-s SEED] [-r] [-h COUNT]
 *                    [NAME...]
 *       Sweep each NAME, or every function, helper and parser. THREADS
 *       defaults to the online CPUs. Random samples are 2^32 of fmaf, 2^30
 *       of each double function and 2^26 texts of each parser, or 2^LOG2
 *       of each with -n, drawn from SEED (default 1), and as many of
 *       powf's pairs as of fmaf's triples.
 *       -e takes 2^LOG2 first arguments, spread over all the floats,
 *       instead of every one (default 32), for a quick run; for F_FFR, it
 *       takes 2^LOG2 such first arguments, each with a second drawn from
 *       its index, in place of the random pairs. For a function
 *       with a reference (EXTRAS below), -r also counts the results of
 *       each form, and the oracle's, that are not the correctly rounded
 *       one, and -h prints the COUNT inputs, up to 64, whose exact results
 *       lie nearest a halfway point between two floats: the hardest to
 *       round, as a list for its EXTRAS line. A function with a bound
 *       above 0 also reports how many of its results are not the oracle's.
 *   build/math-sweep -l
 *       List the functions, their kinds and their rules, then the
 *       helpers and the parsers.
 *   build/math-sweep -c [NAME...] > FILE
 *       Print the hard cases of each NAME, or of every function, as a
 *       header of lines that a suite includes through tests/math_cases.h:
 *       the inputs of each kind's list below, and of the function's own
 *       list in EXTRAS, each with the oracle's result, or lightc's rule
 *       where that stands for it, or for a function with a reference the
 *       correctly rounded result by the reference; NaNs are written as
 *       the default quiet NaN but for NAN_BITS. Each file of tests/data/
 *       is the output of "build/math-sweep -c" with the names of its
 *       suite's MATH_FUNCTIONS, in that order, on x86_64, and its first
 *       lines name them: tests/data/math_exact_cases.h for
 *       tests/test_math_exact.c and tests/data/math_exp_cases.h for
 *       tests/test_math_exp.c.
 *       tests/data/math_trig_cases.h is that of tests/test_math_trig.c,
 *       for sinf and cosf; -c prints no case of sincosf, which that suite
 *       checks on theirs.
 *       tests/data/math_hyp_cases.h, for tests/test_math_hyp.c, holds
 *       powf's pairs, of F_FFR, as CASE_F_FF lines.
 *
 * A new function, of a kind below, takes a line in SWEEP_FUNCTIONS: its
 * standard name, which must be both libm's and the one lightc defines, its
 * bound and its rule. Its lc_ form must be lc_NAME, and its object one
 * that configure's sweep edges rename. A new kind takes a wrapper, a
 * declaration, a sweep and a case printer below. A function of one float
 * may also take a line in EXTRAS: a reference, from which -r and -h tell
 * how its results round, and inputs of its own for -c, such as its
 * overflow and underflow thresholds.
 */

/* --- The functions: X(KIND, NAME, ULPS, RULE) ---
 *
 * The kinds, by their result and arguments:
 *   F_F   float (float)            D_D    double (double)
 *   L_F   long (float)             F_FE   float (float, int *)
 *   F_FI  float (float, int)       F_FF   float (float, float)
 *   D_DD  double (double, double)  F_FFF  float (float, float, float)
 *   D_DDD double (double, double, double)
 *   F_FFR float (float, float), on random pairs: powf
 *   V_FPP void (float, float *, float *): two results of one float, as
 *         sincosf gives sin x and cos x; PAIRS below names the two
 *         functions of the table whose bits they must be.
 */
#define SWEEP_FUNCTIONS(X)                  \
    X(F_F,   sqrtf,      0, NAN_QUIET)      \
    X(F_F,   floorf,     0, NAN_QUIET)      \
    X(F_F,   ceilf,      0, NAN_QUIET)      \
    X(F_F,   truncf,     0, NAN_QUIET)      \
    X(F_F,   roundf,     0, NAN_QUIET)      \
    X(F_F,   rintf,      0, NAN_QUIET)      \
    X(F_F,   nearbyintf, 0, NAN_QUIET)      \
    X(F_F,   fabsf,      0, NAN_BITS)       \
    X(L_F,   lrintf,     0, SATURATE)       \
    X(F_FE,  frexpf,     0, NAN_QUIET)      \
    X(F_FI,  ldexpf,     0, NAN_QUIET)      \
    X(F_FI,  scalbnf,    0, NAN_QUIET)      \
    X(F_FF,  copysignf,  0, NAN_BITS)       \
    X(F_FF,  fminf,      0, MIN)            \
    X(F_FF,  fmaxf,      0, MAX)            \
    X(F_FFF, fmaf,       0, NAN_QUIET)      \
    X(D_D,   sqrt,       0, NAN_QUIET)      \
    X(D_D,   floor,      0, NAN_QUIET)      \
    X(D_D,   ceil,       0, NAN_QUIET)      \
    X(D_D,   trunc,      0, NAN_QUIET)      \
    X(D_D,   round,      0, NAN_QUIET)      \
    X(D_D,   rint,       0, NAN_QUIET)      \
    X(D_D,   nearbyint,  0, NAN_QUIET)      \
    X(D_DD,  fmin,       0, MIN)            \
    X(D_DD,  fmax,       0, MAX)            \
    X(D_DDD, fma,        0, NAN_QUIET)      \
    X(F_F,   expf,       1, NAN_QUIET)      \
    X(F_F,   exp2f,      1, NAN_QUIET)      \
    X(F_F,   logf,       1, NAN_QUIET)      \
    X(F_F,   log2f,      1, NAN_QUIET)      \
    X(F_F,   sinf,       1, NAN_QUIET)      \
    X(F_F,   cosf,       1, NAN_QUIET)      \
    X(V_FPP, sincosf,    1, NAN_QUIET)      \
    X(F_F,   tanhf,      2, NAN_QUIET)      \
    X(F_F,   erff,       2, NAN_QUIET)      \
    X(F_F,   log1pf,     2, NAN_QUIET)      \
    X(F_F,   expm1f,     2, NAN_QUIET)      \
    X(F_FFR, powf,       2, NAN_QUIET)

#if defined(MATH_SWEEP_LC)

/* --- The lc_ forms, compiled as a program on lightc compiles them --- */

#include <lightc/math.h>

#define WRAP_F_F(name)   float sweep_lc_##name(float x) { return lc_##name(x); }
#define WRAP_D_D(name)   double sweep_lc_##name(double x) { return lc_##name(x); }
#define WRAP_L_F(name)   long sweep_lc_##name(float x) { return lc_##name(x); }
#define WRAP_F_FE(name)  float sweep_lc_##name(float x, int *e) { return lc_##name(x, e); }
#define WRAP_F_FI(name)  float sweep_lc_##name(float x, int n) { return lc_##name(x, n); }
#define WRAP_F_FF(name)  float sweep_lc_##name(float x, float y) { return lc_##name(x, y); }
#define WRAP_D_DD(name)  double sweep_lc_##name(double x, double y) { return lc_##name(x, y); }
#define WRAP_F_FFF(name) float sweep_lc_##name(float x, float y, float z) { return lc_##name(x, y, z); }
#define WRAP_D_DDD(name) double sweep_lc_##name(double x, double y, double z) { return lc_##name(x, y, z); }
#define WRAP_V_FPP(name) void sweep_lc_##name(float x, float *a, float *b) { lc_##name(x, a, b); }
#define WRAP_F_FFR(name) WRAP_F_FF(name)

#define WRAP(kind, name, ulps, rule) WRAP_##kind(name)
SWEEP_FUNCTIONS(WRAP)

/* The decimal parsers of src/parse.c, for the tool, which includes no
 * header of lightc: the error, or -1 when .value is not 0 as parse.h says
 * it is, and the result's bits. */
#include <lightc/parse.h>

int sweep_lc_parse_f64(const char *text, size_t length, uint64_t *bits);
int sweep_lc_parse_f32(const char *text, size_t length, uint64_t *bits);

int sweep_lc_parse_f64(const char *text, size_t length, uint64_t *bits) {
    double value;
    lc_result r = lc_parse_f64(text, length, &value);
    *bits = lc_double_to_bits(value);
    return r.value != 0 ? -1 : r.error;
}

int sweep_lc_parse_f32(const char *text, size_t length, uint64_t *bits) {
    float value;
    lc_result r = lc_parse_f32(text, length, &value);
    *bits = lc_float_to_bits(value);
    return r.value != 0 ? -1 : r.error;
}

#else

/* --- The tool --- */

#include <errno.h>
#include <float.h>
#include <gnu/libc-version.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* lightc's two forms of each: lightc_NAME is the library's NAME, renamed,
 * and sweep_lc_NAME wraps lc_NAME. */
#define DECLARE_F_F(name)   float lightc_##name(float); float sweep_lc_##name(float);
#define DECLARE_D_D(name)   double lightc_##name(double); double sweep_lc_##name(double);
#define DECLARE_L_F(name)   long lightc_##name(float); long sweep_lc_##name(float);
#define DECLARE_F_FE(name)  float lightc_##name(float, int *); float sweep_lc_##name(float, int *);
#define DECLARE_F_FI(name)  float lightc_##name(float, int); float sweep_lc_##name(float, int);
#define DECLARE_F_FF(name)  float lightc_##name(float, float); float sweep_lc_##name(float, float);
#define DECLARE_D_DD(name)  double lightc_##name(double, double); double sweep_lc_##name(double, double);
#define DECLARE_F_FFF(name) float lightc_##name(float, float, float); \
                            float sweep_lc_##name(float, float, float);
#define DECLARE_D_DDD(name) double lightc_##name(double, double, double); \
                            double sweep_lc_##name(double, double, double);
#define DECLARE_V_FPP(name) void lightc_##name(float, float *, float *); \
                            void sweep_lc_##name(float, float *, float *);
/* glibc's sincosf, which <math.h> declares only under _GNU_SOURCE. */
void sincosf(float, float *, float *);
#define DECLARE_F_FFR(name) DECLARE_F_FF(name)
#define DECLARE(kind, name, ulps, rule) DECLARE_##kind(name)
SWEEP_FUNCTIONS(DECLARE)

enum { F_F, D_D, L_F, F_FE, F_FI, F_FF, D_DD, F_FFF, D_DDD, F_FFR };
enum { V_FPP = F_FFR + 1 };
enum { NAN_QUIET, NAN_BITS, MIN, MAX, SATURATE };

static const char *const kind_names[] = {
    "float(float)", "double(double)", "long(float)", "float(float, int *)",
    "float(float, int)", "float(float, float)", "double(double, double)",
    "float(float, float, float)", "double(double, double, double)",
    "float(float, float), sampled",
    "void(float, float *, float *)",
};
static const char *const rule_names[] = { "NAN_QUIET", "NAN_BITS", "MIN", "MAX", "SATURATE" };

typedef void (*any_function)(void);

typedef struct {
    const char  *name;
    int          kind;
    unsigned     ulps;
    int          rule;
    any_function lightc;    /* the library's function of the name */
    any_function lc;        /* the lc_ function */
    any_function oracle;    /* libm's */
} function;

#define ENTRY(kind_, name_, ulps_, rule_)                                   \
    { .name = #name_, .kind = kind_, .ulps = ulps_, .rule = rule_,          \
      .lightc = (any_function)lightc_##name_,                               \
      .lc = (any_function)sweep_lc_##name_, .oracle = (any_function)name_ },
static const function functions[] = { SWEEP_FUNCTIONS(ENTRY) };
#define FUNCTION_COUNT (sizeof functions / sizeof functions[0])

/* --- Bits --- */

static uint32_t fbits(float x) { uint32_t u; memcpy(&u, &x, 4); return u; }
static float ffrom(uint32_t u) { float x; memcpy(&x, &u, 4); return x; }
static uint64_t dbits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static double dfrom(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }

static bool fnan(uint32_t u) { return (u & 0x7fffffffu) > 0x7f800000u; }
static bool dnan(uint64_t u) { return (u & 0x7fffffffffffffffu) > 0x7ff0000000000000u; }

/* splitmix64: a sample's inputs come from its own seed alone. */
static uint64_t next_random(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

static uint64_t mix(uint64_t x) {
    uint64_t state = x;
    return next_random(&state);
}

/* A result's part of a function's hash: the sum of these over its inputs,
 * which does not depend on the order the threads take them in. */
static inline uint64_t hash_of(const uint64_t in[3], uint64_t n, uint64_t out) {
    uint64_t h = ((in[0] * 0x9e3779b97f4a7c15u + in[1]) * 0xc2b2ae3d27d4eb4fu + in[2] + n) ^ out;
    h *= 0xbf58476d1ce4e5b9u;
    return h ^ (h >> 31);
}

/* --- What one chunk of a sweep found --- */

#define KEPT 4

typedef struct {
    uint64_t in[3];     /* the arguments' bits */
    int      n;         /* the int argument of F_FI */
    int      form;      /* 0: the library's function, 1: the lc_ one */
    uint64_t got, want;
    int      got_e, want_e;
} mismatch;

/* An input of -h, and how far its exact result lies from a halfway
 * point, as a fraction of the distance between the two floats. */
typedef struct {
    uint32_t x;
    double   distance;
} hard_input;

typedef struct {
    uint64_t inputs;
    uint64_t mismatches[2];
    uint64_t by_rule;       /* inputs where lightc's rule stood for the oracle */
    uint64_t by_reference;  /* F_FFR: where the reference showed the oracle wrong */
    uint64_t max_ulps;
    uint64_t hash;
    int      kept;
    mismatch first[KEPT];
    uint64_t differ;            /* within the bound, but not the oracle's bits */
    uint64_t not_rounded[3];    /* -r: not correctly rounded, of each form and the oracle */
    uint64_t undecided;         /* -r: inputs the reference does not decide */
    hard_input *hard;           /* -h: the hardest inputs, nearest first */
    int      hard_kept;
    uint64_t unpaired;          /* V_FPP: results that are not their pair function's bits */
} tally;

/* Distance in ulps between two finite values of the same width, given as
 * magnitudes and signs. */
static uint64_t ulp_distance(uint64_t a, bool a_negative, uint64_t b, bool b_negative) {
    if (a_negative != b_negative) return a + b;
    return a > b ? a - b : b - a;
}

/* Whether a float result `got` passes against `want`, by the function's
 * rule and bound; *ulps is their distance when both are finite and pass the
 * test of zeros' signs. That test leaves two different values at least 1
 * step apart. */
static bool float_passes(const function *f, uint32_t got, uint32_t want, uint64_t *ulps) {
    *ulps = 0;
    if (f->rule == NAN_BITS) return got == want;
    if (fnan(got) || fnan(want)) return fnan(got) && fnan(want) && (got & 0x00400000u);
    if (got == want) return true;
    uint32_t ag = got & 0x7fffffffu, aw = want & 0x7fffffffu;
    if (ag == 0x7f800000u || aw == 0x7f800000u) return false;
    if ((ag == 0 || aw == 0) && (got >> 31) != (want >> 31)) return false;   /* a zero of the other sign */
    *ulps = ulp_distance(ag, got >> 31, aw, want >> 31);
    return *ulps <= f->ulps;
}

static bool double_passes(const function *f, uint64_t got, uint64_t want, uint64_t *ulps) {
    *ulps = 0;
    if (f->rule == NAN_BITS) return got == want;
    if (dnan(got) || dnan(want)) return dnan(got) && dnan(want) && (got & 0x0008000000000000u);
    if (got == want) return true;
    uint64_t ag = got & 0x7fffffffffffffffu, aw = want & 0x7fffffffffffffffu;
    if (ag == 0x7ff0000000000000u || aw == 0x7ff0000000000000u) return false;
    if ((ag == 0 || aw == 0) && (got >> 63) != (want >> 63)) return false;   /* a zero of the other sign */
    *ulps = ulp_distance(ag, got >> 63, aw, want >> 63);
    return *ulps <= f->ulps;
}

/* The bits a hash takes of a result: every NaN as one. */
static uint64_t float_canonical(uint32_t u) { return fnan(u) ? 0x7fc00000u : u; }
static uint64_t double_canonical(uint64_t u) { return dnan(u) ? 0x7ff8000000000000u : u; }

static void record(tally *t, int form, const uint64_t in[3], int n,
                   uint64_t got, uint64_t want, int got_e, int want_e) {
    t->mismatches[form]++;
    if (t->kept < KEPT) {
        mismatch *m = &t->first[t->kept++];
        memcpy(m->in, in, sizeof m->in);
        m->n = n;
        m->form = form;
        m->got = got;
        m->want = want;
        m->got_e = got_e;
        m->want_e = want_e;
    }
}

/* Checks the two forms' float results against the expected one. The
 * common case, both forms giving the expected bits and that not being a
 * signalling NaN, which no form passes for, is decided inline. */
[[gnu::noinline, gnu::cold]]
static void check_float_slowly(const function *f, tally *t, const uint64_t in[3], int n,
                               uint32_t want, uint32_t got0, uint32_t got1) {
    uint64_t ulps;
    if (!float_passes(f, got0, want, &ulps)) record(t, 0, in, n, got0, want, 0, 0);
    else {
        if (ulps > t->max_ulps) t->max_ulps = ulps;
        if (got0 != want && !(fnan(got0) && fnan(want))) t->differ++;
    }
    if (!float_passes(f, got1, want, &ulps)) record(t, 1, in, n, got1, want, 0, 0);
    else if (ulps > t->max_ulps) t->max_ulps = ulps;
}

[[gnu::always_inline]]
static inline void check_float(const function *f, tally *t, const uint64_t in[3], int n,
                               uint32_t want, uint32_t got0, uint32_t got1) {
    t->inputs++;
    t->hash += hash_of(in, (uint64_t)n, float_canonical(got0));
    bool signalling = (want & 0x7fc00000u) == 0x7f800000u && (want & 0x003fffffu);
    if (__builtin_expect(got0 == want && got1 == want && !signalling, 1)) return;
    check_float_slowly(f, t, in, n, want, got0, got1);
}

[[gnu::noinline, gnu::cold]]
static void check_double_slowly(const function *f, tally *t, const uint64_t in[3],
                                uint64_t want, uint64_t got0, uint64_t got1) {
    uint64_t ulps;
    if (!double_passes(f, got0, want, &ulps)) record(t, 0, in, 0, got0, want, 0, 0);
    else if (ulps > t->max_ulps) t->max_ulps = ulps;
    if (!double_passes(f, got1, want, &ulps)) record(t, 1, in, 0, got1, want, 0, 0);
    else if (ulps > t->max_ulps) t->max_ulps = ulps;
}

[[gnu::always_inline]]
static inline void check_double(const function *f, tally *t, const uint64_t in[3],
                                uint64_t want, uint64_t got0, uint64_t got1) {
    t->inputs++;
    t->hash += hash_of(in, 0, double_canonical(got0));
    bool signalling = (want & 0x7ff8000000000000u) == 0x7ff0000000000000u && (want & 0x0007ffffffffffffu);
    if (__builtin_expect(got0 == want && got1 == want && !signalling, 1)) return;
    check_double_slowly(f, t, in, want, got0, got1);
}

/* --- The expected results: the oracle's, or lightc's rule --- */

/* The expected result of a pair: the oracle's, `result`, but where
 * lightc's rule stands for it. */
static inline uint32_t expect_float_pair(const function *f, uint32_t x, uint32_t y, uint32_t result,
                                         tally *t) {
    if ((f->rule == MIN || f->rule == MAX) && ((x | y) & 0x7fffffffu) == 0) {
        t->by_rule++;
        return f->rule == MIN ? (x | y) : (x & y);
    }
    return result;
}

static inline uint64_t expect_double_pair(const function *f, uint64_t x, uint64_t y, uint64_t result,
                                          tally *t) {
    if ((f->rule == MIN || f->rule == MAX) && ((x | y) & 0x7fffffffffffffffu) == 0) {
        t->by_rule++;
        return f->rule == MIN ? (x | y) : (x & y);
    }
    return result;
}

static inline long expect_long(const function *f, uint32_t x, long result, tally *t) {
    uint32_t magnitude = x & 0x7fffffffu;
    if (f->rule == SATURATE && magnitude >= 0x5f000000u) {
        t->by_rule++;
        if (magnitude > 0x7f800000u) return 0;
        return x >> 31 ? LONG_MIN : LONG_MAX;
    }
    return result;
}

/* --- Inputs --- */

/*
 * The second arguments of a float pair: each float, as the first, is
 * paired with two. One is of the kind its hash picks, of six: +0, -0, a
 * quiet NaN with its sign bit set, a signalling NaN, x itself and -x;
 * the other is drawn from it. Over every x that makes each pair of a zero
 * or a NaN with each class of float, hundreds of millions of times, and
 * every sign of y, which is what fminf, fmaxf and copysignf decide on
 * besides comparing. tests/data/math_exact_cases.h has every pair of the
 * special values.
 */
static const uint32_t float_seconds[] = { 0x00000000u, 0x80000000u, 0xffc00000u, 0x7fa00000u };
#define FLOAT_SECONDS (sizeof float_seconds / sizeof float_seconds[0])
#define FLOAT_PAIRS 2

static uint32_t float_second(uint32_t x, unsigned j) {
    uint64_t r = mix(x);
    if (j == 1) return (uint32_t)(r >> 32);
    unsigned kind = (unsigned)(r % (FLOAT_SECONDS + 2));
    if (kind < FLOAT_SECONDS) return float_seconds[kind];
    return kind == FLOAT_SECONDS ? x : x ^ 0x80000000u;
}

/*
 * The powers of 2 of ldexpf and scalbnf: each float is paired with two.
 * One is of this list, picked by its hash: the ends of int and ±300, where
 * lightc clamps; where the largest float becomes subnormal and the
 * smallest infinite; where floats near 1 become subnormal or infinite;
 * small ones. The other is drawn from it, from -330 to 330.
 */
static const int float_scales[] = {
    -2147483647 - 1, -300, -278, -277, -150, -149, -126, -1, 0, 1, 127, 128, 277, 300, 2147483647,
};
#define FLOAT_SCALES (sizeof float_scales / sizeof float_scales[0])

static int float_scale(uint32_t x, unsigned j) {
    uint64_t r = mix(x);
    if (j == 1) return (int)((r >> 32) % 661) - 330;
    return float_scales[r % FLOAT_SCALES];
}

/* A random double of sign, biased exponent in [lo, hi] and fraction drawn. */
static uint64_t random_double(uint64_t *s, int lo, int hi) {
    uint64_t r = next_random(s);
    uint64_t e = (uint64_t)lo + next_random(s) % (uint64_t)(hi - lo + 1);
    return (r & 0x800fffffffffffffu) | (e << 52);
}

static uint32_t random_float(uint64_t *s, int lo, int hi) {
    uint64_t r = next_random(s);
    uint32_t e = (uint32_t)lo + (uint32_t)(next_random(s) % (uint64_t)(hi - lo + 1));
    return ((uint32_t)r & 0x807fffffu) | (e << 23);
}

/* A random odd integer of exactly `bits` bits. */
static uint64_t random_odd(uint64_t *s, int bits) {
    uint64_t r = next_random(s);
    if (bits < 64) r &= (UINT64_C(1) << bits) - 1;
    return r | 1 | (UINT64_C(1) << (bits - 1));
}

static int bit_length(uint64_t x) { return x ? 64 - __builtin_clzll(x) : 0; }

/* A double sample of a function of one argument, of kind i % 4: any bits;
 * a magnitude from 1/16 to 2^56, where rounding to an integer has work to
 * do; an integer plus a half, give or take up to 2 ulps; an integer, give
 * or take up to 2 ulps. */
static uint64_t double_sample(uint64_t *s, uint64_t i) {
    switch (i % 4) {
    case 0:  return next_random(s);
    case 1:  return random_double(s, 1019, 1079);
    default: {
        int bits = 1 + (int)(next_random(s) % 53);
        uint64_t k = next_random(s) >> (64 - bits);
        double v = (double)k + (i % 4 == 2 && bits < 53 ? 0.5 : 0.0);
        uint64_t u = dbits(v) + (uint64_t)((int64_t)(next_random(s) % 5) - 2);
        if (v == 0.0) u = next_random(s) % 5;
        return u | (next_random(s) & 0x8000000000000000u);
    }
    }
}

static const uint64_t double_specials[] = {
    0x0000000000000000u, 0x8000000000000000u, 0x0000000000000001u, 0x3ff0000000000000u,
    0xbff0000000000000u, 0x7fefffffffffffffu, 0x7ff0000000000000u, 0xfff0000000000000u,
    0x7ff8000000000000u, 0xfff8000000000000u, 0x7ff4000000000000u, 0x0010000000000000u,
};
#define DOUBLE_SPECIALS (sizeof double_specials / sizeof double_specials[0])

/* A pair of doubles of kind i % 4: any bits; any first and a special
 * second; a first and its neighbour, or its negation; two specials. */
static void double_pair_sample(uint64_t *s, uint64_t i, uint64_t *x, uint64_t *y) {
    *x = next_random(s);
    switch (i % 4) {
    case 0: *y = next_random(s); break;
    case 1: *y = double_specials[next_random(s) % DOUBLE_SPECIALS]; break;
    case 2: {
        uint64_t r = next_random(s) % 6;
        *y = r == 5 ? *x ^ 0x8000000000000000u : *x + r - 2;
        break;
    }
    default:
        *x = double_specials[next_random(s) % DOUBLE_SPECIALS];
        *y = double_specials[next_random(s) % DOUBLE_SPECIALS];
        break;
    }
}

/*
 * A triple for fmaf, of kind i % 6:
 *   0  any bits;
 *   1  factors near 1 and an addend near their product, which cancel;
 *   2  a product that is a tie: two odd integers whose product has
 *      exactly 25 bits, halfway between two floats, scaled; the addend 0,
 *      ±2^-149 or a float far below an ulp of the product, which decides
 *      the tie, the case that rounding twice gets wrong;
 *   3  the addend minus the product rounded to a float, give or take up to
 *      2 ulps: the result is the product's rounding error;
 *   4  a product of odd integers below 2^24, scaled to a multiple of
 *      2^-150, a tie at a subnormal's last bit, and a small addend;
 *   5  factors and addend near the largest float.
 */
static void float_triple_sample(uint64_t *s, uint64_t i, uint32_t in[3]) {
    switch (i % 6) {
    case 0:
        in[0] = (uint32_t)next_random(s);
        in[1] = (uint32_t)next_random(s);
        in[2] = (uint32_t)next_random(s);
        return;
    case 1: {
        in[0] = random_float(s, 107, 147);
        in[1] = random_float(s, 107, 147);
        int e = (int)((in[0] >> 23) & 0xff) + (int)((in[1] >> 23) & 0xff) - 127;
        int lo = e - 30 < 1 ? 1 : e - 30, hi = e + 5 > 254 ? 254 : e + 5;
        in[2] = random_float(s, lo, hi);
        return;
    }
    case 2: {
        uint64_t a, b;
        do {
            int bits_a = 2 + (int)(next_random(s) % 22);
            a = random_odd(s, bits_a);
            b = random_odd(s, 26 - bits_a - (int)(next_random(s) % 2));
        } while (bit_length(a * b) != 25 || bit_length(b) > 24);
        int sa = (int)(next_random(s) % 81) - 40, sb = (int)(next_random(s) % 81) - 40;
        float x = ldexpf((float)a, sa), y = ldexpf((float)b, sb);
        double p = (double)x * (double)y;
        int ep = ilogb(p);
        float z;
        switch (next_random(s) % 4) {
        case 0:  z = 0.0f; break;
        case 1:  z = ldexpf(1.0f, -149); break;
        case 2: {
            /* The draw of the exponent first, then the fraction's, each in
             * a statement of its own: C leaves the order of a call's
             * arguments open, and when both draws were arguments of one
             * call GCC took this order on x86_64 and the other on aarch64,
             * so the two arches swept other triples and their hashes
             * differed. Every draw here is so ordered. */
            int below = (int)(next_random(s) % 60);
            z = ldexpf(1.0f + (float)(next_random(s) % 1024) / 1024.0f, ep - 26 - below);
            break;
        }
        default: z = ldexpf(1.0f, ep - 24); break;
        }
        if (next_random(s) & 1) z = -z;
        if (next_random(s) & 1) x = -x;
        in[0] = fbits(x); in[1] = fbits(y); in[2] = fbits(z);
        return;
    }
    case 3: {
        in[0] = random_float(s, 64, 190);
        in[1] = random_float(s, 64, 190);
        float p = (float)((double)ffrom(in[0]) * (double)ffrom(in[1]));
        in[2] = (fbits(-p) + (uint32_t)(next_random(s) % 5)) - 2;
        return;
    }
    case 4: {
        uint64_t a, b;
        do {
            a = random_odd(s, 1 + (int)(next_random(s) % 12));
            b = random_odd(s, 1 + (int)(next_random(s) % 12));
        } while (a * b >= (UINT64_C(1) << 24));
        int k = (int)(next_random(s) % 41) - 20;
        float x = ldexpf((float)a, -75 + k), y = ldexpf((float)b, -75 - k);
        uint32_t z = (uint32_t)(next_random(s) % 8);
        if (next_random(s) & 1) z |= 0x80000000u;
        if (next_random(s) & 1) x = -x;
        in[0] = fbits(x); in[1] = fbits(y); in[2] = z;
        return;
    }
    default:
        in[0] = random_float(s, 180, 254);
        in[1] = random_float(s, 60, 127);
        in[2] = random_float(s, 200, 254);
        return;
    }
}

/* A triple for fma, of the same kinds as fmaf's, with 54-bit ties, ties
 * at 2^-1075, and a double's ranges. */
static void double_triple_sample(uint64_t *s, uint64_t i, uint64_t in[3]) {
    switch (i % 6) {
    case 0:
        in[0] = next_random(s);
        in[1] = next_random(s);
        in[2] = next_random(s);
        return;
    case 1: {
        in[0] = random_double(s, 1023 - 300, 1023 + 300);
        in[1] = random_double(s, 1023 - 300, 1023 + 300);
        int e = (int)((in[0] >> 52) & 0x7ff) + (int)((in[1] >> 52) & 0x7ff) - 1023;
        int lo = e - 110 < 1 ? 1 : e - 110, hi = e + 5 > 2046 ? 2046 : e + 5;
        in[2] = random_double(s, lo, hi);
        return;
    }
    case 2: {
        uint64_t a, b;
        unsigned __int128 p;
        do {
            int bits_a = 2 + (int)(next_random(s) % 51);
            a = random_odd(s, bits_a);
            b = random_odd(s, 55 - bits_a - (int)(next_random(s) % 2));
            p = (unsigned __int128)a * b;
        } while (bit_length((uint64_t)(p >> 1)) != 53 || bit_length(b) > 53);
        int sa = (int)(next_random(s) % 801) - 400, sb = (int)(next_random(s) % 801) - 400;
        double x = ldexp((double)a, sa), y = ldexp((double)b, sb);
        int ep = sa + sb + 53;
        double z;
        switch (next_random(s) % 4) {
        case 0:  z = 0.0; break;
        case 1:  z = ldexp(1.0, -1074); break;
        case 2: {
            /* The exponent's draw first, as in fmaf's. */
            int below = (int)(next_random(s) % 200);
            z = ldexp(1.0 + (double)(next_random(s) % 1024) / 1024.0, ep - 55 - below);
            break;
        }
        default: z = ldexp(1.0, ep - 53); break;
        }
        if (next_random(s) & 1) z = -z;
        if (next_random(s) & 1) x = -x;
        in[0] = dbits(x); in[1] = dbits(y); in[2] = dbits(z);
        return;
    }
    case 3: {
        in[0] = random_double(s, 1023 - 500, 1023 + 500);
        in[1] = random_double(s, 1023 - 500, 1023 + 500);
        double p = dfrom(in[0]) * dfrom(in[1]);
        in[2] = (dbits(-p) + next_random(s) % 5) - 2;
        return;
    }
    case 4: {
        uint64_t a, b;
        do {
            a = random_odd(s, 1 + (int)(next_random(s) % 26));
            b = random_odd(s, 1 + (int)(next_random(s) % 26));
        } while (bit_length(a) + bit_length(b) > 53 || a * b >= (UINT64_C(1) << 52));
        int k = (int)(next_random(s) % 201) - 100;
        double x = ldexp((double)a, -537 + k), y = ldexp((double)b, -538 - k);
        uint64_t z = next_random(s) % 8;
        if (next_random(s) & 1) z |= 0x8000000000000000u;
        if (next_random(s) & 1) x = -x;
        in[0] = dbits(x); in[1] = dbits(y); in[2] = z;
        return;
    }
    default:
        in[0] = random_double(s, 1800, 2046);
        in[1] = random_double(s, 900, 1023);
        in[2] = random_double(s, 1900, 2046);
        return;
    }
}

/* --- powf's pairs: F_FFR --- */

/*
 * A pair for powf, of kind i % 8:
 *   0  any bits;
 *   1  x positive, of any exponent, and y such that y log2 x, the log2 of
 *      the result, is drawn from -152 to 130: every result from 0 through
 *      the subnormals to infinity, as y rounded to a float leaves it;
 *   2  x within 2^-7 of 1, down to its neighbours, and y as in 1, which is
 *      then large;
 *   3  x below 0 and y an integer near the y of 1, odd or even;
 *   4  as 1, with the log2 within 2^-10 of where the result overflows,
 *      becomes subnormal, or rounds to 2^-149 or to 0: 128, -126, -149 and
 *      -150;
 *   5  y an integer from -32 to 32 but 0, and x of either sign with 1 to 12
 *      significant bits: results that are exact, or halfway between two
 *      floats;
 *   6  x and y from a list of special values, or one of them any bits;
 *   7  y a common power, from a list, and x any bits.
 */
static const uint32_t pow_specials[] = {
    0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x00800000u, 0x3e800000u, 0x3f000000u,
    0xbf000000u, 0x3f800000u, 0xbf800000u, 0x3f800001u, 0x3f7fffffu, 0xbf800001u, 0x3fc00000u,
    0xbfc00000u, 0x40000000u, 0xc0000000u, 0x40400000u, 0xc0400000u, 0x4b000001u, 0xcb000001u,
    0x4b800000u, 0x4b800001u, 0xcb800001u, 0x7f7fffffu, 0xff7fffffu, 0x7f800000u, 0xff800000u,
    0x7fc00000u, 0xffc00000u, 0x7fa00000u,
};
#define POW_SPECIALS (sizeof pow_specials / sizeof pow_specials[0])

static const float pow_common[] = {
    2.0f, 3.0f, 4.0f, 0.5f, -0.5f, -1.0f, -2.0f, 1.0f / 3, 1.5f, 0.25f, 10.0f, -0.75f,
};
#define POW_COMMON (sizeof pow_common / sizeof pow_common[0])

/* A positive finite float, neither 0 nor 1, of any exponent. */
static uint32_t pow_base(uint64_t *s) {
    uint32_t u;
    do u = (uint32_t)next_random(s) & 0x7fffffffu; while (u >= 0x7f800000u || u == 0x3f800000u || u == 0);
    return u;
}

/* log2 x, by lightc's log2f, correctly rounded: unlike the host's log2,
 * it gives the same bits on every arch, and so do the pairs. */
static double pow_log2(float x) {
    return (double)lightc_log2f(x);
}

/* The float y near t / log2 x, so that x^y is about 2^t. */
static float pow_exponent(float x, double t) {
    return (float)(t / pow_log2(x));
}

static void pow_pair_sample(uint64_t *s, uint64_t i, uint32_t *x, uint32_t *y) {
    double t = -152 + (double)(next_random(s) % (UINT64_C(282) << 20)) * 0x1p-20;
    switch (i % 8) {
    case 0:
        *x = (uint32_t)next_random(s);
        *y = (uint32_t)next_random(s);
        return;
    case 1:
        *x = pow_base(s);
        *y = fbits(pow_exponent(ffrom(*x), t));
        return;
    case 2: {
        int bits = 1 + (int)(next_random(s) % 16);
        float d = (float)(1 + (next_random(s) >> (64 - bits)));
        float v = next_random(s) & 1 ? 1.0f + d * 0x1p-23f : 1.0f - d * 0x1p-24f;
        *x = fbits(v);
        *y = fbits(pow_exponent(v, t));
        return;
    }
    case 3: {
        uint32_t u = pow_base(s);
        double n = nearbyint(t / pow_log2(ffrom(u))) + (double)(next_random(s) & 1);
        *x = u | 0x80000000u;
        *y = fbits((float)n);
        return;
    }
    case 4: {
        static const double edges[] = { 128, -126, -149, -150 };
        /* The edge's draw first, then the offset's, in two statements:
         * C leaves the order of the operands of + open. */
        double edge = edges[next_random(s) % 4];
        edge += ((double)(next_random(s) % 2049) - 1024) * 0x1p-20;
        *x = pow_base(s);
        *y = fbits(pow_exponent(ffrom(*x), edge));
        return;
    }
    case 5: {
        int n = (int)(next_random(s) % 64) - 32;
        if (n >= 0) n++;
        int b = 1 + (int)(next_random(s) % 12);
        uint64_t m = random_odd(s, b);
        int range = 120 / (n < 0 ? -n : n);
        int e = (int)(next_random(s) % (uint64_t)(2 * range + 1)) - range - (b - 1);
        float v = ldexpf((float)m, e);
        *x = fbits(v) | (uint32_t)(next_random(s) & 1) << 31;
        *y = fbits((float)n);
        return;
    }
    case 6:
        *x = pow_specials[next_random(s) % POW_SPECIALS];
        *y = pow_specials[next_random(s) % POW_SPECIALS];
        switch (next_random(s) % 4) {
        case 0: *x = (uint32_t)next_random(s); break;
        case 1: *y = (uint32_t)next_random(s); break;
        default: break;
        }
        return;
    default:
        *x = (uint32_t)next_random(s);
        *y = fbits(pow_common[next_random(s) % POW_COMMON]);
        return;
    }
}

/*
 * The second argument that -e pairs with first argument number i, by
 * integer operations alone, as tests/test_math_hyp.c computes it: of kind
 * h % 4, an integer from -16 to 16; a float from 2^-6 up to 32, of either
 * sign; a half-integer from -15.5 to 15.5; or any bits.
 */
static uint32_t spread_second(uint32_t i) {
    uint32_t h = i * 0x85ebca6bu;
    h ^= h >> 15;
    h *= 0xc2b2ae35u;
    h ^= h >> 13;
    switch (h & 3) {
    case 0:  return fbits((float)((int32_t)((h >> 2) % 33) - 16));
    case 1:  return ((h & 4) << 29) | ((121 + (h >> 3) % 11) << 23) | (h >> 9);
    case 2:  return fbits((float)((int32_t)((h >> 2) % 32) - 16) + 0.5f);
    default: return h * 0x9e3779b1u;
    }
}

/* --- Per function: a reference and inputs of its own --- */

/*
 * EXTRAS has a line for a function of one float that has one or both of:
 *
 *   a reference, the host's long double function of the same name, whose
 *   values, of 64 bits on x86_64 and 113 on aarch64, are far more precise
 *   than a float. The float nearest one is the correctly rounded result,
 *   unless the value lies within 2^-60 of itself from a halfway point
 *   between two floats, which the reference's own error, a few of its
 *   ulps, could cross: that input is undecided. -r and -h use it, and -c
 *   writes its result in place of the oracle's, so that a suite can check
 *   a correctly rounded function's cases bit for bit;
 *
 *   inputs of its own, which -c prints after those of its kind, each as it
 *   is: its thresholds, the edges of its branches, and the inputs that -h
 *   found hardest to round.
 */

/* expf: the last finite result and the first infinite one, at 88.7228;
 * the last normal result and the first subnormal one, at -87.3365; the
 * last of 2^-149 and the first 0, at -103.972; the edges of its branches,
 * at 88, 89, -104, and where src/math_exp.c starts to round to odd, at
 * -87.3311; and the hardest to round. */
static const uint32_t expf_inputs[] = {
    0x42b17217u, 0x42b17218u, 0xc2aeac4fu, 0xc2aeac50u, 0xc2cff1b4u, 0xc2cff1b5u,
    0x42b00000u, 0x42afffffu, 0x42b20000u, 0x42b1ffffu, 0xc2b00000u, 0xc2d00000u, 0xc2cfffffu,
    0xc2aea989u, 0xc2aea98au,
    /* the hardest to round, nearest first, by "-h 24" */
    0xc16912cdu, 0xbbf0edf1u, 0xc2b2e798u, 0x377eff81u, 0xbae0e25cu, 0xb3000000u,
    0x39c6be5bu, 0x38e69cc1u, 0x383a3ef1u, 0x3d1a274eu, 0x40315b33u, 0x4001b249u,
    0x39e5bb1du, 0x36fdffc1u, 0x4288942bu, 0x367bffe1u, 0x35f7fff1u, 0x356ffff9u,
    0x337fffffu, 0x33800000u, 0x343fffffu, 0x34dffffdu, 0xbc2a461au, 0x3fe67199u,
};

/* exp2f: 128 and below it, -126, -149, -150 and around them, halves
 * between the subnormals, and the hardest to round. */
static const uint32_t exp2f_inputs[] = {
    0x43000000u, 0x42ffffffu, 0xc2fc0000u, 0xc2fc0001u, 0xc2fbffffu, 0xc3150000u, 0xc3150001u,
    0xc3160000u, 0xc315ffffu, 0xc3160001u, 0xc3158000u, 0xc2ff0000u, 0xc3008000u,
    /* the hardest to round, nearest first, by "-h 24" */
    0xb52d1f9au, 0xbcf3a937u, 0x3b429d37u, 0xb8d3d026u, 0xbaec2b40u, 0x3a07857cu,
    0x3c02a9adu, 0x36879cf7u, 0xbe1f29deu, 0x33b8aa3bu, 0x3dc9abe2u, 0xb466d4cbu,
    0xb338aa3bu, 0xb8bbd3a2u, 0xb5160a52u, 0xbcaf4d02u, 0x3d036455u, 0xbae36f38u,
    0x3b53aa14u, 0x37e338ebu, 0x3a0b4316u, 0xb8acad70u, 0xb63b8cf0u,
};

/* logf and log2f: around 1, the edges of the interval that holds it, of
 * the reduction's range at 0.70703125 and twice that, and the hardest to
 * round. */
static const uint32_t logf_inputs[] = {
    0x3f7ffffeu, 0x3f800002u, 0x3f7f0000u, 0x3f7effffu, 0x3f810000u, 0x3f80ffffu,
    0x3f350000u, 0x3f34ffffu, 0x3fb50000u, 0x3fb4ffffu, 0x402df854u, 0x41200000u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x65d890d3u, 0x4c5d65a5u, 0x4d604ebeu, 0x41178febu, 0x1f116ab8u, 0x66a8c860u,
    0x3c413d3au, 0x6f31a8ecu, 0x38dcbe38u, 0x4665a9a6u, 0x5ee8984eu, 0x3bf86ef0u,
    0x79e7ec37u, 0x0dc8bba4u, 0x2c4c24b7u, 0x111c87f8u, 0x1a8446cbu, 0x464d5b2bu,
    0x66abbd63u, 0x2e492984u, 0x4e85f412u, 0x29fd22f8u, 0x28e3fa26u, 0x29e6126bu,
};

static const uint32_t log2f_inputs[] = {
    0x3f7ffffeu, 0x3f800002u, 0x3f7f0000u, 0x3f7effffu, 0x3f810000u, 0x3f80ffffu,
    0x3f350000u, 0x3f34ffffu, 0x3fb50000u, 0x3fb4ffffu, 0x3fb504f3u, 0x41200000u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x3ea07ab9u, 0x002452a4u, 0x0048a548u, 0x00914a90u, 0x2fd54996u, 0x37ffc006u,
    0x003ae024u, 0x0075c048u, 0x00eb8090u, 0x2ff50f8cu, 0x00974467u, 0x3feddffdu,
    0x3d8d64deu, 0x37df57d9u, 0x37a9da4du, 0x00126379u, 0x3f442160u, 0x37ad9642u,
    0x3ef07492u, 0x3de485ebu, 0x3dde248eu, 0x37db1bd1u, 0x3f7e3274u, 0x3ea6a4a6u,
};

/*
 * sinf and cosf: the floats nearest pi/2, pi, 3pi/2 and 2pi, and their
 * neighbours; huge ones; the edge of src/math_trig.c's reduction at 2^-6;
 * the floats nearest a multiple of pi/2 over the whole range, where the
 * reduced argument is smallest and the result nearest 0, by
 * |x/(2pi/128) - k| for k a multiple of 64 for sinf and 32 more for cosf,
 * and the float nearest any multiple of 2pi/128 (0x6cf9be45); the last
 * floats whose result is x or 1, and the first that are not; and the
 * hardest to round.
 */
static const uint32_t sinf_inputs[] = {
    0x3fc90fdbu, 0x3fc90fdau, 0x40490fdbu, 0x40490fdau, 0x4096cbe4u, 0x40c90fdbu, 0x40c90fdau,
    0x7effffffu, 0x7e800000u, 0x7e967699u, 0x7f7ffffeu, 0x3c800000u, 0x3c7fffffu, 0x6cf9be45u,
    /* nearest a multiple of pi, nearest first */
    0x6ff9be45u, 0x5123e87fu, 0x7079be45u, 0x51a3e87fu, 0x43fce5f1u, 0x70f9be45u,
    0x6a9976f1u, 0x543146a6u, 0x66098498u, 0x5223e87fu, 0x447ce5f1u, 0x77d84625u,
    /* the last float whose sine is itself, and the next */
    0x39e89768u, 0x39e89769u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x73243f06u, 0xf3243f06u, 0x46199998u, 0xc6199998u, 0x55cafb2au, 0xd5cafb2au,
    0x67a9242bu, 0xe7a9242bu, 0x4371ade3u, 0xc371ade3u, 0x5f208d82u, 0xdf208d82u,
    0x7a5aacdbu, 0xfa5aacdbu, 0x6446cec0u, 0xe446cec0u, 0x79d1f6d3u, 0xf9d1f6d3u,
    0x61dfc847u, 0xe1dfc847u, 0x5dadd689u, 0xddadd689u, 0x4fb56937u, 0xcfb56937u,
};

static const uint32_t cosf_inputs[] = {
    0x3fc90fdbu, 0x3fc90fdau, 0x40490fdbu, 0x40490fdau, 0x40c90fdbu, 0x40c90fdau,
    0x7effffffu, 0x7e800000u, 0x7e967699u, 0x7f7ffffeu, 0x3c800000u, 0x3c7fffffu, 0x6cf9be45u,
    /* nearest an odd multiple of pi/2, nearest first: 3pi/2 among them */
    0x6f79be45u, 0x50a3e87fu, 0x437ce5f1u, 0x6a1976f1u, 0x53b146a6u, 0x65898498u,
    0x77584625u, 0x4c2332e9u, 0x4096cbe4u, 0x6c55da58u, 0x5c07bcd0u, 0x474d246fu,
    /* the float after 2^-12, the last whose cosine is 1, which is among the
     * hardest below */
    0x39800001u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x6115cb11u, 0xe115cb11u, 0x59443c0au, 0xd9443c0au, 0x5f18b878u, 0xdf18b878u,
    0x7a4b1a27u, 0xfa4b1a27u, 0x5922aa80u, 0xd922aa80u, 0x7908cd73u, 0xf908cd73u,
    0x61703976u, 0xe1703976u, 0x3c107fe6u, 0xbc107fe6u, 0x55e5235du, 0xd5e5235du,
    0x39800000u, 0xb9800000u, 0x424790ceu, 0xc24790ceu, 0x3a544395u, 0xba544395u,
};

/* tanhf: below 2^-12, where it is x, and 2^-12; where 2|x| reaches
 * ln2/128 and the reduction starts to use the table; the last float below
 * 1 and the first 1, at 9.01091; 10, from where it is 1; and the hardest to
 * round. */
static const uint32_t tanhf_inputs[] = {
    0x397fffffu, 0x39800000u, 0x3b317217u, 0x3b317218u, 0x41102cb3u, 0x41102cb4u, 0x411fffffu,
    0x41200000u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x3ac37de2u, 0xbac37de2u, 0x3eee0566u, 0xbeee0566u, 0x3cd41b91u, 0xbcd41b91u,
    0x40acb4d0u, 0xc0acb4d0u, 0x40c5e8cau, 0xc0c5e8cau, 0x3d7c3055u, 0xbd7c3055u,
    0x3c96ae2eu, 0xbc96ae2eu, 0x40a6ef82u, 0xc0a6ef82u, 0x3f20b67fu, 0xbf20b67fu,
    0x3ff8bc7eu, 0xbff8bc7eu, 0x4013cd84u, 0xc013cd84u, 0x3bc8b605u, 0xbbc8b605u,
};

/* erff: the subnormals' last and the normals' first, where the result is
 * rounded to odd below; 1/8, where the odd polynomial gives way to the
 * intervals, and the edges of some intervals; the last float below 1 and
 * the first 1, at 3.91921; 3.9375, from where it is 1; and the hardest to
 * round. */
static const uint32_t erff_inputs[] = {
    0x007fffffu, 0x00800000u, 0x3dffffffu, 0x3e000000u, 0x3e7fffffu, 0x3e800000u, 0x3f7fffffu,
    0x3f800000u, 0x3fbfffffu, 0x3fc00000u, 0x407ad444u, 0x407ad445u, 0x407bffffu, 0x407c0000u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x3940ead6u, 0xb940ead6u, 0x39c0057du, 0xb9c0057du, 0x358e9d2du, 0xb58e9d2du,
    0x36aea466u, 0xb6aea466u, 0x00aa320cu, 0x80aa320cu, 0x3b25a39du, 0xbb25a39du,
    0x3f043a75u, 0xbf043a75u, 0x37ee85c4u, 0xb7ee85c4u, 0x3425c046u, 0xb425c046u,
    0x3aa60e18u, 0xbaa60e18u, 0x3c7c9e9fu, 0xbc7c9e9fu, 0x35023216u, 0xb5023216u,
};

/* log1pf: -1, where it is -infinity, and above it; below 2^-25, where it is
 * x, and 2^-25; the edges of the interval of 1 + x that holds 1, at -2^-8
 * and 2^-7; where 1 + x reaches 0.70703125 and its power of 2 changes;
 * 0.70703125 * 2^30, from where c - 1 is not exact; the largest float; and
 * the hardest to round. */
static const uint32_t log1pf_inputs[] = {
    0xbf7fffffu, 0xbf7ffffeu, 0x32ffffffu, 0x33000000u, 0xb2ffffffu, 0xb3000000u, 0xbb800000u,
    0xbb7fffffu, 0x3c000000u, 0x3bffffffu, 0xbe960000u, 0xbe95ffffu, 0x4e350000u, 0x4e34ffffu,
    0x7f7fffffu,
    /* the hardest to round, nearest first, by "-h 24", but for the two
     * that log1pl does not decide, 0x35400003 and 0xb53ffffd */
    0x65d890d3u, 0x3efd81adu, 0x3710001bu, 0xb70fffe5u, 0x55185f82u, 0x41078febu,
    0x66a8c860u, 0xbb0ec8c4u, 0x6f31a8ecu, 0x3770004bu, 0xb76fffb5u, 0x4665a5a6u,
    0x5ee8984eu, 0x79e7ec37u, 0x3ebe9143u, 0x3ddbfec3u, 0x464d572bu, 0x36dedaceu,
    0x66abbd63u, 0x5d800341u, 0x62b467bau, 0x5f64c24au,
};

/* expm1f: below 2^-25, where it is x, and 2^-25; where the reduction starts
 * to use the table, at ±ln2/128; the last float above -1 and the first -1,
 * at -17.3287; -18, from where it is -1; the last finite result and the
 * first infinite one, at 88.7228, and 89; 36.7314, from where h - 1 is not
 * exact; and the hardest to round. */
static const uint32_t expm1f_inputs[] = {
    0x32ffffffu, 0x33000000u, 0xb2ffffffu, 0xb3000000u, 0x3bb17217u, 0x3bb17218u, 0xbbb17217u,
    0xbbb17218u, 0xc18aa122u, 0xc18aa123u, 0xc18fffffu, 0xc1900000u, 0x42b17217u, 0x42b17218u,
    0x42b1ffffu, 0x42b20000u, 0x4212ecf0u, 0x4212ecf1u,
    /* the hardest to round, nearest first, by "-h 24" */
    0x3dc252ddu, 0x3a254e7au, 0x34ca62c1u, 0xb675cbfcu, 0x33b504f3u, 0xbb7b3b6cu,
    0x36322b1bu, 0xb3800000u, 0x40315b33u, 0x4001b249u, 0x37b61385u, 0x4288942bu,
    0x3b643f1bu, 0x350f1bbcu, 0x3b234e53u, 0x35c542deu, 0xc169ee19u, 0x3fe67199u,
    0x3cbc3c2au, 0x34000000u, 0x3b2401fdu, 0xbdb4065du, 0xbcde0d30u, 0x3e35bec5u,
};

/*
 * powf: pairs at its thresholds, the largest float and infinity, 2^-126,
 * 2^-149 and 0, through 2 and through 1 + 2^-23 with large powers; powers
 * of 2 to the extremes; x near 1 with large y of both signs; negative x
 * with odd and even integers, and with 1/3; subnormal x; and results
 * halfway between two floats, exactly: (1 + 2^-12)^2, 4097^2, 257^3, and
 * 66049^1.5, which is 257^3 too, and more of those below.
 */
static const uint32_t powf_pairs[][2] = {
    { 0x40000000u, 0x43000000u }, { 0x40000000u, 0x42ffffffu }, { 0x40000000u, 0xc2fc0000u },
    { 0x40000000u, 0xc2fc0001u }, { 0x40000000u, 0xc3150000u }, { 0x40000000u, 0xc3160000u },
    { 0x40000000u, 0xc3158000u }, { 0x40000000u, 0xc3154000u }, { 0x3f800001u, 0x4cb17218u },
    { 0x3f800001u, 0x4cb17217u }, { 0x3f800001u, 0xcd8a7fffu }, { 0x3f7fffffu, 0x4e317218u },
    { 0x3f7fffffu, 0xce317218u }, { 0x7f7fffffu, 0x3f800000u }, { 0x7f7fffffu, 0x3f000000u },
    { 0x7f7fffffu, 0xbf800000u }, { 0x00000001u, 0x3f000000u }, { 0x00000001u, 0xbf800000u },
    { 0x00000001u, 0xbe800000u }, { 0x00400000u, 0x3f800000u }, { 0x00800000u, 0xbf800000u },
    { 0xc0000000u, 0x40400000u }, { 0xc0000000u, 0x40000000u }, { 0xbf000000u, 0xc0400000u },
    { 0xc0400000u, 0x41700000u }, { 0xbf800000u, 0x4b800000u }, { 0xbf800000u, 0x4b7fffffu },
    { 0xc1000000u, 0x3eaaaaabu }, { 0xc0000000u, 0xc3150000u }, { 0xc0000000u, 0x43000000u },
    { 0xc0000000u, 0x42fe0000u }, { 0x3f800800u, 0x40000000u }, { 0x45800800u, 0x40000000u },
    { 0x43808000u, 0x40400000u }, { 0x47810080u, 0x3fc00000u }, { 0x3f3504f3u, 0x43000000u },
    { 0x41200000u, 0x42180000u }, { 0x41200000u, 0xc2340000u }, { 0x461c4000u, 0xbfa00000u },
    /* from the random pairs: exact powers halfway between two floats, of
     * y = 1.5, and 29^5 of y = 1.25; and a power above where it rounds to
     * infinity by 3.3e-12 of itself, which glibc rounds to the largest
     * float */
    { 0x4fc1cc80u, 0x3fc00000u }, { 0x16bf5880u, 0x3fc00000u }, { 0x156a7900u, 0x3fc00000u },
    { 0x3c93b480u, 0x3fc00000u }, { 0x4493b480u, 0x3fc00000u }, { 0x492cad10u, 0x3fa00000u },
    { 0x413a464fu, 0x42109487u },
};

typedef struct {
    const char     *name;
    long double   (*reference)(long double);
    const uint32_t *inputs;
    size_t          input_count;
    /* for F_FFR: the host's long double function of two arguments, and
     * pairs of its own */
    long double   (*reference2)(long double, long double);
    const uint32_t (*pairs)[2];
    size_t          pair_count;
    /* the function's value is never halfway between two floats, as
     * tanhf's: a reference value that is one is too near it to decide */
    bool            no_ties;
} extra;

#define EXTRA(name_, reference_, inputs_) \
    { .name = #name_, .reference = reference_, .inputs = inputs_, \
      .input_count = sizeof inputs_ / sizeof inputs_[0] }
static const extra extras[] = {
    EXTRA(expf, expl, expf_inputs),
    EXTRA(exp2f, exp2l, exp2f_inputs),
    EXTRA(logf, logl, logf_inputs),
    EXTRA(log2f, log2l, log2f_inputs),
    EXTRA(sinf, sinl, sinf_inputs),
    EXTRA(cosf, cosl, cosf_inputs),
    { .name = "tanhf", .reference = tanhl, .inputs = tanhf_inputs,
      .input_count = sizeof tanhf_inputs / sizeof tanhf_inputs[0], .no_ties = true },
    { .name = "erff", .reference = erfl, .inputs = erff_inputs,
      .input_count = sizeof erff_inputs / sizeof erff_inputs[0], .no_ties = true },
    { .name = "log1pf", .reference = log1pl, .inputs = log1pf_inputs,
      .input_count = sizeof log1pf_inputs / sizeof log1pf_inputs[0], .no_ties = true },
    { .name = "expm1f", .reference = expm1l, .inputs = expm1f_inputs,
      .input_count = sizeof expm1f_inputs / sizeof expm1f_inputs[0], .no_ties = true },
    { .name = "powf", .reference2 = powl, .pairs = powf_pairs,
      .pair_count = sizeof powf_pairs / sizeof powf_pairs[0] },
};

/* Each function's line of EXTRAS, or NULL: main fills it in. */
static const extra *extra_of_function[FUNCTION_COUNT];

static const extra *extra_of(const function *f) {
    return extra_of_function[f - functions];
}

/*
 * PAIRS has a line for each function of kind V_FPP: the two functions of
 * one float, of the table, whose bits its two results must be, as
 * sincosf's must be sinf's and cosf's. Its sweep checks each result
 * against the oracle's, by its rule and bound, and each form's results
 * against the library forms of those two, bit for bit, NaNs too: each
 * that differs is a mismatch. Its hash is that of its first results plus
 * that of its second, so the sum of its pair's hashes when it gives their
 * bits. -c prints no case of it: a suite checks it on its pair's cases.
 */
typedef struct {
    const char *name, *first, *second;
} pair;

static const pair pairs[] = {
    { "sincosf", "sinf", "cosf" },
};

static const function *find(const char *name);

/* The pair functions of a V_FPP function, which must be in the table. */
static void pair_of(const function *f, const function **first, const function **second) {
    for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        if (strcmp(pairs[i].name, f->name) != 0) continue;
        *first = find(pairs[i].first);
        *second = find(pairs[i].second);
        if (*first && *second && (*first)->kind == F_F && (*second)->kind == F_F) return;
    }
    fprintf(stderr, "math-sweep: no pair of functions of one float for %s in PAIRS\n", f->name);
    exit(2);
}

/* One result of a V_FPP function, `which` 0 for the first and 1 for the
 * second: check_float's checks of each form against the oracle's `want`,
 * which a mismatch keeps, and of each form's bits against `same`, its pair
 * function's. */
[[gnu::noinline, gnu::cold]]
static void check_pair_slowly(const function *f, tally *t, const uint64_t in[3], int which,
                              uint32_t want, uint32_t got0, uint32_t got1, uint32_t same) {
    uint64_t ulps;
    if (!float_passes(f, got0, want, &ulps)) record(t, 0, in, 0, got0, want, which, which);
    else {
        if (ulps > t->max_ulps) t->max_ulps = ulps;
        if (got0 != want && !(fnan(got0) && fnan(want))) t->differ++;
    }
    if (!float_passes(f, got1, want, &ulps)) record(t, 1, in, 0, got1, want, which, which);
    else if (ulps > t->max_ulps) t->max_ulps = ulps;
    if (got0 != same) { t->unpaired++; record(t, 0, in, 0, got0, same, which + 2, which + 2); }
    if (got1 != same) { t->unpaired++; record(t, 1, in, 0, got1, same, which + 2, which + 2); }
}

[[gnu::always_inline]]
static inline void check_pair(const function *f, tally *t, const uint64_t in[3], int which,
                              uint32_t want, uint32_t got0, uint32_t got1, uint32_t same) {
    t->inputs++;
    t->hash += hash_of(in, 0, float_canonical(got0));
    bool signalling = (want & 0x7fc00000u) == 0x7f800000u && (want & 0x003fffffu);
    if (__builtin_expect(got0 == want && got1 == want && got0 == same && !signalling, 1)) return;
    check_pair_slowly(f, t, in, which, want, got0, got1, same);
}

/*
 * The float nearest the reference's value at the float of bits `x`, ties
 * to even, or the default quiet NaN, with the sign of the value. In
 * *distance, how far the value lies from the nearest halfway point
 * between two floats, as a fraction of the distance between them: 0.5
 * for a float, and near 0 for a value that is hard to round. *undecided
 * when that is within 2^-60 of the value, and the value is neither a float
 * nor a halfway point: one of those, of 24 or 25 bits, is taken for the
 * exact value, as 2^-150 is exp2f(-150)'s, which ties to 0. For a function
 * whose EXTRAS line has no_ties, a halfway point is undecided too: log1pl
 * gives one for log1pf(0x1.800006p-21), which lies 2^-66 above it.
 */
static uint32_t reference_float(const extra *e, uint32_t x, double *distance, bool *undecided) {
    long double y = e->reference((long double)ffrom(x));
    *distance = 0.5;
    *undecided = false;
    if (isnan(y)) return 0x7fc00000u;
    uint32_t sign = signbit(y) ? 0x80000000u : 0;
    long double a = fabsl(y);
    if (isinf(a)) return sign | 0x7f800000u;
    float below = (float)a;                     /* then the float at or below a */
    if ((long double)below > a) below = nextafterf(below, 0.0f);
    long double low = below;
    long double high = below == FLT_MAX ? 0x1p128L : (long double)nextafterf(below, INFINITY);
    long double half = (low + high) / 2;        /* exact: a float has 24 bits */
    *distance = (double)(fabsl(a - half) / (high - low));
    *undecided = a != low && (a != half || e->no_ties) && fabsl(a - half) <= a * 0x1p-60L;
    uint32_t low_bits = fbits(below);
    bool up = a > half || (a == half && (low_bits & 1));
    return sign | (up ? low_bits + 1 : low_bits);   /* FLT_MAX's next is infinity */
}

/*
 * reference_float for F_FFR: the float nearest the reference's value at
 * the pair of floats of bits x and y, as near a halfway point, and whether
 * the value is too near one to decide. A signalling NaN gives the default
 * quiet NaN, also for y = ±0 and x = 1, as IEEE 754 has it: the reference
 * would see it quiet, converted to a long double, and give 1.
 */
static uint32_t reference_pair(const extra *e, uint32_t x, uint32_t y, double *distance, bool *undecided) {
    *distance = 0.5;
    *undecided = false;
    if (((x & 0x7fc00000u) == 0x7f800000u && (x & 0x003fffffu))
        || ((y & 0x7fc00000u) == 0x7f800000u && (y & 0x003fffffu)))
        return 0x7fc00000u;
    long double v = e->reference2((long double)ffrom(x), (long double)ffrom(y));
    if (isnan(v)) return 0x7fc00000u;
    uint32_t sign = signbit(v) ? 0x80000000u : 0;
    long double a = fabsl(v);
    if (isinf(a)) return sign | 0x7f800000u;
    float below = (float)a;
    if ((long double)below > a) below = nextafterf(below, 0.0f);
    long double low = below;
    long double high = below == FLT_MAX ? 0x1p128L : (long double)nextafterf(below, INFINITY);
    long double half = (low + high) / 2;
    *distance = (double)(fabsl(a - half) / (high - low));
    *undecided = a != low && a != half && fabsl(a - half) <= a * 0x1p-60L;
    uint32_t low_bits = fbits(below);
    bool up = a > half || (a == half && (low_bits & 1));
    return sign | (up ? low_bits + 1 : low_bits);
}

/* -r and -h, set by main. */
static bool check_rounding = false;
static int hardest_count = 0;
#define HARD_MAX 64

/* Whether `got` is the correctly rounded `correct`: any NaN for a NaN. */
static bool rounds_correctly(uint32_t got, uint32_t correct) {
    return fnan(correct) ? fnan(got) : got == correct;
}

/*
 * Keeps x among the hardest_count inputs nearest a halfway point, with
 * one input of each sign and fraction: x times a power of 2 is the same
 * case for log2f, whose results then share their fraction, and would fill
 * the list. Of two such inputs the nearer stays, or the smaller of two as
 * near, so that the list does not depend on the order of the inputs.
 */
static void keep_hard(tally *t, uint32_t x, double distance) {
    if (t->hard_kept == hardest_count && distance >= t->hard[t->hard_kept - 1].distance) return;
    for (int k = 0; k < t->hard_kept; k++) {
        if ((t->hard[k].x & 0x807fffffu) != (x & 0x807fffffu)) continue;
        if (t->hard[k].distance < distance || (t->hard[k].distance == distance && t->hard[k].x < x)) return;
        for (; k + 1 < t->hard_kept; k++) t->hard[k] = t->hard[k + 1];
        t->hard_kept--;
        break;
    }
    int i = t->hard_kept < hardest_count ? t->hard_kept++ : hardest_count - 1;
    for (; i > 0 && t->hard[i - 1].distance > distance; i--) t->hard[i] = t->hard[i - 1];
    t->hard[i] = (hard_input){ x, distance };
}

/* -r and -h on a block of a function of one float: its inputs v, the
 * results of each form, a and b, and the oracle's, o. */
static void check_reference(const extra *e, tally *t, unsigned m, const float *v,
                            const float *a, const float *b, const float *o) {
    for (unsigned k = 0; k < m; k++) {
        double distance;
        bool undecided;
        uint32_t correct = reference_float(e, fbits(v[k]), &distance, &undecided);
        if (check_rounding) {
            if (undecided) {
                t->undecided++;
            } else {
                t->not_rounded[0] += !rounds_correctly(fbits(a[k]), correct);
                t->not_rounded[1] += !rounds_correctly(fbits(b[k]), correct);
                t->not_rounded[2] += !rounds_correctly(fbits(o[k]), correct);
            }
        }
        if (hardest_count) keep_hard(t, fbits(v[k]), distance);
    }
}

/* --- Sweeps: one chunk of a function's inputs --- */

#define CHUNK_BITS 22
#define CHUNK (UINT64_C(1) << CHUNK_BITS)
#define SAMPLE_CHUNK (UINT64_C(1) << 16)
#define BLOCK 512

/* Random samples of each function of a random kind: of a float function
 * and of a double one. */
static uint64_t float_samples = UINT64_C(1) << 32;
static uint64_t double_samples = UINT64_C(1) << 30;

static uint64_t samples_of(const function *f) {
    return f->kind == F_FFF || f->kind == F_FFR ? float_samples : double_samples;
}

/* The floats a first argument takes: all 2^32, or 2^float_log2 of them
 * spread over every exponent, for a quicker run. */
static int float_log2 = 32;

static uint32_t float_input(uint64_t index) {
    return float_log2 == 32 ? (uint32_t)index : (uint32_t)index * 0x9e3779b1u;
}

static uint64_t float_chunk_size(void) {
    return float_log2 >= CHUNK_BITS ? CHUNK : UINT64_C(1) << float_log2;
}
static uint64_t seed = 1;

static uint64_t chunk_count(const function *f) {
    switch (f->kind) {
    case F_F: case L_F: case F_FE: case F_FI: case F_FF:
    case V_FPP:
        return float_log2 >= CHUNK_BITS ? UINT64_C(1) << (float_log2 - CHUNK_BITS) : 1;
    case F_FFR:
        if (float_log2 < 32) return float_log2 >= CHUNK_BITS ? UINT64_C(1) << (float_log2 - CHUNK_BITS) : 1;
        return (samples_of(f) + SAMPLE_CHUNK - 1) / SAMPLE_CHUNK;
    default:
        return (samples_of(f) + SAMPLE_CHUNK - 1) / SAMPLE_CHUNK;
    }
}

static void sweep_chunk(const function *f, uint64_t chunk, tally *t) {
    uint64_t in[3] = { 0, 0, 0 };
    uint64_t first = chunk << CHUNK_BITS;
    uint64_t state = mix(seed * 0x2545f4914f6cdd1du + (uint64_t)(f - functions) * 0x9e3779b97f4a7c15u
                         + chunk);
    /* The exhaustive kinds go through their inputs a block at a time, with
     * each function called in a loop of its own over the block. */
    uint64_t size = float_chunk_size();
    float v[BLOCK], w[BLOCK], ra[BLOCK], rb[BLOCK], ro[BLOCK];
    switch (f->kind) {
    case F_F: {
        float (*a)(float) = (float (*)(float))f->lightc;
        float (*b)(float) = (float (*)(float))f->lc;
        float (*o)(float) = (float (*)(float))f->oracle;
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned k = 0; k < m; k++) ro[k] = o(v[k]);
            for (unsigned k = 0; k < m; k++) ra[k] = a(v[k]);
            for (unsigned k = 0; k < m; k++) rb[k] = b(v[k]);
            for (unsigned k = 0; k < m; k++) {
                in[0] = fbits(v[k]);
                check_float(f, t, in, 0, fbits(ro[k]), fbits(ra[k]), fbits(rb[k]));
            }
            const extra *e = extra_of(f);
            if (e && e->reference && (check_rounding || hardest_count))
                check_reference(e, t, m, v, ra, rb, ro);
        }
        return;
    }
    case L_F: {
        long (*a)(float) = (long (*)(float))f->lightc;
        long (*b)(float) = (long (*)(float))f->lc;
        long (*o)(float) = (long (*)(float))f->oracle;
        long la[BLOCK], lb[BLOCK], lo[BLOCK];
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned k = 0; k < m; k++) lo[k] = o(v[k]);
            for (unsigned k = 0; k < m; k++) la[k] = a(v[k]);
            for (unsigned k = 0; k < m; k++) lb[k] = b(v[k]);
            for (unsigned k = 0; k < m; k++) {
                uint32_t x = fbits(v[k]);
                long want = expect_long(f, x, lo[k], t);
                in[0] = x;
                t->inputs++;
                if (la[k] != want) record(t, 0, in, 0, (uint64_t)la[k], (uint64_t)want, 0, 0);
                if (lb[k] != want) record(t, 1, in, 0, (uint64_t)lb[k], (uint64_t)want, 0, 0);
                t->hash += hash_of(in, 0, (uint64_t)la[k]);
            }
        }
        return;
    }
    case F_FE: {
        float (*a)(float, int *) = (float (*)(float, int *))f->lightc;
        float (*b)(float, int *) = (float (*)(float, int *))f->lc;
        float (*o)(float, int *) = (float (*)(float, int *))f->oracle;
        int ea[BLOCK], eb[BLOCK], eo[BLOCK];
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned k = 0; k < m; k++) { eo[k] = 0; ro[k] = o(v[k], &eo[k]); }
            for (unsigned k = 0; k < m; k++) { ea[k] = 0; ra[k] = a(v[k], &ea[k]); }
            for (unsigned k = 0; k < m; k++) { eb[k] = 0; rb[k] = b(v[k], &eb[k]); }
            for (unsigned k = 0; k < m; k++) {
                uint32_t want = fbits(ro[k]), got0 = fbits(ra[k]), got1 = fbits(rb[k]);
                uint64_t ulps;
                in[0] = fbits(v[k]);
                t->inputs++;
                if (!float_passes(f, got0, want, &ulps) || ea[k] != eo[k])
                    record(t, 0, in, 0, got0, want, ea[k], eo[k]);
                if (!float_passes(f, got1, want, &ulps) || eb[k] != eo[k])
                    record(t, 1, in, 0, got1, want, eb[k], eo[k]);
                t->hash += hash_of(in, (uint64_t)(uint32_t)ea[k], float_canonical(got0));
            }
        }
        return;
    }
    case F_FI: {
        float (*a)(float, int) = (float (*)(float, int))f->lightc;
        float (*b)(float, int) = (float (*)(float, int))f->lc;
        float (*o)(float, int) = (float (*)(float, int))f->oracle;
        int n[BLOCK];
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned j = 0; j < 2; j++) {
                for (unsigned k = 0; k < m; k++) n[k] = float_scale(fbits(v[k]), j);
                for (unsigned k = 0; k < m; k++) ro[k] = o(v[k], n[k]);
                for (unsigned k = 0; k < m; k++) ra[k] = a(v[k], n[k]);
                for (unsigned k = 0; k < m; k++) rb[k] = b(v[k], n[k]);
                for (unsigned k = 0; k < m; k++) {
                    in[0] = fbits(v[k]);
                    check_float(f, t, in, n[k], fbits(ro[k]), fbits(ra[k]), fbits(rb[k]));
                }
            }
        }
        return;
    }
    case F_FF: {
        float (*a)(float, float) = (float (*)(float, float))f->lightc;
        float (*b)(float, float) = (float (*)(float, float))f->lc;
        float (*o)(float, float) = (float (*)(float, float))f->oracle;
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned j = 0; j < FLOAT_PAIRS; j++) {
                for (unsigned k = 0; k < m; k++) w[k] = ffrom(float_second(fbits(v[k]), j));
                for (unsigned k = 0; k < m; k++) ro[k] = o(v[k], w[k]);
                for (unsigned k = 0; k < m; k++) ra[k] = a(v[k], w[k]);
                for (unsigned k = 0; k < m; k++) rb[k] = b(v[k], w[k]);
                for (unsigned k = 0; k < m; k++) {
                    in[0] = fbits(v[k]);
                    in[1] = fbits(w[k]);
                    uint32_t want = expect_float_pair(f, (uint32_t)in[0], (uint32_t)in[1], fbits(ro[k]), t);
                    check_float(f, t, in, 0, want, fbits(ra[k]), fbits(rb[k]));
                }
            }
        }
        return;
    }
    case F_FFF: {
        float (*a)(float, float, float) = (float (*)(float, float, float))f->lightc;
        float (*b)(float, float, float) = (float (*)(float, float, float))f->lc;
        float (*o)(float, float, float) = (float (*)(float, float, float))f->oracle;
        for (uint64_t i = 0; i < SAMPLE_CHUNK && chunk * SAMPLE_CHUNK + i < samples_of(f); i++) {
            uint32_t u[3];
            float_triple_sample(&state, i, u);
            float x = ffrom(u[0]), y = ffrom(u[1]), z = ffrom(u[2]);
            in[0] = u[0]; in[1] = u[1]; in[2] = u[2];
            check_float(f, t, in, 0, fbits(o(x, y, z)), fbits(a(x, y, z)), fbits(b(x, y, z)));
        }
        return;
    }
    case D_D: {
        double (*a)(double) = (double (*)(double))f->lightc;
        double (*b)(double) = (double (*)(double))f->lc;
        double (*o)(double) = (double (*)(double))f->oracle;
        for (uint64_t i = 0; i < SAMPLE_CHUNK && chunk * SAMPLE_CHUNK + i < samples_of(f); i++) {
            uint64_t x = double_sample(&state, i);
            double v = dfrom(x);
            in[0] = x;
            check_double(f, t, in, dbits(o(v)), dbits(a(v)), dbits(b(v)));
        }
        return;
    }
    case D_DD: {
        double (*a)(double, double) = (double (*)(double, double))f->lightc;
        double (*b)(double, double) = (double (*)(double, double))f->lc;
        double (*o)(double, double) = (double (*)(double, double))f->oracle;
        for (uint64_t i = 0; i < SAMPLE_CHUNK && chunk * SAMPLE_CHUNK + i < samples_of(f); i++) {
            uint64_t x, y;
            double_pair_sample(&state, i, &x, &y);
            double v = dfrom(x), w = dfrom(y);
            in[0] = x; in[1] = y;
            check_double(f, t, in, expect_double_pair(f, x, y, dbits(o(v, w)), t), dbits(a(v, w)), dbits(b(v, w)));
        }
        return;
    }
    case D_DDD: {
        double (*a)(double, double, double) = (double (*)(double, double, double))f->lightc;
        double (*b)(double, double, double) = (double (*)(double, double, double))f->lc;
        double (*o)(double, double, double) = (double (*)(double, double, double))f->oracle;
        for (uint64_t i = 0; i < SAMPLE_CHUNK && chunk * SAMPLE_CHUNK + i < samples_of(f); i++) {
            uint64_t u[3];
            double_triple_sample(&state, i, u);
            double x = dfrom(u[0]), y = dfrom(u[1]), z = dfrom(u[2]);
            in[0] = u[0]; in[1] = u[1]; in[2] = u[2];
            check_double(f, t, in, dbits(o(x, y, z)), dbits(a(x, y, z)), dbits(b(x, y, z)));
        }
        return;
    }
    case V_FPP: {
        void (*a)(float, float *, float *) = (void (*)(float, float *, float *))f->lightc;
        void (*b)(float, float *, float *) = (void (*)(float, float *, float *))f->lc;
        void (*o)(float, float *, float *) = (void (*)(float, float *, float *))f->oracle;
        const function *one, *two;
        pair_of(f, &one, &two);
        float (*p)(float) = (float (*)(float))one->lightc;
        float (*q)(float) = (float (*)(float))two->lightc;
        /* The first results in ra, rb, ro and rp, the second in sa, sb, so
         * and sq. */
        float rp[BLOCK], sa[BLOCK], sb[BLOCK], so[BLOCK], sq[BLOCK];
        for (uint64_t base = 0; base < size; base += BLOCK) {
            unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
            for (unsigned k = 0; k < m; k++) v[k] = ffrom(float_input(first + base + k));
            for (unsigned k = 0; k < m; k++) o(v[k], &ro[k], &so[k]);
            for (unsigned k = 0; k < m; k++) a(v[k], &ra[k], &sa[k]);
            for (unsigned k = 0; k < m; k++) b(v[k], &rb[k], &sb[k]);
            for (unsigned k = 0; k < m; k++) rp[k] = p(v[k]);
            for (unsigned k = 0; k < m; k++) sq[k] = q(v[k]);
            for (unsigned k = 0; k < m; k++) {
                in[0] = fbits(v[k]);
                check_pair(f, t, in, 0, fbits(ro[k]), fbits(ra[k]), fbits(rb[k]), fbits(rp[k]));
                check_pair(f, t, in, 1, fbits(so[k]), fbits(sa[k]), fbits(sb[k]), fbits(sq[k]));
            }
        }
        return;
    }
    case F_FFR: {
        float (*a)(float, float) = (float (*)(float, float))f->lightc;
        float (*b)(float, float) = (float (*)(float, float))f->lc;
        float (*o)(float, float) = (float (*)(float, float))f->oracle;
        const extra *e = extra_of(f);
        bool reference = check_rounding && e && e->reference2;
        /* -e's spread pairs, or random ones */
        uint64_t count = float_log2 < 32 ? size : SAMPLE_CHUNK;
        for (uint64_t i = 0; i < count && (float_log2 < 32 || chunk * SAMPLE_CHUNK + i < samples_of(f)); i++) {
            uint32_t x, y;
            if (float_log2 < 32) {
                x = float_input(first + i);
                y = spread_second((uint32_t)(first + i));
            } else {
                pow_pair_sample(&state, i, &x, &y);
            }
            float u = ffrom(x), v = ffrom(y);
            uint32_t got0 = fbits(a(u, v)), got1 = fbits(b(u, v)), want = fbits(o(u, v));
            in[0] = x; in[1] = y;
            /* Beyond the bound of the oracle, as glibc's powf is at the
             * largest float for some pairs whose exact power is above
             * where it rounds to infinity, both forms pass when they are
             * the correctly rounded result by the reference. */
            uint64_t ulps;
            if (e && e->reference2 && got0 == got1 && got0 != want && !float_passes(f, got0, want, &ulps)) {
                double distance;
                bool undecided;
                uint32_t correct = reference_pair(e, x, y, &distance, &undecided);
                if (!undecided && rounds_correctly(got0, correct)) {
                    want = got0;
                    t->by_reference++;
                }
            }
            check_float(f, t, in, 0, want, got0, got1);
            if (reference) {
                double distance;
                bool undecided;
                uint32_t correct = reference_pair(e, x, y, &distance, &undecided);
                if (undecided) {
                    t->undecided++;
                } else {
                    t->not_rounded[0] += !rounds_correctly(got0, correct);
                    t->not_rounded[1] += !rounds_correctly(got1, correct);
                    t->not_rounded[2] += !rounds_correctly(want, correct);
                }
            }
        }
        return;
    }
    }
}

/* --- Threads --- */

typedef struct {
    const function *f;
    uint64_t        chunks;
    atomic_uint_fast64_t next;
    tally          *tallies;    /* one per chunk */
} work;

static void *worker(void *arg) {
    work *w = arg;
    for (;;) {
        uint64_t chunk = atomic_fetch_add(&w->next, 1);
        if (chunk >= w->chunks) return NULL;
        sweep_chunk(w->f, chunk, &w->tallies[chunk]);
    }
}

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void print_value(int kind, uint64_t bits, int argument) {
    bool is_double = kind == D_D || kind == D_DD || kind == D_DDD;
    if (kind == L_F && argument < 0) {
        printf("%ld", (long)bits);
    } else if (is_double) {
        printf("0x%016llx (%a)", (unsigned long long)bits, dfrom(bits));
    } else {
        printf("0x%08x (%a)", (unsigned)bits, (double)ffrom((uint32_t)bits));
    }
}

static int argument_count(int kind) {
    switch (kind) {
    case F_FF: case D_DD: case F_FFR: return 2;
    case F_FFF: case D_DDD: return 3;
    default: return 1;
    }
}

static void print_mismatch(const function *f, const mismatch *m) {
    printf("    %s%s(", m->form ? "lc_" : "", f->name);
    for (int k = 0; k < argument_count(f->kind); k++) {
        if (k) printf(", ");
        print_value(f->kind, m->in[k], k);
    }
    if (f->kind == F_FI) printf(", %d", m->n);
    printf("): ");
    print_value(f->kind, m->got, -1);
    if (f->kind == F_FE) printf(" exponent %d", m->got_e);
    printf(", want ");
    print_value(f->kind, m->want, -1);
    if (f->kind == F_FE) printf(" exponent %d", m->want_e);
    if (f->kind == V_FPP) {
        static const char *const which[] = { "first", "second", "first, not its pair's bits",
                                             "second, not its pair's bits" };
        printf(" (%s)", which[m->got_e & 3]);
    }
    printf("\n");
}

/* Sweeps one function; whether it had no mismatch. */
static bool sweep(const function *f, int threads) {
    work w = { .f = f, .chunks = chunk_count(f) };
    atomic_init(&w.next, 0);
    w.tallies = calloc(w.chunks, sizeof *w.tallies);
    if (!w.tallies) { perror("calloc"); exit(2); }
    const extra *e = extra_of(f);
    bool hardest = hardest_count && e && e->reference && f->kind == F_F;
    hard_input *hard = NULL;
    if (hardest) {
        hard = calloc(w.chunks + 1, (size_t)hardest_count * sizeof *hard);
        if (!hard) { perror("calloc"); exit(2); }
        for (uint64_t c = 0; c < w.chunks; c++) w.tallies[c].hard = hard + c * (uint64_t)hardest_count;
    }
    double start = now();
    pthread_t *ids = calloc((size_t)threads, sizeof *ids);
    if (!ids) { perror("calloc"); exit(2); }
    for (int i = 0; i < threads; i++)
        if (pthread_create(&ids[i], NULL, worker, &w) != 0) { perror("pthread_create"); exit(2); }
    for (int i = 0; i < threads; i++) pthread_join(ids[i], NULL);
    double seconds = now() - start;

    tally all = { 0 };
    if (hardest) all.hard = hard + w.chunks * (uint64_t)hardest_count;
    int shown = 0;
    for (uint64_t c = 0; c < w.chunks; c++) {
        tally *t = &w.tallies[c];
        all.differ += t->differ;
        all.unpaired += t->unpaired;
        for (int k = 0; k < 3; k++) all.not_rounded[k] += t->not_rounded[k];
        all.undecided += t->undecided;
        for (int k = 0; k < t->hard_kept; k++) keep_hard(&all, t->hard[k].x, t->hard[k].distance);
        all.inputs += t->inputs;
        all.mismatches[0] += t->mismatches[0];
        all.mismatches[1] += t->mismatches[1];
        all.by_rule += t->by_rule;
        all.by_reference += t->by_reference;
        all.hash += t->hash;
        if (t->max_ulps > all.max_ulps) all.max_ulps = t->max_ulps;
        for (int k = 0; k < t->kept && shown < 8; k++, shown++) {
            if (!shown) printf("  %s: mismatches, the first in input order:\n", f->name);
            print_mismatch(f, &t->first[k]);
        }
    }
    printf("%-11s %12llu inputs  %llu mismatches, lc_%s %llu", f->name,
           (unsigned long long)all.inputs, (unsigned long long)all.mismatches[0], f->name,
           (unsigned long long)all.mismatches[1]);
    if (all.by_rule) printf("  (%llu by lightc's rule)", (unsigned long long)all.by_rule);
    if (all.by_reference) printf("  (%llu by the reference)", (unsigned long long)all.by_reference);
    if (f->ulps)
        printf("  max %llu ulp, %llu not the oracle's", (unsigned long long)all.max_ulps,
               (unsigned long long)all.differ);
    if (check_rounding && e && ((e->reference && f->kind == F_F) || (e->reference2 && f->kind == F_FFR)))
        printf("  not correctly rounded %llu, lc_%s %llu, oracle %llu, undecided %llu",
               (unsigned long long)all.not_rounded[0], f->name, (unsigned long long)all.not_rounded[1],
               (unsigned long long)all.not_rounded[2], (unsigned long long)all.undecided);
    if (f->kind == V_FPP) {
        const function *one, *two;
        pair_of(f, &one, &two);
        printf("  %llu not the bits of %s and %s", (unsigned long long)all.unpaired, one->name, two->name);
    }
    printf("  hash %016llx  %.1f s\n", (unsigned long long)all.hash, seconds);
    if (hardest) {
        printf("  %s: the %d inputs nearest a halfway point, by %s's reference, nearest first:\n",
               f->name, all.hard_kept, f->name);
        for (int k = 0; k < all.hard_kept; k++)
            printf("    0x%08xu, /* %a: %.3g */\n", all.hard[k].x, (double)ffrom(all.hard[k].x),
                   all.hard[k].distance);
    }
    fflush(stdout);
    free(ids);
    free(w.tallies);
    free(hard);
    return all.mismatches[0] == 0 && all.mismatches[1] == 0;
}

/* --- Hard cases --- */

/* Floats, each also negated: zeros, infinities and NaNs; subnormals and
 * the edge of the normals; around 0.5 and 1; halfway cases of each parity
 * and their neighbours; the last floats with a fraction, below 2^23, and
 * the first integers above; the edges of int and long; the largest
 * floats; squares and their neighbours. */
static const uint32_t float_cases[] = {
    0x00000000u, 0x7f800000u, 0x7fc00000u, 0x7fc00001u, 0x7fffffffu, 0x7f800001u, 0x7fbfffffu,
    0x00000001u, 0x00000002u, 0x00000003u, 0x003fffffu, 0x00400000u, 0x007fffffu,
    0x00800000u, 0x00800001u, 0x00ffffffu, 0x01000000u,
    0x3e800000u, 0x3effffffu, 0x3f000000u, 0x3f000001u, 0x3f3fffffu, 0x3f400000u,
    0x3f7fffffu, 0x3f800000u, 0x3f800001u,
    0x3fbfffffu, 0x3fc00000u, 0x3fc00001u, 0x40000000u, 0x401fffffu, 0x40200000u, 0x40200001u,
    0x40600000u, 0x40900000u, 0x41280000u, 0x41380000u,
    0x4a7fffffu, 0x4a800000u, 0x4a800001u, 0x4a800003u, 0x4afffffdu, 0x4afffffeu, 0x4affffffu,
    0x4b000000u, 0x4b000001u, 0x4b7fffffu, 0x4b800000u, 0x4b800001u,
    0x4effffffu, 0x4f000000u, 0x5effffffu, 0x5f000000u, 0x5f000001u, 0x7f000000u, 0x7f7fffffu,
    0x407fffffu, 0x40800000u, 0x40800001u, 0x41100000u, 0x3e800001u,
};

static const uint64_t double_cases[] = {
    0x0000000000000000u, 0x7ff0000000000000u, 0x7ff8000000000000u, 0x7ff8000000000001u,
    0x7fffffffffffffffu, 0x7ff0000000000001u, 0x7ff7ffffffffffffu,
    0x0000000000000001u, 0x0000000000000002u, 0x0000000000000003u, 0x0007ffffffffffffu,
    0x0008000000000000u, 0x000fffffffffffffu, 0x0010000000000000u, 0x0010000000000001u,
    0x3fd0000000000000u, 0x3fdfffffffffffffu, 0x3fe0000000000000u, 0x3fe0000000000001u,
    0x3fe7ffffffffffffu, 0x3fe8000000000000u, 0x3fefffffffffffffu, 0x3ff0000000000000u,
    0x3ff0000000000001u,
    0x3ff7ffffffffffffu, 0x3ff8000000000000u, 0x3ff8000000000001u, 0x4000000000000000u,
    0x4003ffffffffffffu, 0x4004000000000000u, 0x4004000000000001u, 0x400c000000000000u,
    0x4012000000000000u, 0x4025000000000000u, 0x4027000000000000u,
    0x431fffffffffffffu, 0x4320000000000000u, 0x4320000000000001u, 0x4320000000000003u,
    0x432ffffffffffffdu, 0x432ffffffffffffeu, 0x432fffffffffffffu, 0x4330000000000000u,
    0x4330000000000001u, 0x433fffffffffffffu, 0x4340000000000000u, 0x4340000000000001u,
    0x43dfffffffffffffu, 0x43e0000000000000u, 0x43e0000000000001u, 0x7fe0000000000000u,
    0x7fefffffffffffffu,
    0x400fffffffffffffu, 0x4010000000000000u, 0x4010000000000001u, 0x4022000000000000u,
};

/* Pairs: each of these with each. */
static const uint32_t float_pair_cases[] = {
    0x00000000u, 0x80000000u, 0x00000001u, 0x3f800000u, 0xbf800000u, 0x3fc00000u,
    0x7f7fffffu, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffc00000u, 0x7fa00000u,
};

static const uint64_t double_pair_cases[] = {
    0x0000000000000000u, 0x8000000000000000u, 0x0000000000000001u, 0x3ff0000000000000u,
    0xbff0000000000000u, 0x3ff8000000000000u, 0x7fefffffffffffffu, 0x7ff0000000000000u,
    0xfff0000000000000u, 0x7ff8000000000000u, 0xfff8000000000000u, 0x7ff4000000000000u,
};

/* ldexpf and scalbnf: each float with each power. */
static const uint32_t float_scale_cases[] = {
    0x00000000u, 0x80000000u, 0x00000001u, 0x00000003u, 0x007fffffu, 0x00800000u,
    0x00c00000u, 0x3f800000u, 0x3f800001u, 0xbfc00000u, 0x7f7fffffu, 0x7f800000u,
    0xff800000u, 0x7fc00000u, 0x7fa00000u,
};

static const int scale_cases[] = {
    -2147483647 - 1, -1000, -300, -278, -277, -276, -254, -253, -150, -149, -148, -127,
    -126, -125, -24, -1, 0, 1, 23, 127, 128, 253, 254, 276, 277, 278, 300, 1000, 2147483647,
};

/* fmaf: infinities and NaNs, which an infinite product or z decides; the
 * signs of zero results, also of a product that underflows; a product
 * beyond a float's range, with z that brings it back or an infinity;
 * ties, at the 25th bit and at a subnormal's last, with z that decides
 * them; and cancellations that leave the product's rounding error. */
static const uint32_t float_triple_cases[][3] = {
    { 0x7f800000u, 0x00000000u, 0x3f800000u }, { 0x00000000u, 0x7f800000u, 0x3f800000u },
    { 0x7f800000u, 0x3f800000u, 0xff800000u }, { 0x7f800000u, 0x3f800000u, 0x7f800000u },
    { 0xff800000u, 0x3f800000u, 0x7f800000u }, { 0x7f800000u, 0xbf800000u, 0x3f800000u },
    { 0x7fc00000u, 0x3f800000u, 0x3f800000u }, { 0x3f800000u, 0x7fc00000u, 0x3f800000u },
    { 0x3f800000u, 0x3f800000u, 0x7fc00000u }, { 0x7fa00000u, 0x3f800000u, 0x3f800000u },
    { 0x7f800000u, 0x00000000u, 0x7fc00000u }, { 0x3f800000u, 0x3f800000u, 0x7fa00000u },
    { 0x00000000u, 0x3f800000u, 0x00000000u }, { 0x80000000u, 0x3f800000u, 0x00000000u },
    { 0x80000000u, 0x3f800000u, 0x80000000u }, { 0x00000000u, 0xbf800000u, 0x80000000u },
    { 0x3f800000u, 0x3f800000u, 0xbf800000u }, { 0xbf800000u, 0x3f800000u, 0x3f800000u },
    { 0x0d800000u, 0x0d800000u, 0x00000000u }, { 0x8d800000u, 0x0d800000u, 0x00000000u },
    { 0x0d800000u, 0x8d800000u, 0x80000000u }, { 0x1a000000u, 0x1a000000u, 0x00000000u },
    { 0x1a000000u, 0x1a400000u, 0x00000000u }, { 0x1a000000u, 0x1a000000u, 0x00000001u },
    { 0x1a000000u, 0x1a000000u, 0x80000001u }, { 0x1a400000u, 0x1a400000u, 0x80000001u },
    { 0x7f7fffffu, 0x40000000u, 0xff800000u }, { 0x7f7fffffu, 0x7f7fffffu, 0x00000000u },
    { 0x7f7fffffu, 0x40000000u, 0xff7fffffu }, { 0x7f7fffffu, 0xc0000000u, 0x7f7fffffu },
    { 0x7f7fffffu, 0x3f800001u, 0x00000000u }, { 0x5f800000u, 0x5f800000u, 0xff000000u },
    { 0x40400000u, 0x4b000001u, 0x00000000u }, { 0x40400000u, 0x4b000001u, 0x00000001u },
    { 0x40400000u, 0x4b000001u, 0x80000001u }, { 0x40400000u, 0x4b000001u, 0x0d800000u },
    { 0x40400000u, 0x4b000001u, 0x8d800000u }, { 0xc0400000u, 0x4b000001u, 0x00000001u },
    { 0x40400000u, 0x4b000003u, 0x00000001u }, { 0x40400000u, 0x4b000003u, 0x80000001u },
    { 0x40a00000u, 0x4acccccdu, 0x00000000u }, { 0x40a00000u, 0x4acccccdu, 0x00000001u },
    { 0x3f800001u, 0x3f7fffffu, 0xbf800000u }, { 0x3f800001u, 0x3f800001u, 0xbf800002u },
    { 0x3f8ccccdu, 0x3f8ccccdu, 0xbf9ae148u }, { 0x3dcccccdu, 0x41200000u, 0xbf800000u },
    { 0x3eaaaaabu, 0x40400000u, 0xbf800000u }, { 0x00000003u, 0x3f000000u, 0x00000000u },
    { 0x00000001u, 0x3f000000u, 0x00000000u }, { 0x00000001u, 0x3f400000u, 0x80000000u },
    { 0x00000003u, 0x3f000000u, 0x00000001u }, { 0x00800000u, 0x3f7fffffu, 0x00000000u },
    { 0x00800001u, 0x3f000000u, 0x00000000u }, { 0x3f800000u, 0x3f800000u, 0x33800000u },
    { 0x3f800000u, 0x3f800000u, 0x33800001u }, { 0x3f800000u, 0x3f800000u, 0xb3800000u },
    { 0x3f800001u, 0x3f800000u, 0xb3800000u }, { 0x3f800001u, 0x3f800000u, 0x33800000u },
};

static const uint64_t double_triple_cases[][3] = {
    { 0x7ff0000000000000u, 0x0000000000000000u, 0x3ff0000000000000u },
    { 0x7ff0000000000000u, 0x3ff0000000000000u, 0xfff0000000000000u },
    { 0x7ff0000000000000u, 0x3ff0000000000000u, 0x7ff0000000000000u },
    { 0xfff0000000000000u, 0x3ff0000000000000u, 0x7ff0000000000000u },
    { 0x7ff8000000000000u, 0x3ff0000000000000u, 0x3ff0000000000000u },
    { 0x3ff0000000000000u, 0x3ff0000000000000u, 0x7ff8000000000000u },
    { 0x7ff4000000000000u, 0x3ff0000000000000u, 0x3ff0000000000000u },
    { 0x0000000000000000u, 0x3ff0000000000000u, 0x0000000000000000u },
    { 0x8000000000000000u, 0x3ff0000000000000u, 0x0000000000000000u },
    { 0x8000000000000000u, 0x3ff0000000000000u, 0x8000000000000000u },
    { 0x3ff0000000000000u, 0x3ff0000000000000u, 0xbff0000000000000u },
    { 0x2000000000000000u, 0x2000000000000000u, 0x0000000000000000u },
    { 0xa000000000000000u, 0x2000000000000000u, 0x0000000000000000u },
    { 0x2000000000000000u, 0xa000000000000000u, 0x8000000000000000u },
    { 0x1fe0000000000000u, 0x1fe0000000000000u, 0x0000000000000000u },
    { 0x1fe0000000000000u, 0x1fe8000000000000u, 0x0000000000000000u },
    { 0x1fe0000000000000u, 0x1fe0000000000000u, 0x0000000000000001u },
    { 0x1fe0000000000000u, 0x1fe0000000000000u, 0x8000000000000001u },
    { 0x7fefffffffffffffu, 0x4000000000000000u, 0xfff0000000000000u },
    { 0x7fefffffffffffffu, 0x7fefffffffffffffu, 0x0000000000000000u },
    { 0x7fefffffffffffffu, 0x4000000000000000u, 0xffefffffffffffffu },
    { 0x7fefffffffffffffu, 0xc000000000000000u, 0x7fefffffffffffffu },
    { 0x7fefffffffffffffu, 0x3ff0000000000001u, 0x0000000000000000u },
    { 0x4008000000000000u, 0x4330000000000001u, 0x0000000000000000u },
    { 0x4008000000000000u, 0x4330000000000001u, 0x0000000000000001u },
    { 0x4008000000000000u, 0x4330000000000001u, 0x8000000000000001u },
    { 0xc008000000000000u, 0x4330000000000001u, 0x0000000000000001u },
    { 0x4008000000000000u, 0x4330000000000003u, 0x0000000000000001u },
    { 0x4008000000000000u, 0x4330000000000003u, 0x8000000000000001u },
    { 0x3ff0000000000001u, 0x3fefffffffffffffu, 0xbff0000000000000u },
    { 0x3ff0000000000001u, 0x3ff0000000000001u, 0xbff0000000000002u },
    { 0x3ff199999999999au, 0x3ff199999999999au, 0xbff35c28f5c28f5cu },
    { 0x3fb999999999999au, 0x4024000000000000u, 0xbff0000000000000u },
    { 0x0000000000000003u, 0x3fe0000000000000u, 0x0000000000000000u },
    { 0x0000000000000001u, 0x3fe0000000000000u, 0x0000000000000000u },
    { 0x0000000000000001u, 0x3fe8000000000000u, 0x8000000000000000u },
    { 0x0000000000000003u, 0x3fe0000000000000u, 0x0000000000000001u },
    { 0x0010000000000000u, 0x3fefffffffffffffu, 0x0000000000000000u },
    { 0x3ff0000000000000u, 0x3ff0000000000000u, 0x3ca0000000000000u },
    { 0x3ff0000000000000u, 0x3ff0000000000000u, 0x3ca0000000000001u },
    { 0x3ff0000000000001u, 0x3ff0000000000000u, 0xbca0000000000000u },
    { 0x3ff0000000000001u, 0x3ff0000000000000u, 0x3ca0000000000000u },
};

#define COUNT(a) (sizeof a / sizeof a[0])

static uint32_t float_case_result(const function *f, uint32_t r) {
    return f->rule != NAN_BITS && fnan(r) ? 0x7fc00000u : r;
}

static uint64_t double_case_result(const function *f, uint64_t r) {
    return f->rule != NAN_BITS && dnan(r) ? 0x7ff8000000000000u : r;
}

/* A case of a function of one float: the oracle's result, or the
 * reference's correctly rounded one, which must decide. */
static void print_case_f_f(const function *f, uint32_t x) {
    const extra *e = extra_of(f);
    uint32_t r;
    if (e && e->reference) {
        double distance;
        bool undecided;
        r = reference_float(e, x, &distance, &undecided);
        if (undecided) {
            fprintf(stderr, "math-sweep: %s's reference does not decide 0x%08x: leave it out\n", f->name, x);
            exit(1);
        }
    } else {
        r = fbits(((float (*)(float))f->oracle)(ffrom(x)));
    }
    r = float_case_result(f, r);
    printf("CASE_F_F(%s, 0x%08x, 0x%08x) /* %.9g: %.9g */\n", f->name, x, r, (double)ffrom(x),
           (double)ffrom(r));
}

/* A case of F_FFR: the reference's correctly rounded result, which must
 * decide for a listed pair; a random one it does not decide is left out. */
static void print_case_pair(const function *f, uint32_t x, uint32_t y, bool listed) {
    const extra *e = extra_of(f);
    uint32_t r;
    if (e && e->reference2) {
        double distance;
        bool undecided;
        r = reference_pair(e, x, y, &distance, &undecided);
        if (undecided && !listed) return;
        if (undecided) {
            fprintf(stderr, "math-sweep: %s's reference does not decide 0x%08x, 0x%08x: leave it out\n",
                    f->name, x, y);
            exit(1);
        }
    } else {
        r = fbits(((float (*)(float, float))f->oracle)(ffrom(x), ffrom(y)));
    }
    r = float_case_result(f, r);
    printf("CASE_F_FF(%s, 0x%08x, 0x%08x, 0x%08x) /* %.9g, %.9g: %.9g */\n", f->name, x, y, r,
           (double)ffrom(x), (double)ffrom(y), (double)ffrom(r));
}

static void print_cases(const function *f) {
    tally ignored = { 0 };
    printf("\n/* %s: %s, %s */\n", f->name, kind_names[f->kind], rule_names[f->rule]);
    switch (f->kind) {
    case F_F: case L_F: case F_FE:
        for (size_t i = 0; i < 2 * COUNT(float_cases); i++) {
            uint32_t x = float_cases[i / 2] ^ (i % 2 ? 0x80000000u : 0);
            float v = ffrom(x);
            if (f->kind == F_F) {
                print_case_f_f(f, x);
            } else if (f->kind == L_F) {
                long r = expect_long(f, x, ((long (*)(float))f->oracle)(v), &ignored);
                /* LONG_MIN is no decimal literal of a long. */
                if (r == LONG_MIN)
                    printf("CASE_L_F(%s, 0x%08x, (-%ldL - 1)) /* %.9g */\n", f->name, x, LONG_MAX, (double)v);
                else
                    printf("CASE_L_F(%s, 0x%08x, %ldL) /* %.9g */\n", f->name, x, r, (double)v);
            } else {
                int e = 0;
                uint32_t r = float_case_result(f, fbits(((float (*)(float, int *))f->oracle)(v, &e)));
                printf("CASE_F_FE(%s, 0x%08x, 0x%08x, %d) /* %.9g: %.9g, %d */\n", f->name, x, r, e,
                       (double)v, (double)ffrom(r), e);
            }
        }
        if (f->kind == F_F && extra_of(f)) {
            const extra *e = extra_of(f);
            for (size_t i = 0; i < e->input_count; i++) print_case_f_f(f, e->inputs[i]);
        }
        return;
    case D_D:
        for (size_t i = 0; i < 2 * COUNT(double_cases); i++) {
            uint64_t x = double_cases[i / 2] ^ (i % 2 ? 0x8000000000000000u : 0);
            uint64_t r = double_case_result(f, dbits(((double (*)(double))f->oracle)(dfrom(x))));
            printf("CASE_D_D(%s, 0x%016llx, 0x%016llx) /* %.17g: %.17g */\n", f->name,
                   (unsigned long long)x, (unsigned long long)r, dfrom(x), dfrom(r));
        }
        return;
    case F_FI:
        for (size_t i = 0; i < COUNT(float_scale_cases); i++)
            for (size_t j = 0; j < COUNT(scale_cases); j++) {
                uint32_t x = float_scale_cases[i];
                int n = scale_cases[j];
                uint32_t r = float_case_result(f, fbits(((float (*)(float, int))f->oracle)(ffrom(x), n)));
                printf("CASE_F_FI(%s, 0x%08x, %d, 0x%08x) /* %.9g, %d: %.9g */\n", f->name, x, n, r,
                       (double)ffrom(x), n, (double)ffrom(r));
            }
        return;
    case F_FF:
        for (size_t i = 0; i < COUNT(float_pair_cases); i++)
            for (size_t j = 0; j < COUNT(float_pair_cases); j++) {
                uint32_t x = float_pair_cases[i], y = float_pair_cases[j];
                float o = ((float (*)(float, float))f->oracle)(ffrom(x), ffrom(y));
                uint32_t r = float_case_result(f, expect_float_pair(f, x, y, fbits(o), &ignored));
                printf("CASE_F_FF(%s, 0x%08x, 0x%08x, 0x%08x) /* %.9g, %.9g: %.9g */\n", f->name,
                       x, y, r, (double)ffrom(x), (double)ffrom(y), (double)ffrom(r));
            }
        return;
    case D_DD:
        for (size_t i = 0; i < COUNT(double_pair_cases); i++)
            for (size_t j = 0; j < COUNT(double_pair_cases); j++) {
                uint64_t x = double_pair_cases[i], y = double_pair_cases[j];
                double o = ((double (*)(double, double))f->oracle)(dfrom(x), dfrom(y));
                uint64_t r = double_case_result(f, expect_double_pair(f, x, y, dbits(o), &ignored));
                printf("CASE_D_DD(%s, 0x%016llx, 0x%016llx, 0x%016llx) /* %.17g, %.17g: %.17g */\n",
                       f->name, (unsigned long long)x, (unsigned long long)y, (unsigned long long)r,
                       dfrom(x), dfrom(y), dfrom(r));
            }
        return;
    case F_FFF:
        for (size_t i = 0; i < COUNT(float_triple_cases); i++) {
            const uint32_t *u = float_triple_cases[i];
            float x = ffrom(u[0]), y = ffrom(u[1]), z = ffrom(u[2]);
            uint32_t r = float_case_result(f, fbits(((float (*)(float, float, float))f->oracle)(x, y, z)));
            printf("CASE_F_FFF(%s, 0x%08x, 0x%08x, 0x%08x, 0x%08x) /* %.9g, %.9g, %.9g: %.9g */\n",
                   f->name, u[0], u[1], u[2], r, (double)x, (double)y, (double)z, (double)ffrom(r));
        }
        return;
    case D_DDD:
        for (size_t i = 0; i < COUNT(double_triple_cases); i++) {
            const uint64_t *u = double_triple_cases[i];
            double x = dfrom(u[0]), y = dfrom(u[1]), z = dfrom(u[2]);
            uint64_t r = double_case_result(f, dbits(((double (*)(double, double, double))f->oracle)(x, y, z)));
            printf("CASE_D_DDD(%s, 0x%016llx, 0x%016llx, 0x%016llx, 0x%016llx) /* %.17g, %.17g, %.17g: %.17g */\n",
                   f->name, (unsigned long long)u[0], (unsigned long long)u[1], (unsigned long long)u[2],
                   (unsigned long long)r, x, y, z, dfrom(r));
        }
        return;
    case V_FPP: {
        const function *one, *two;
        pair_of(f, &one, &two);
        printf("/* none: a suite checks %s on the cases of %s and %s */\n", f->name, one->name, two->name);
        return;
    }
    case F_FFR: {
        /* Each special value with each, written as the F_FF cases they are
         * to a suite; the function's own pairs; and 24 random pairs of each
         * kind of pow_pair_sample but the first, from a seed of its own. */
        for (size_t i = 0; i < POW_SPECIALS; i++)
            for (size_t j = 0; j < POW_SPECIALS; j++) print_case_pair(f, pow_specials[i], pow_specials[j], true);
        const extra *e = extra_of(f);
        for (size_t i = 0; e && i < e->pair_count; i++) print_case_pair(f, e->pairs[i][0], e->pairs[i][1], true);
        uint64_t state = mix(0x706f776675u);
        for (uint64_t kind = 1; kind < 8; kind++)
            for (int n = 0; n < 24; n++) {
                uint32_t x, y;
                pow_pair_sample(&state, kind, &x, &y);
                print_case_pair(f, x, y, false);
            }
        return;
    }
    }
}

/* --- The compiler helpers: _Float16, __bf16 and popcount --- */

/*
 * src/compiler_rt.c defines the helpers that GCC and clang call for the
 * conversions of _Float16 and __bf16, and for popcount where the target
 * has no instruction for it, under libgcc's names. This tool links libgcc,
 * which defines those names too, so it links a copy of that object whose
 * names are renamed, as the math objects' are: __truncsfhf2 becomes
 * lightc___truncsfhf2. Each helper is called by its name, on these inputs:
 *
 *   __extendhfsf2          _Float16 to float     every _Float16
 *   __extendhfdf2          _Float16 to double    every _Float16
 *   __extendbfsf2          __bf16 to float       every __bf16
 *   __extendbfsf2:double   __bf16 to double      every __bf16
 *   __truncsfhf2           float to _Float16     every float
 *   __truncsfbf2           float to __bf16       every float
 *   __truncdfhf2           double to _Float16    random doubles
 *   __truncdfbf2           double to __bf16      random doubles
 *   __trunchfbf2           _Float16 to __bf16    every _Float16
 *   __popcountsi2          bits set in 32        every 32-bit word
 *   __popcountdi2          bits set in 64        random 64-bit words
 *
 * __extendbfsf2:double is __extendbfsf2's float widened to a double, as
 * GCC compiles (double)b on both arches: there is no helper of its own.
 * -e takes 2^LOG2 of the floats and of the 32-bit words, spread over them,
 * and the random inputs are 2^30, or -n's, drawn from -s's seed.
 *
 * Each result must have the bits of the oracle's, NaNs too: the rule
 * NAN_BITS, within 0 ulps. The oracle is the CPU's instruction for the
 * conversion where it has one, so that a helper gives what a program that
 * converts with F16C or NEON gets: on x86_64 F16C's vcvtph2ps and
 * vcvtps2ph, and POPCNT's popcnt; on aarch64 fcvt between _Float16 and
 * float or double, bfcvt (FEAT_BF16) from float to __bf16, fcvt and then
 * bfcvt from _Float16 to __bf16, and cnt. Elsewhere the oracle is the
 * reference below: for __bf16 on x86_64, whose one instruction for it,
 * AVX512_BF16's vcvtneps2bf16, flushes subnormal inputs to zero; for
 * double to _Float16 there, which only AVX512_FP16 converts; and on both
 * arches for __bf16 to float and double and double to __bf16, which no
 * instruction converts in one rounding. A CPU that lacks an instruction of
 * its arch, F16C, POPCNT or FEAT_BF16, gets a line that says so before the
 * sweep, and the helpers it would check get the reference. Where the
 * oracle is an instruction, the reference converts each input too and must
 * give its bits, so the hardware checks the reference that stands for it
 * elsewhere. Each helper's line names its oracle, and "reference differs"
 * counts the inputs where the reference did not give the instruction's
 * bits, each of which fails the sweep too.
 *
 * The reference is IEEE 754's convertFormat, written from the definition
 * on the bits: it takes the value of a pattern as an integer times a power
 * of 2, and rounds that to the target's precision and exponent range, to
 * nearest with ties to even. A value at or beyond the largest finite one
 * plus half its last place is an infinity, and one below half the smallest
 * subnormal a zero, each of the input's sign. A NaN gives the quiet NaN of
 * its sign whose fraction is the top bits of the input's, as
 * src/compiler_rt.c's comment has it and the instructions do.
 *
 * The random doubles reach each case of rounding, in eight kinds: any
 * bits; values from below half the smallest subnormal result to beyond
 * the largest; the tie between two neighbouring results, exactly, and a
 * few of a double's last places either side of it; the tie and up to half
 * a float's last place either side, which a double rounded to a float
 * first would land on, and so round twice; each result and up to a
 * quarter of its last place above or below; zeros, infinities, NaNs of any
 * payload, and values far beyond and below the range; and subnormal
 * results. The results among the ties are drawn often at the ends: zero,
 * the smallest subnormals, the edge of the normals and the largest finite
 * values, whose ties are where a result becomes a zero or an infinity.
 *
 * The sweep runs in the default floating-point environment, rounding to
 * nearest, the one mode the helpers give: they ignore the mode, which
 * test_compiler_rt checks. A helper's hash takes every bit of its results,
 * NaN payloads too, as the helpers make those with integer operations,
 * the same on both arches; the math functions' hashes count every NaN as
 * one. Only the helpers called by name are swept here: the conversions of
 * the language compile to calls of them, or on aarch64 to fcvt, the oracle
 * itself, and test_compiler_rt checks those on both arches.
 */

/* The helpers, renamed, with src/compiler_rt.c's signatures: a _Float16
 * and a __bf16 are passed and returned in the low 16 bits of xmm0, or in
 * h0, and __extendbfsf2 takes a _Float16, for the reason that file gives. */
float lightc___extendhfsf2(_Float16);
double lightc___extendhfdf2(_Float16);
float lightc___extendbfsf2(_Float16);
_Float16 lightc___truncsfhf2(float);
_Float16 lightc___truncdfhf2(double);
__bf16 lightc___truncsfbf2(float);
__bf16 lightc___truncdfbf2(double);
__bf16 lightc___trunchfbf2(_Float16);
int lightc___popcountsi2(uint32_t);
int lightc___popcountdi2(uint64_t);

static _Float16 half_from(uint64_t bits) {
    union { uint16_t bits; _Float16 value; } u = { .bits = (uint16_t)bits };
    return u.value;
}

static uint64_t half_bits(_Float16 x) {
    union { _Float16 value; uint16_t bits; } u = { .value = x };
    return u.bits;
}

static uint64_t bf16_bits(__bf16 x) {
    union { __bf16 value; uint16_t bits; } u = { .value = x };
    return u.bits;
}

/* Each helper on an input's bits, giving its result's bits. */
static uint64_t helper_extendhfsf2(uint64_t x) { return fbits(lightc___extendhfsf2(half_from(x))); }
static uint64_t helper_extendhfdf2(uint64_t x) { return dbits(lightc___extendhfdf2(half_from(x))); }
static uint64_t helper_extendbfsf2(uint64_t x) { return fbits(lightc___extendbfsf2(half_from(x))); }
static uint64_t helper_extendbfdf(uint64_t x) { return dbits((double)lightc___extendbfsf2(half_from(x))); }
static uint64_t helper_truncsfhf2(uint64_t x) { return half_bits(lightc___truncsfhf2(ffrom((uint32_t)x))); }
static uint64_t helper_truncsfbf2(uint64_t x) { return bf16_bits(lightc___truncsfbf2(ffrom((uint32_t)x))); }
static uint64_t helper_truncdfhf2(uint64_t x) { return half_bits(lightc___truncdfhf2(dfrom(x))); }
static uint64_t helper_truncdfbf2(uint64_t x) { return bf16_bits(lightc___truncdfbf2(dfrom(x))); }
static uint64_t helper_trunchfbf2(uint64_t x) { return bf16_bits(lightc___trunchfbf2(half_from(x))); }
static uint64_t helper_popcountsi2(uint64_t x) { return (uint64_t)lightc___popcountsi2((uint32_t)x); }
static uint64_t helper_popcountdi2(uint64_t x) { return (uint64_t)lightc___popcountdi2(x); }

/* --- The reference --- */

/* A binary format of IEEE 754, by the bits of its fraction and of its
 * exponent. */
typedef struct {
    int fraction, exponent;
} format;

static const format half_format = { 10, 5 }, bf16_format = { 7, 8 }, float_format = { 23, 8 },
                    double_format = { 52, 11 };

/* The magnitude of the infinity. */
static uint64_t infinity_of(format f) {
    return ((UINT64_C(1) << f.exponent) - 1) << f.fraction;
}

/* The exponent of the smallest subnormal's last place, 2^-24 for a
 * _Float16, and of the largest finite value's leading bit, 2^15. */
static int least_exponent(format f) { return 2 - (1 << (f.exponent - 1)) - f.fraction; }
static int largest_exponent(format f) { return (1 << (f.exponent - 1)) - 1; }

/* The value of a finite magnitude above 0 as *m times 2^*e, *m an integer:
 * the significand, with the implicit bit of a normal one, and the
 * exponent of its last place. */
static void decode(format f, uint64_t magnitude, uint64_t *m, int *e) {
    uint64_t biased = magnitude >> f.fraction;
    *m = magnitude & ((UINT64_C(1) << f.fraction) - 1);
    if (biased) *m |= UINT64_C(1) << f.fraction;
    *e = least_exponent(f) + (biased ? (int)biased - 1 : 0);
}

/*
 * The magnitude of format f nearest m times 2^e, m above 0 and of at most
 * 53 bits, ties to even. The value lies in [2^top, 2^(top + 1)); the
 * result's last place is 2^q, its leading bit's less the fraction's bits,
 * or the smallest subnormal's for a value below the normals. m in units of
 * 2^q is the result's significand, r, rounded on the bits it drops: up
 * when they are above half of 2^q, or half and r is odd. A value below half
 * of 2^q gives 0. r times 2^q is then written as the pattern of exponent
 * field q less the least exponent plus 1 and of fraction r less its
 * implicit bit, which a subnormal r has not, which is r plus (q less the
 * least exponent) fractions' worths: so a carry out of the fraction goes
 * into the exponent, and a subnormal that rounds up to 2^fraction is the
 * smallest normal. A pattern at or beyond the infinity's is the infinity.
 */
static uint64_t encode(format f, uint64_t m, int e) {
    int top = bit_length(m) - 1 + e, least = least_exponent(f);
    if (top > largest_exponent(f)) return infinity_of(f);
    int q = top - f.fraction > least ? top - f.fraction : least;
    uint64_t r;
    if (e >= q) {
        r = m << (e - q);
    } else {
        int drop = q - e;
        if (drop > bit_length(m)) return 0;
        r = m >> drop;
        uint64_t rest = m & ((UINT64_C(1) << drop) - 1), half = UINT64_C(1) << (drop - 1);
        if (rest > half || (rest == half && (r & 1))) r++;
    }
    uint64_t bits = r + ((uint64_t)(q - least) << f.fraction);
    return bits >= infinity_of(f) ? infinity_of(f) : bits;
}

/* The pattern of `bits` of format `from` converted to format `to`. */
static uint64_t reference_convert(format from, format to, uint64_t bits) {
    int from_width = 1 + from.exponent + from.fraction, to_width = 1 + to.exponent + to.fraction;
    uint64_t sign = (bits >> (from_width - 1)) & 1;
    uint64_t magnitude = bits & ((UINT64_C(1) << (from_width - 1)) - 1);
    uint64_t result;
    if (magnitude > infinity_of(from)) {
        uint64_t payload = magnitude & ((UINT64_C(1) << from.fraction) - 1);
        payload = to.fraction > from.fraction ? payload << (to.fraction - from.fraction)
                                              : payload >> (from.fraction - to.fraction);
        result = infinity_of(to) | UINT64_C(1) << (to.fraction - 1) | payload;
    } else if (magnitude == infinity_of(from)) {
        result = infinity_of(to);
    } else if (magnitude == 0) {
        result = 0;
    } else {
        uint64_t m;
        int e;
        decode(from, magnitude, &m, &e);
        result = encode(to, m, e);
    }
    return sign << (to_width - 1) | result;
}

static uint64_t reference_half_to_float(uint64_t x) { return reference_convert(half_format, float_format, x); }
static uint64_t reference_half_to_double(uint64_t x) { return reference_convert(half_format, double_format, x); }
static uint64_t reference_bf16_to_float(uint64_t x) { return reference_convert(bf16_format, float_format, x); }
static uint64_t reference_bf16_to_double(uint64_t x) { return reference_convert(bf16_format, double_format, x); }
static uint64_t reference_float_to_half(uint64_t x) { return reference_convert(float_format, half_format, x); }
static uint64_t reference_float_to_bf16(uint64_t x) { return reference_convert(float_format, bf16_format, x); }
static uint64_t reference_double_to_half(uint64_t x) { return reference_convert(double_format, half_format, x); }
static uint64_t reference_double_to_bf16(uint64_t x) { return reference_convert(double_format, bf16_format, x); }
static uint64_t reference_half_to_bf16(uint64_t x) { return reference_convert(half_format, bf16_format, x); }

/* The bits set in x, one at a time. */
static uint64_t reference_popcount(uint64_t x) {
    uint64_t n = 0;
    for (int i = 0; i < 64; i++) n += (x >> i) & 1;
    return n;
}

/* --- The instructions --- */

#if defined(__x86_64__)

#include <cpuid.h>

/* F16C, whose instructions are VEX-encoded and so need the OS to save the
 * AVX state, XCR0's bits 1 and 2, as lc_cpu_features asks too; and
 * POPCNT. */
static bool has_f16c(void) {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d)) return false;
    if (!((c >> 27) & 1) || !((c >> 28) & 1) || !((c >> 29) & 1)) return false;   /* OSXSAVE, AVX, F16C */
    unsigned low, high;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return (low & 6) == 6;
}

static bool has_popcnt(void) {
    unsigned a, b, c, d;
    return __get_cpuid(1, &a, &b, &c, &d) && ((c >> 23) & 1);
}

static uint64_t hardware_half_to_float(uint64_t x) {
    float in = ffrom((uint32_t)x), out;
    __asm__("vcvtph2ps %1, %0" : "=x"(out) : "x"(in));
    return fbits(out);
}

/* vcvtph2ps's float, widened exactly by cvtss2sd: no instruction converts
 * a _Float16 to a double before AVX512_FP16. */
static uint64_t hardware_half_to_double(uint64_t x) {
    return dbits((double)ffrom((uint32_t)hardware_half_to_float(x)));
}

/* vcvtps2ph with the rounding of its immediate, 0: to nearest even. */
static uint64_t hardware_float_to_half(uint64_t x) {
    float in = ffrom((uint32_t)x), out;
    __asm__("vcvtps2ph $0, %1, %0" : "=x"(out) : "x"(in));
    return fbits(out) & 0xffffu;
}

static uint64_t hardware_popcount(uint64_t x) {
    uint64_t n;
    __asm__("popcnt %1, %0" : "=r"(n) : "r"(x));
    return n;
}

#elif defined(__aarch64__)

#include <sys/auxv.h>

/* HWCAP2_BF16 of <asm/hwcap.h>: bfcvt. fcvt and cnt are of every aarch64
 * CPU that Linux runs on. */
static bool has_bf16(void) {
    return (getauxval(AT_HWCAP2) & (UINT64_C(1) << 14)) != 0;
}

static uint64_t hardware_half_to_float(uint64_t x) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\tfcvt s7, h7\n\tfmov %w0, s7" : "=r"(out) : "r"((uint32_t)x) : "v7");
    return out;
}

static uint64_t hardware_half_to_double(uint64_t x) {
    uint64_t out;
    __asm__("fmov s7, %w1\n\tfcvt d7, h7\n\tfmov %x0, d7" : "=r"(out) : "r"((uint32_t)x) : "v7");
    return out;
}

static uint64_t hardware_float_to_half(uint64_t x) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\tfcvt h7, s7\n\tfmov %w0, s7" : "=r"(out) : "r"((uint32_t)x) : "v7");
    return out;
}

/* fcvt rounds a double to a _Float16 once. */
static uint64_t hardware_double_to_half(uint64_t x) {
    uint32_t out;
    __asm__("fmov d7, %x1\n\tfcvt h7, d7\n\tfmov %w0, s7" : "=r"(out) : "r"(x) : "v7");
    return out;
}

/* bfcvt h7, s7, encoded, so that no assembler needs to know FEAT_BF16. */
static uint64_t hardware_float_to_bf16(uint64_t x) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\t.inst 0x1e6340e7\n\tfmov %w0, s7" : "=r"(out) : "r"((uint32_t)x) : "v7");
    return out;
}

/* The _Float16 widened to a float exactly, then rounded once by bfcvt. */
static uint64_t hardware_half_to_bf16(uint64_t x) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\tfcvt s7, h7\n\t.inst 0x1e6340e7\n\tfmov %w0, s7"
            : "=r"(out) : "r"((uint32_t)x) : "v7");
    return out;
}

/* cnt counts each byte's bits, and addv adds the bytes. */
static uint64_t hardware_popcount(uint64_t x) {
    uint32_t out;
    __asm__("fmov d7, %x1\n\tcnt v7.8b, v7.8b\n\taddv b7, v7.8b\n\tfmov %w0, s7" : "=r"(out) : "r"(x) : "v7");
    return out;
}

#endif

/* --- The random inputs --- */

/* A finite pattern of `to` above or at 0, for its tie with the next or
 * for itself. Of r % 8: 0, whose tie is half the smallest subnormal; the
 * smallest subnormals; the largest subnormals and the smallest normal;
 * the largest finite values, whose last tie, with the infinity, is where
 * rounding overflows; or any. */
static uint64_t narrow_pattern(uint64_t *s, format to) {
    uint64_t r = next_random(s), infinity = infinity_of(to), normal = UINT64_C(1) << to.fraction;
    switch (r % 8) {
    case 0:  return 0;
    case 1:  return 1 + (r >> 8) % 3;
    case 2:  return normal - 2 + (r >> 8) % 3;
    case 3:  return infinity - 1 - (r >> 8) % 3;
    default: return (r >> 8) % infinity;
    }
}

/* The value of a finite pattern of `to` above or at 0, as a double's bits,
 * exactly. */
static uint64_t double_of(format to, uint64_t pattern) {
    if (pattern == 0) return 0;
    uint64_t m;
    int e;
    decode(to, pattern, &m, &e);
    return encode(double_format, m, e);
}

/* The tie between pattern p of `to` and the next, as a double, exactly: p
 * plus half its last place. For the largest finite p that is the tie with
 * the infinity, whose value for rounding is p plus its last place. */
static uint64_t double_tie(format to, uint64_t p) {
    uint64_t m = 0;
    int e = least_exponent(to);
    if (p) decode(to, p, &m, &e);
    return encode(double_format, 2 * m + 1, e - 1);
}

/* A double to round to `to`, of kind i % 8, which the comment above the
 * helpers lists. A float's last place is 2^29 of a double's, so a double
 * within 2^28 - 1 of them of a tie rounds to the tie as a float. Every
 * value comes from integer operations alone, the same on both arches. */
static uint64_t narrowing_sample(uint64_t *s, uint64_t i, format to) {
    uint64_t sign = next_random(s) & UINT64_C(0x8000000000000000);
    int least = least_exponent(to), largest = largest_exponent(to);
    switch (i % 8) {
    case 0:
        return next_random(s);
    case 1:
        return random_double(s, 1023 + least - 2, 1023 + largest + 2);
    case 2:
        return sign | double_tie(to, narrow_pattern(s, to));
    case 3: {
        uint64_t tie = double_tie(to, narrow_pattern(s, to));
        return sign | (tie + next_random(s) % 7 - 3);
    }
    case 4: {
        uint64_t tie = double_tie(to, narrow_pattern(s, to));
        uint64_t k = 1 + next_random(s) % ((UINT64_C(1) << 28) - 1);
        return sign | (next_random(s) & 1 ? tie + k : tie - k);
    }
    case 5: {
        uint64_t v = double_of(to, narrow_pattern(s, to));
        uint64_t k = next_random(s) % (UINT64_C(1) << (50 - to.fraction));
        return sign | (next_random(s) & 1 && v > k ? v - k : v + k);
    }
    case 6: {
        static const uint64_t specials[] = {
            0x0000000000000000u, 0x7ff0000000000000u, 0x7ff8000000000000u, 0x7ff0000000000001u,
            0x7ff4000000000000u, 0x7fffffffffffffffu, 0x0000000000000001u, 0x000fffffffffffffu,
            0x0010000000000000u, 0x7fefffffffffffffu, 0x3ff0000000000000u, 0x47efffffe0000000u,
            0x36a0000000000000u, 0x3e70000000000000u,
        };
        uint64_t r = next_random(s);
        switch (r % 4) {
        case 0: return sign | specials[(r >> 2) % (sizeof specials / sizeof specials[0])];
        case 1: {
            uint64_t payload = next_random(s) & 0x000fffffffffffffu;
            return sign | 0x7ff0000000000000u | (payload ? payload : 1);
        }
        case 2: return random_double(s, 1023 + largest + 3, 2046);
        default: return random_double(s, 1, 1023 + least - 3);
        }
    }
    default:
        return random_double(s, 1023 + least, 1023 + least + to.fraction);
    }
}

static uint64_t half_sample(uint64_t *s, uint64_t i) { return narrowing_sample(s, i, half_format); }
static uint64_t bf16_sample(uint64_t *s, uint64_t i) { return narrowing_sample(s, i, bf16_format); }

/* A 64-bit word of kind i % 4: any bits; few bits set, or few clear; a
 * 16-bit pattern at any place, or its complement; a power of 2 and its
 * neighbours, 0 and all ones among them, or their complements. */
static uint64_t popcount_sample(uint64_t *s, uint64_t i) {
    uint64_t a = next_random(s);
    switch (i % 4) {
    case 0:
        return a;
    case 1: {
        uint64_t b = next_random(s), c = next_random(s);
        return next_random(s) & 1 ? a & b & c : a | b | c;
    }
    case 2: {
        uint64_t w = (a & 0xffffu) << (next_random(s) % 49);
        return next_random(s) & 1 ? ~w : w;
    }
    default: {
        uint64_t w = (UINT64_C(1) << (a % 64)) + next_random(s) % 3 - 1;
        return next_random(s) & 1 ? ~w : w;
    }
    }
}

/* --- The helpers' table and their oracles --- */

/* Where a helper's inputs come from: every 16-bit pattern; every 32-bit
 * word, or -e's spread of them; or random samples of 64 bits. */
enum { PATTERNS, WORDS, SAMPLES };

/* The instruction that converts as a helper does, if any. */
enum { BY_REFERENCE, HALF_TO_FLOAT, HALF_TO_DOUBLE, FLOAT_TO_HALF, DOUBLE_TO_HALF, FLOAT_TO_BF16, HALF_TO_BF16,
       POPCOUNT };

typedef struct {
    const char *name;
    const char *what;
    int         domain;
    int         input_digits, result_digits;     /* hex digits to print; 0 for a count */
    int         instruction;
    const char *why;                             /* for BY_REFERENCE: why no instruction */
    uint64_t  (*helper)(uint64_t);
    uint64_t  (*reference)(uint64_t);
    uint64_t  (*sample)(uint64_t *, uint64_t);   /* SAMPLES */
} helper;

static const helper helpers[] = {
    { "__extendhfsf2", "_Float16 to float", PATTERNS, 4, 8, HALF_TO_FLOAT, NULL,
      helper_extendhfsf2, reference_half_to_float, NULL },
    { "__extendhfdf2", "_Float16 to double", PATTERNS, 4, 16, HALF_TO_DOUBLE, NULL,
      helper_extendhfdf2, reference_half_to_double, NULL },
    { "__extendbfsf2", "__bf16 to float", PATTERNS, 4, 8, BY_REFERENCE,
      "no instruction widens a __bf16", helper_extendbfsf2, reference_bf16_to_float, NULL },
    { "__extendbfsf2:double", "__bf16 to double", PATTERNS, 4, 16, BY_REFERENCE,
      "no instruction widens a __bf16", helper_extendbfdf, reference_bf16_to_double, NULL },
    { "__truncsfhf2", "float to _Float16", WORDS, 8, 4, FLOAT_TO_HALF, NULL,
      helper_truncsfhf2, reference_float_to_half, NULL },
    { "__truncsfbf2", "float to __bf16", WORDS, 8, 4, FLOAT_TO_BF16, NULL,
      helper_truncsfbf2, reference_float_to_bf16, NULL },
    { "__truncdfhf2", "double to _Float16, sampled", SAMPLES, 16, 4, DOUBLE_TO_HALF, NULL,
      helper_truncdfhf2, reference_double_to_half, half_sample },
    { "__truncdfbf2", "double to __bf16, sampled", SAMPLES, 16, 4, BY_REFERENCE,
      "no instruction rounds a double to a __bf16 once", helper_truncdfbf2, reference_double_to_bf16, bf16_sample },
    { "__trunchfbf2", "_Float16 to __bf16", PATTERNS, 4, 4, HALF_TO_BF16, NULL,
      helper_trunchfbf2, reference_half_to_bf16, NULL },
    { "__popcountsi2", "bits set in 32", WORDS, 8, 0, POPCOUNT, NULL,
      helper_popcountsi2, reference_popcount, NULL },
    { "__popcountdi2", "bits set in 64, sampled", SAMPLES, 16, 0, POPCOUNT, NULL,
      helper_popcountdi2, reference_popcount, popcount_sample },
};
#define HELPER_COUNT (sizeof helpers / sizeof helpers[0])

typedef struct {
    uint64_t  (*convert)(uint64_t);
    const char *name;
    bool        hardware;
    const char *missing;    /* the feature of the arch this CPU lacks, or NULL */
} oracle;

/* The oracle of a helper on this CPU: its instruction, or the reference
 * with the reason. */
static oracle oracle_of(const helper *h) {
    oracle reference = { h->reference, h->why ? h->why : "no instruction on this arch", false, NULL };
#if defined(__x86_64__)
    static const char *const names[] = {
        [HALF_TO_FLOAT] = "vcvtph2ps", [HALF_TO_DOUBLE] = "vcvtph2ps, then cvtss2sd",
        [FLOAT_TO_HALF] = "vcvtps2ph", [POPCOUNT] = "popcnt",
    };
    switch (h->instruction) {
    case HALF_TO_FLOAT: case HALF_TO_DOUBLE: case FLOAT_TO_HALF:
        if (!has_f16c()) return (oracle){ h->reference, "this CPU has no F16C", false, "F16C" };
        return (oracle){ h->instruction == HALF_TO_FLOAT ? hardware_half_to_float
                         : h->instruction == HALF_TO_DOUBLE ? hardware_half_to_double : hardware_float_to_half,
                         names[h->instruction], true, NULL };
    case POPCOUNT:
        if (!has_popcnt()) return (oracle){ h->reference, "this CPU has no POPCNT", false, "POPCNT" };
        return (oracle){ hardware_popcount, names[POPCOUNT], true, NULL };
    case FLOAT_TO_BF16:
        reference.name = "vcvtneps2bf16 of AVX512_BF16 flushes subnormal inputs";
        return reference;
    case HALF_TO_BF16:
        reference.name = "no instruction rounds a _Float16 to a __bf16";
        return reference;
    case DOUBLE_TO_HALF:
        reference.name = "only AVX512_FP16 rounds a double to a _Float16 once";
        return reference;
    default:
        return reference;
    }
#elif defined(__aarch64__)
    switch (h->instruction) {
    case HALF_TO_FLOAT:  return (oracle){ hardware_half_to_float, "fcvt", true, NULL };
    case HALF_TO_DOUBLE: return (oracle){ hardware_half_to_double, "fcvt", true, NULL };
    case FLOAT_TO_HALF:  return (oracle){ hardware_float_to_half, "fcvt", true, NULL };
    case DOUBLE_TO_HALF: return (oracle){ hardware_double_to_half, "fcvt", true, NULL };
    case FLOAT_TO_BF16: case HALF_TO_BF16:
        if (!has_bf16()) return (oracle){ h->reference, "this CPU has no FEAT_BF16", false, "FEAT_BF16 (bfcvt)" };
        if (h->instruction == FLOAT_TO_BF16) return (oracle){ hardware_float_to_bf16, "bfcvt", true, NULL };
        return (oracle){ hardware_half_to_bf16, "fcvt, then bfcvt", true, NULL };
    case POPCOUNT:       return (oracle){ hardware_popcount, "cnt", true, NULL };
    default:             return reference;
    }
#else
    return reference;
#endif
}

/* "the reference" and why, or the instruction's name. */
static void print_oracle(const oracle *o) {
    if (o->hardware) printf("%s", o->name);
    else printf("the reference (%s)", o->name);
}

static const helper *find_helper(const char *name) {
    for (size_t i = 0; i < HELPER_COUNT; i++)
        if (strcmp(helpers[i].name, name) == 0) return &helpers[i];
    return NULL;
}

static void list_helpers(void) {
    for (size_t i = 0; i < HELPER_COUNT; i++) {
        oracle o = oracle_of(&helpers[i]);
        printf("%-13s %-31s 0 ulp  NAN_BITS  oracle ", helpers[i].name, helpers[i].what);
        print_oracle(&o);
        printf("\n");
    }
}

/* --- Sweeping a helper --- */

typedef struct {
    uint64_t input, got, want;
    bool     by_reference;      /* got is the reference's, not the helper's */
} helper_mismatch;

typedef struct {
    uint64_t        inputs, mismatches, reference_differs, hash;
    int             kept;
    helper_mismatch first[KEPT];
} helper_tally;

static uint64_t helper_chunk_count(const helper *h) {
    switch (h->domain) {
    case PATTERNS: return 1;
    case WORDS:    return float_log2 >= CHUNK_BITS ? UINT64_C(1) << (float_log2 - CHUNK_BITS) : 1;
    default:       return (double_samples + SAMPLE_CHUNK - 1) / SAMPLE_CHUNK;
    }
}

static void keep_helper_mismatch(helper_tally *t, uint64_t input, uint64_t got, uint64_t want, bool by_reference) {
    if (t->kept < KEPT) t->first[t->kept++] = (helper_mismatch){ input, got, want, by_reference };
}

/* One chunk of a helper's inputs, a block at a time, as sweep_chunk goes
 * through a function's. */
static void sweep_helper_chunk(const helper *h, const oracle *o, uint64_t chunk, helper_tally *t) {
    uint64_t first = 0, size;
    uint64_t state = mix(seed * 0x2545f4914f6cdd1du + (uint64_t)(h - helpers + 1) * 0xd6e8feb86659fd93u
                         + chunk * 0x9e3779b97f4a7c15u);
    switch (h->domain) {
    case PATTERNS:
        size = 65536;
        break;
    case WORDS:
        first = chunk << CHUNK_BITS;
        size = float_chunk_size();
        break;
    default:
        size = double_samples - chunk * SAMPLE_CHUNK;
        if (size > SAMPLE_CHUNK) size = SAMPLE_CHUNK;
        break;
    }
    uint64_t in[BLOCK], got[BLOCK], want[BLOCK], ref[BLOCK], hash_in[3] = { 0, 0, 0 };
    for (uint64_t base = 0; base < size; base += BLOCK) {
        unsigned m = size - base < BLOCK ? (unsigned)(size - base) : BLOCK;
        for (unsigned k = 0; k < m; k++)
            in[k] = h->domain == PATTERNS ? base + k
                  : h->domain == WORDS ? float_input(first + base + k)
                  : h->sample(&state, base + k);
        for (unsigned k = 0; k < m; k++) got[k] = h->helper(in[k]);
        for (unsigned k = 0; k < m; k++) want[k] = o->convert(in[k]);
        if (o->hardware)
            for (unsigned k = 0; k < m; k++) ref[k] = h->reference(in[k]);
        for (unsigned k = 0; k < m; k++) {
            t->inputs++;
            hash_in[0] = in[k];
            t->hash += hash_of(hash_in, 0, got[k]);
            if (got[k] != want[k]) {
                t->mismatches++;
                keep_helper_mismatch(t, in[k], got[k], want[k], false);
            }
            if (o->hardware && ref[k] != want[k]) {
                t->reference_differs++;
                keep_helper_mismatch(t, in[k], ref[k], want[k], true);
            }
        }
    }
}

typedef struct {
    const helper        *h;
    const oracle        *o;
    uint64_t             chunks;
    atomic_uint_fast64_t next;
    helper_tally        *tallies;    /* one per chunk */
} helper_work;

static void *helper_worker(void *arg) {
    helper_work *w = arg;
    for (;;) {
        uint64_t chunk = atomic_fetch_add(&w->next, 1);
        if (chunk >= w->chunks) return NULL;
        sweep_helper_chunk(w->h, w->o, chunk, &w->tallies[chunk]);
    }
}

static void print_helper_value(uint64_t bits, int digits) {
    if (digits) printf("0x%0*llx", digits, (unsigned long long)bits);
    else printf("%llu", (unsigned long long)bits);
}

/* Sweeps one helper; whether it gave the oracle's bits for every input,
 * and the reference did too. */
static bool sweep_helper(const helper *h, int threads) {
    oracle o = oracle_of(h);
    helper_work w = { .h = h, .o = &o, .chunks = helper_chunk_count(h) };
    atomic_init(&w.next, 0);
    w.tallies = calloc(w.chunks, sizeof *w.tallies);
    pthread_t *ids = calloc((size_t)threads, sizeof *ids);
    if (!w.tallies || !ids) { perror("calloc"); exit(2); }
    double start = now();
    for (int i = 0; i < threads; i++)
        if (pthread_create(&ids[i], NULL, helper_worker, &w) != 0) { perror("pthread_create"); exit(2); }
    for (int i = 0; i < threads; i++) pthread_join(ids[i], NULL);
    double seconds = now() - start;

    helper_tally all = { 0 };
    int shown = 0;
    for (uint64_t c = 0; c < w.chunks; c++) {
        const helper_tally *t = &w.tallies[c];
        all.inputs += t->inputs;
        all.mismatches += t->mismatches;
        all.reference_differs += t->reference_differs;
        all.hash += t->hash;
        for (int k = 0; k < t->kept && shown < 8; k++, shown++) {
            const helper_mismatch *m = &t->first[k];
            if (!shown) printf("  %s: mismatches, the first in input order:\n", h->name);
            printf("    %s(", m->by_reference ? "the reference" : h->name);
            print_helper_value(m->input, h->input_digits);
            printf("): ");
            print_helper_value(m->got, h->result_digits);
            printf(", want ");
            print_helper_value(m->want, h->result_digits);
            printf(" (");
            print_oracle(&o);
            printf(")\n");
        }
    }
    printf("%-13s %12llu inputs  %llu mismatches  oracle ", h->name, (unsigned long long)all.inputs,
           (unsigned long long)all.mismatches);
    print_oracle(&o);
    if (o.hardware) printf("  reference differs %llu", (unsigned long long)all.reference_differs);
    printf("  hash %016llx  %.1f s\n", (unsigned long long)all.hash, seconds);
    fflush(stdout);
    free(ids);
    free(w.tallies);
    return all.mismatches == 0 && all.reference_differs == 0;
}

/* The arch the oracles are of. */
#if defined(__x86_64__)
#define HELPER_ARCH "x86_64"
#elif defined(__aarch64__)
#define HELPER_ARCH "aarch64"
#else
#define HELPER_ARCH "this arch"
#endif

/* The line before a sweep of helpers: the arch, the inputs, and a line for
 * each helper whose instruction this CPU lacks. */
static void print_helper_banner(const helper *const *chosen, size_t count) {
    printf("math-sweep: %zu compiler helpers on " HELPER_ARCH ", every _Float16 and __bf16, 2^%d floats and "
           "32-bit words, 2^%d samples of doubles and 64-bit words, seed %llu, against the oracle each line "
           "names\n", count, float_log2, __builtin_ctzll(double_samples), (unsigned long long)seed);
    for (size_t i = 0; i < count; i++) {
        oracle o = oracle_of(chosen[i]);
        if (o.missing)
            printf("math-sweep: no %s on this CPU, so %s is checked against the reference alone\n", o.missing,
                   chosen[i]->name);
    }
}

/* --- The decimal parsers: lc_parse_f64 and lc_parse_f32 --- */

/*
 * After the helpers come the decimal parsers of src/parse.c, each against
 * the host's function that rounds to its format: lc_parse_f64 against
 * strtod and lc_parse_f32 against strtof. Their object is linked renamed,
 * as the math objects are, which for it only drops the ABI tag, and the
 * lc_ part of this file wraps each in sweep_lc_parse_f64 or
 * sweep_lc_parse_f32, which give the error and the result's bits, as this
 * part includes no header of lightc. A NAME may be a parser's, and -l
 * lists them after the helpers.
 *
 * Each parser is checked first on its lines of the hard cases of
 * tests/data/parse_float_cases.h, whose bits must be the oracle's too, so
 * that the table is checked against the host here; then on 2^26 random
 * texts, or -n's, drawn from -s's seed. Each text is of parse.h's form, of
 * one of six kinds, by its index:
 *
 *   short     what a configuration or a JSON of weights holds: up to six
 *             digits before a point and up to eight after it, and at times
 *             an exponent of one or two digits;
 *   printed   a double or a float of random bits, printed by "%.Ne" with 1
 *             to 17 digits, or 1 to 9 for a float, or by "%.17g" or "%.9g";
 *   halfway   the halfway point between two neighbouring doubles or floats,
 *             written out exactly, in integers of base 10^9; or a 1 after
 *             it, past up to 40 zeros; or just below it, its
 *             last digit taken down by one and up to 40 nines after it. The
 *             neighbours are drawn often at the ends: the smallest
 *             subnormals, the edge of the normals and the largest values,
 *             whose halfway point above is where a value becomes infinite;
 *   long      20 to 120 random digits, and at times up to 800, with a point
 *             among them or none, and an exponent that puts the value
 *             anywhere from below the smallest subnormal to beyond the
 *             largest value;
 *   limits    1 to 25 random digits about where values become subnormal,
 *             zero or infinite; an exponent far out of range, of up to 25
 *             digits; or a fraction with many zeros first;
 *   zero      zeros of either sign, of many forms.
 *
 * The oracle must read each text whole, or the tool has a bug, which the
 * line counts as a mismatch. A result must have the oracle's bits, and
 * where the oracle gives HUGE_VAL or HUGE_VALF, LC_ERR_RANGE and 0
 * instead: the rule ERANGE. The oracle's ERANGE for a value that rounds to
 * a subnormal or to zero is no error of the parser's. The hash takes each
 * text's index and the parser's error and bits, so the texts must be the
 * same on both arches, and are: they are made with integer arithmetic and
 * glibc's printf, which prints the exact value of a double on both. A text
 * is at most PARSE_TEXT_MAX bytes.
 */

int sweep_lc_parse_f64(const char *text, size_t length, uint64_t *bits);
int sweep_lc_parse_f32(const char *text, size_t length, uint64_t *bits);

typedef struct {
    const char *name;
    const char *what;
    const char *oracle;
    bool        is_double;
    int       (*parse)(const char *, size_t, uint64_t *);
} parser;

static const parser parsers[] = {
    { "lc_parse_f64", "text to double, sampled", "strtod", true, sweep_lc_parse_f64 },
    { "lc_parse_f32", "text to float, sampled", "strtof", false, sweep_lc_parse_f32 },
};
#define PARSER_COUNT (sizeof parsers / sizeof parsers[0])

/* The random texts of each parser. */
static uint64_t parse_samples = UINT64_C(1) << 26;

/* The hard cases, of both formats. */
typedef struct {
    bool        is_double;
    const char *text;
    size_t      length;
    uint64_t    bits;
} parse_case;

#define F64(text, bits) { true, text, sizeof(text) - 1, bits },
#define F32(text, bits) { false, text, sizeof(text) - 1, bits },
static const parse_case parse_cases[] = {
#include "../tests/data/parse_float_cases.h"
};
#undef F64
#undef F32

#define PARSE_TEXT_MAX 2048
#define PARSE_SHOWN 100

typedef struct {
    uint64_t index;
    char     text[PARSE_SHOWN + 1];
    size_t   length;
    int      error;
    uint64_t got, want;
    bool     whole;             /* the oracle read the text whole */
    bool     table;             /* a hard case, whose bits were not the oracle's */
} parse_mismatch;

typedef struct {
    uint64_t       inputs, mismatches, hash;
    int            kept;
    parse_mismatch first[KEPT];
} parse_tally;

static uint64_t format_infinity(const parser *p) {
    return p->is_double ? UINT64_C(0x7ff0000000000000) : UINT64_C(0x7f800000);
}

/* The oracle's bits for a text, which ends in a NUL, and whether it read
 * all `length` bytes. */
static uint64_t parse_oracle(const parser *p, const char *text, size_t length, bool *whole) {
    char *end;
    uint64_t bits = p->is_double ? dbits(strtod(text, &end)) : fbits(strtof(text, &end));
    *whole = end == text + length;
    return bits;
}

/* Does the parser's result follow the rule ERANGE? */
static bool parse_passes(const parser *p, int error, uint64_t got, uint64_t want) {
    uint64_t sign = p->is_double ? UINT64_C(1) << 63 : UINT64_C(1) << 31;
    if ((want & ~sign) == format_infinity(p)) return error == ERANGE && got == 0;
    return error == 0 && got == want;
}

static void keep_parse_mismatch(parse_tally *t, uint64_t index, const char *text, size_t length, int error,
                                uint64_t got, uint64_t want, bool whole, bool table) {
    if (t->kept == KEPT) return;
    parse_mismatch *m = &t->first[t->kept++];
    *m = (parse_mismatch){ .index = index, .length = length, .error = error, .got = got, .want = want,
                           .whole = whole, .table = table };
    size_t shown = length < PARSE_SHOWN ? length : PARSE_SHOWN;
    memcpy(m->text, text, shown);
    m->text[shown] = '\0';
}

/* Checks one text, of index `index`; `table` the bits of its hard case,
 * which the oracle's must be, or NULL. */
static void check_parse(const parser *p, parse_tally *t, uint64_t index, const char *text, size_t length,
                        const uint64_t *table) {
    bool whole;
    uint64_t want = parse_oracle(p, text, length, &whole), got;
    int error = p->parse(text, length, &got);
    uint64_t in[3] = { index, 0, 0 };
    t->inputs++;
    t->hash += hash_of(in, (uint64_t)(uint32_t)error, got);
    bool table_wrong = table && *table != want;
    if (!whole || table_wrong || !parse_passes(p, error, got, want)) {
        t->mismatches++;
        keep_parse_mismatch(t, index, text, length, error, got, want, whole, table_wrong);
    }
}

/* --- Making the texts --- */

/* `count` random digits, the first not 0 when nonzero_first. */
static size_t put_random_digits(char *out, uint64_t *s, size_t count, bool nonzero_first) {
    uint64_t r = 0;
    unsigned left = 0;
    for (size_t i = 0; i < count; i++) {
        if (left == 0) {
            r = next_random(s);
            left = 19;
        }
        unsigned d = (unsigned)(r % 10);
        r /= 10;
        left--;
        if (i == 0 && nonzero_first && d == 0) d = 1 + (unsigned)(next_random(s) % 9);
        out[i] = (char)('0' + d);
    }
    return count;
}

/* "e" or "E", a sign or none, and the digits of e. */
static size_t put_exponent(char *out, uint64_t *s, int64_t e) {
    size_t n = 0;
    uint64_t r = next_random(s);
    out[n++] = r & 1 ? 'e' : 'E';
    if (e < 0) out[n++] = '-';
    else if (r & 2) out[n++] = '+';
    if (r & 4 && r & 8) out[n++] = '0';         /* "1e05", as printf writes "1e+05" */
    n += (size_t)sprintf(out + n, "%llu", (unsigned long long)(e < 0 ? -(uint64_t)e : (uint64_t)e));
    return n;
}

static size_t short_text(uint64_t *s, char *out) {
    size_t n = 0;
    uint64_t r = next_random(s);
    if (r % 4 == 0) out[n++] = '-';
    size_t whole = (size_t)(r / 4 % 7), fraction = (size_t)(r / 28 % 9);
    if (whole == 0) {
        out[n++] = '0';
        if (fraction == 0) fraction = 1 + (size_t)(r / 252 % 8);
    } else {
        n += put_random_digits(out + n, s, whole, true);
    }
    if (fraction) {
        out[n++] = '.';
        n += put_random_digits(out + n, s, fraction, false);
    }
    if (r / 2016 % 4 == 0) n += put_exponent(out + n, s, (int64_t)(r / 8064 % 41) - 20);
    out[n] = '\0';
    return n;
}

static size_t printed_text(const parser *p, uint64_t *s, char *out) {
    uint64_t r = next_random(s);
    uint64_t form = next_random(s);
    int n;
    if (p->is_double) {
        uint64_t bits = (r & UINT64_C(0x800fffffffffffff)) | (r % 0x7ff) << 52;
        double x = dfrom(bits);
        n = form % 18 == 17 ? snprintf(out, PARSE_TEXT_MAX, "%.17g", x)
                            : snprintf(out, PARSE_TEXT_MAX, "%.*e", (int)(form % 18), x);
    } else {
        uint32_t bits = ((uint32_t)r & 0x807fffffu) | (uint32_t)(r % 0xff) << 23;
        double x = (double)ffrom(bits);
        n = form % 10 == 9 ? snprintf(out, PARSE_TEXT_MAX, "%.9g", x)
                           : snprintf(out, PARSE_TEXT_MAX, "%.*e", (int)(form % 10), x);
    }
    return (size_t)n;
}

/* Powers of 5 and of 2 in base 10^9, the least significant limb first,
 * for writing a halfway point out: five[n] is 5^n for n up to 1075, and
 * two[k] 2^k for k up to 1024. sweep_parser makes them, once, before its
 * threads start. */
#define LIMB UINT64_C(1000000000)
#define FIVES 1076
#define TWOS 1025

typedef struct {
    size_t    used;
    uint32_t *limb;
} decimal;

static decimal powers_of_five[FIVES], powers_of_two[TWOS];

static void make_powers(decimal *powers, size_t count, uint64_t base) {
    uint32_t number[128] = { 1 };
    size_t used = 1;
    for (size_t n = 0; n < count; n++) {
        powers[n].used = used;
        powers[n].limb = malloc(used * sizeof *number);
        if (!powers[n].limb) { perror("malloc"); exit(2); }
        memcpy(powers[n].limb, number, used * sizeof *number);
        uint64_t carry = 0;
        for (size_t i = 0; i < used; i++) {
            uint64_t t = number[i] * base + carry;
            number[i] = (uint32_t)(t % LIMB);
            carry = t / LIMB;
        }
        if (carry) number[used++] = (uint32_t)carry;
    }
}

static void make_parse_powers(void) {
    if (powers_of_five[0].limb) return;
    make_powers(powers_of_five, FIVES, 5);
    make_powers(powers_of_two, TWOS, 2);
}

/* The digits of odd * power, for odd < 2^54, with no zero in front: the
 * product in base 10^9, as odd = a * 10^9 + b. */
static size_t put_product(char *out, const decimal *power, uint64_t odd) {
    uint32_t product[136] = { 0 };
    uint64_t a = odd / LIMB, b = odd % LIMB, carry = 0;
    size_t used = power->used;
    for (size_t i = 0; i < used; i++) {
        uint64_t t = power->limb[i] * b + carry;
        product[i] = (uint32_t)(t % LIMB);
        carry = t / LIMB;
    }
    product[used] = (uint32_t)(carry % LIMB);
    product[used + 1] = (uint32_t)(carry / LIMB);
    carry = 0;
    for (size_t i = 0; i < used + 1; i++) {
        uint64_t t = product[i + 1] + (i < used ? power->limb[i] * a : 0) + carry;
        product[i + 1] = (uint32_t)(t % LIMB);
        carry = t / LIMB;
    }
    used += 2;
    while (used > 1 && product[used - 1] == 0) used--;
    size_t n = (size_t)sprintf(out, "%u", product[used - 1]);
    for (size_t i = used - 1; i-- > 0;) n += (size_t)sprintf(out + n, "%09u", product[i]);
    return n;
}

static size_t halfway_text(const parser *p, uint64_t *s, char *out) {
    int fraction_bits = p->is_double ? 52 : 23, least = p->is_double ? -1074 : -149;
    uint64_t infinity = format_infinity(p);
    uint64_t r = next_random(s);
    uint64_t where = next_random(s);
    uint64_t b;
    switch (where % 8) {
    case 0:  b = r % 4; break;                                          /* the smallest subnormals */
    case 1:  b = (UINT64_C(1) << fraction_bits) - 2 + r % 4; break;     /* the edge of the normals */
    case 2:  b = infinity - 1 - r % 4; break;                           /* the largest values */
    default: b = r % infinity; break;
    }
    /* The halfway point above b: (2m + 1) * 2^k, which is (2m + 1) * 5^-k
     * / 10^-k when k < 0. Its digits D, all of them: below 1, D is odd and
     * ends in 5, and above, an integer, it may end in zeros, which go. */
    uint64_t field = b >> fraction_bits, m = b & ((UINT64_C(1) << fraction_bits) - 1);
    int k = least - 1;
    if (field) {
        m |= UINT64_C(1) << fraction_bits;
        k += (int)field - 1;
    }
    char digits[PARSE_TEXT_MAX];
    size_t count = put_product(digits, k < 0 ? &powers_of_five[-k] : &powers_of_two[k], 2 * m + 1);
    int64_t exponent = (int64_t)count - 1 + (k < 0 ? k : 0);
    while (count > 1 && digits[count - 1] == '0') count--;
    /* "d.ddd", or "d" */
    size_t n = 0;
    out[n++] = digits[0];
    if (count > 1) {
        out[n++] = '.';
        memcpy(out + n, digits + 1, count - 1);
        n += count - 1;
    }
    uint64_t how = where / 8 % 3, zeros = where / 24 % 41;
    if (how) {
        if (count == 1) out[n++] = '.';
        if (how == 1) {                     /* just above */
            memset(out + n, '0', zeros);
            n += zeros;
            out[n++] = '1';
        } else {                            /* just below: its last digit is not 0 */
            out[n - (count == 1 ? 2 : 1)]--;
            memset(out + n, '9', zeros + 1);
            n += zeros + 1;
        }
    }
    return n + put_exponent(out + n, s, exponent);
}

static size_t long_text(const parser *p, uint64_t *s, char *out) {
    size_t n = 0;
    uint64_t r = next_random(s);
    if (r & 1) out[n++] = '-';
    size_t count = r / 2 % 8 == 0 ? 20 + (size_t)(r / 16 % 781) : 20 + (size_t)(r / 16 % 101);
    uint64_t r2 = next_random(s);
    size_t point = (size_t)(r2 % (count + 1));
    /* The power of ten of the value's first digit: from 20 below the least
     * subnormal's to 4 above the largest value's. */
    int64_t lowest = p->is_double ? -344 : -65, highest = p->is_double ? 312 : 42;
    int64_t target = lowest + (int64_t)(r2 / (count + 1) % (uint64_t)(highest - lowest + 1));
    int64_t exponent;
    if (point == 0) {
        out[n++] = '0';
        out[n++] = '.';
        n += put_random_digits(out + n, s, count, true);
        exponent = target + 1;
    } else {
        n += put_random_digits(out + n, s, point, true);
        if (point < count) {
            out[n++] = '.';
            n += put_random_digits(out + n, s, count - point, false);
        }
        exponent = target - (int64_t)point + 1;
    }
    n += put_exponent(out + n, s, exponent);
    return n;
}

static size_t limits_text(const parser *p, uint64_t *s, char *out) {
    static const int doubles[] = { -324, -323, -308, -307, 308, 309 }, floats[] = { -46, -45, -38, -37, 38, 39 };
    size_t n = 0;
    uint64_t r = next_random(s);
    if (r & 1) out[n++] = '-';
    size_t count = 1 + (size_t)(r / 2 % 25);
    uint64_t variant = r / 50 % 8;
    int64_t center = p->is_double ? doubles[r / 400 % 6] : floats[r / 400 % 6];
    int64_t near = (int64_t)(r / 2400 % 5) - 2;
    if (variant < 4) {                              /* "ddd" e X */
        n += put_random_digits(out + n, s, count, true);
        n += put_exponent(out + n, s, center + near - (int64_t)count + 1);
    } else if (variant < 6) {                       /* "d.dd" e X */
        n += put_random_digits(out + n, s, 1, true);
        if (count > 1) {
            out[n++] = '.';
            n += put_random_digits(out + n, s, count - 1, false);
        }
        n += put_exponent(out + n, s, center + near);
    } else if (variant == 6) {                      /* far out of range */
        n += put_random_digits(out + n, s, count, true);
        uint64_t far = next_random(s);
        if (far & 1) {
            int64_t e = 400 + (int64_t)(far / 2 % 1000000);
            n += put_exponent(out + n, s, far & 2 ? -e : e);
        } else {                                    /* past 64 bits */
            out[n++] = 'e';
            if (far & 2) out[n++] = '-';
            n += put_random_digits(out + n, s, 15 + (size_t)(far / 4 % 11), true);
        }
    } else {                                        /* "0.000ddd" e X */
        size_t zeros = 1 + (size_t)(r / 2400 % 300);
        out[n++] = '0';
        out[n++] = '.';
        memset(out + n, '0', zeros);
        n += zeros;
        n += put_random_digits(out + n, s, count, true);
        n += put_exponent(out + n, s, center + (int64_t)zeros + 1);
    }
    out[n] = '\0';
    return n;
}

static size_t zero_text(uint64_t *s, char *out) {
    size_t n = 0;
    uint64_t r = next_random(s);
    if (r & 1) out[n++] = '-';
    out[n++] = '0';
    if (r & 2) {
        size_t zeros = 1 + (size_t)(r / 4 % 60);
        out[n++] = '.';
        memset(out + n, '0', zeros);
        n += zeros;
    }
    if (r & 256) {
        if (r & 512) {
            n += put_exponent(out + n, s, (int64_t)(r / 1024 % 2000001) - 1000000);
        } else {
            out[n++] = 'e';
            n += put_random_digits(out + n, s, 1 + (size_t)(r / 1024 % 30), false);
        }
    }
    out[n] = '\0';
    return n;
}

/* The text of index i, of the kind its index gives: of each 16, four
 * short, four printed, three halfway, two long, two limits and a zero. */
static size_t parse_text(const parser *p, uint64_t *s, uint64_t i, char *out) {
    size_t n;
    switch (i % 16) {
    case 0: case 1: case 2: case 3:  n = short_text(s, out); break;
    case 4: case 5: case 6: case 7:  n = printed_text(p, s, out); break;
    case 8: case 9: case 10:         n = halfway_text(p, s, out); break;
    case 11: case 12:                n = long_text(p, s, out); break;
    case 13: case 14:                n = limits_text(p, s, out); break;
    default:                         n = zero_text(s, out); break;
    }
    out[n] = '\0';
    return n;
}

/* --- Sweeping a parser --- */

static uint64_t parse_chunk_count(void) {
    return (parse_samples + SAMPLE_CHUNK - 1) / SAMPLE_CHUNK;
}

static void sweep_parser_chunk(const parser *p, uint64_t chunk, parse_tally *t) {
    uint64_t state = mix(seed * 0x2545f4914f6cdd1du + (uint64_t)(p - parsers + 1) * 0x8cb92ba72f3d8dd7u
                         + chunk * 0x9e3779b97f4a7c15u);
    uint64_t first = chunk * SAMPLE_CHUNK, size = parse_samples - first;
    if (size > SAMPLE_CHUNK) size = SAMPLE_CHUNK;
    char text[PARSE_TEXT_MAX];
    for (uint64_t k = 0; k < size; k++) {
        size_t length = parse_text(p, &state, first + k, text);
        check_parse(p, t, first + k, text, length, NULL);
    }
}

typedef struct {
    const parser        *p;
    uint64_t             chunks;
    atomic_uint_fast64_t next;
    parse_tally         *tallies;   /* one per chunk */
} parse_work;

static void *parse_worker(void *arg) {
    parse_work *w = arg;
    for (;;) {
        uint64_t chunk = atomic_fetch_add(&w->next, 1);
        if (chunk >= w->chunks) return NULL;
        sweep_parser_chunk(w->p, chunk, &w->tallies[chunk]);
    }
}

static const char *parse_error_name(int error) {
    switch (error) {
    case 0:      return "OK";
    case ERANGE: return "LC_ERR_RANGE";
    case EINVAL: return "LC_ERR_INVAL";
    case -1:     return ".value not 0";
    default:     return "another error";
    }
}

static void print_parse_mismatch(const parser *p, const parse_mismatch *m) {
    int digits = p->is_double ? 16 : 8;
    if (m->index >> 63) printf("    hard case %llu: ", (unsigned long long)(m->index & ~(UINT64_C(1) << 63)));
    else printf("    text %llu: ", (unsigned long long)m->index);
    printf("%s(\"%s\"%s", p->name, m->text, m->length > PARSE_SHOWN ? "..." : "");
    if (m->length > PARSE_SHOWN) printf(" (%zu bytes)", m->length);
    printf("): %s 0x%0*llx, want 0x%0*llx (%s)", parse_error_name(m->error), digits,
           (unsigned long long)m->got, digits, (unsigned long long)m->want, p->oracle);
    if (!m->whole) printf(", which %s did not read whole: a bug of the tool", p->oracle);
    if (m->table) printf(", not the bits of the table's line");
    printf("\n");
}

/* Sweeps one parser: its hard cases, then the random texts. Whether every
 * one passed. */
static bool sweep_parser(const parser *p, int threads) {
    parse_work w = { .p = p, .chunks = parse_chunk_count() };
    make_parse_powers();
    atomic_init(&w.next, 0);
    w.tallies = calloc(w.chunks + 1, sizeof *w.tallies);
    pthread_t *ids = calloc((size_t)threads, sizeof *ids);
    if (!w.tallies || !ids) { perror("calloc"); exit(2); }
    double start = now();
    /* The hard cases, in a tally of their own after the chunks'. */
    parse_tally *cases = &w.tallies[w.chunks];
    size_t case_count = 0;
    for (size_t j = 0; j < sizeof parse_cases / sizeof parse_cases[0]; j++) {
        if (parse_cases[j].is_double != p->is_double) continue;
        case_count++;
        check_parse(p, cases, UINT64_C(1) << 63 | j, parse_cases[j].text, parse_cases[j].length,
                    &parse_cases[j].bits);
    }
    for (int i = 0; i < threads; i++)
        if (pthread_create(&ids[i], NULL, parse_worker, &w) != 0) { perror("pthread_create"); exit(2); }
    for (int i = 0; i < threads; i++) pthread_join(ids[i], NULL);
    double seconds = now() - start;

    parse_tally all = { 0 };
    int shown = 0;
    for (uint64_t c = 0; c <= w.chunks; c++) {
        const parse_tally *t = &w.tallies[(c + w.chunks) % (w.chunks + 1)];   /* the hard cases first */
        all.inputs += t->inputs;
        all.mismatches += t->mismatches;
        all.hash += t->hash;
        for (int k = 0; k < t->kept && shown < 8; k++, shown++) {
            if (!shown) printf("  %s: mismatches, the first in input order:\n", p->name);
            print_parse_mismatch(p, &t->first[k]);
        }
    }
    printf("%-13s %12llu inputs  %llu mismatches  oracle %s  %zu hard cases  hash %016llx  %.1f s\n", p->name,
           (unsigned long long)all.inputs, (unsigned long long)all.mismatches, p->oracle, case_count,
           (unsigned long long)all.hash, seconds);
    fflush(stdout);
    free(ids);
    free(w.tallies);
    return all.mismatches == 0;
}

static const parser *find_parser(const char *name) {
    for (size_t i = 0; i < PARSER_COUNT; i++)
        if (strcmp(parsers[i].name, name) == 0) return &parsers[i];
    return NULL;
}

static void list_parsers(void) {
    for (size_t i = 0; i < PARSER_COUNT; i++)
        printf("%-13s %-31s 0 ulp  ERANGE    oracle %s\n", parsers[i].name, parsers[i].what, parsers[i].oracle);
}

/* --- main --- */

static const function *find(const char *name) {
    for (size_t i = 0; i < FUNCTION_COUNT; i++)
        if (strcmp(functions[i].name, name) == 0) return &functions[i];
    return NULL;
}

/* The first lines of a case file: what it holds, and the names that -c
 * was given, in their order, so that the file can be written again. */
static void print_case_header(const function *const *chosen, size_t count) {
    printf("/*\n"
           " * Hard cases of lightc's math functions, written by \"build/math-sweep -c\"\n"
           " * with the names below: do not edit, regenerate. A suite of tests/\n"
           " * includes it through tests/math_cases.h. Each line is CASE_<kind>(name,\n"
           " * inputs..., result), the bits of each value. The result is the host\n"
           " * libm's, glibc %s here; or lightc's rule where C leaves it open; or,\n"
           " * for a function that tools/math-sweep.c has a reference for, the\n"
           " * correctly rounded result by the reference, the host's long double\n"
           " * function. A NaN is written as the default quiet NaN, which stands for\n"
           " * any quiet NaN, but under the rule NAN_BITS. tools/math-sweep.c lists\n"
           " * the inputs and the rules.\n"
           " *\n"
           " * Names:", gnu_get_libc_version());
    int column = 9;
    for (size_t i = 0; i < count; i++) {
        int width = (int)strlen(chosen[i]->name) + 1;
        if (column + width > 76) { printf("\n *"); column = 2; }
        printf(" %s", chosen[i]->name);
        column += width;
    }
    printf("\n */\n");
}

static void usage(void) {
    fprintf(stderr, "usage: math-sweep [-t THREADS] [-n LOG2] [-e LOG2] [-s SEED] [-r] [-h COUNT] [NAME...]\n"
                    "       math-sweep -l\n"
                    "       math-sweep -c [NAME...]\n");
    exit(2);
}

int main(int argc, char **argv) {
    long threads = sysconf(_SC_NPROCESSORS_ONLN);
    bool list = false, cases = false;
    int opt;
    while ((opt = getopt(argc, argv, "t:n:e:s:lcrh:")) != -1) {
        switch (opt) {
        case 't': threads = strtol(optarg, NULL, 10); break;
        case 'n': {
            long log2 = strtol(optarg, NULL, 10);
            if (log2 < 0 || log2 > 40) usage();
            float_samples = double_samples = parse_samples = UINT64_C(1) << log2;
            break;
        }
        case 'e':
            float_log2 = (int)strtol(optarg, NULL, 10);
            if (float_log2 < 0 || float_log2 > 32) usage();
            break;
        case 's': seed = strtoull(optarg, NULL, 0); break;
        case 'l': list = true; break;
        case 'c': cases = true; break;
        case 'r': check_rounding = true; break;
        case 'h':
            hardest_count = (int)strtol(optarg, NULL, 10);
            if (hardest_count < 1 || hardest_count > HARD_MAX) usage();
            break;
        default: usage();
        }
    }
    if (threads < 1) threads = 1;
    for (size_t i = 0; i < FUNCTION_COUNT; i++)
        for (size_t j = 0; j < COUNT(extras); j++)
            if (strcmp(extras[j].name, functions[i].name) == 0) extra_of_function[i] = &extras[j];

    const function *chosen[FUNCTION_COUNT];
    size_t count = 0;
    /* The compiler helpers to sweep after the functions: every one when no
     * NAME is given, but for -c, which prints no case of theirs. */
    const helper *chosen_helpers[HELPER_COUNT];
    size_t helper_count = 0;
    /* And the decimal parsers after them, the same way. */
    const parser *chosen_parsers[PARSER_COUNT];
    size_t parser_count = 0;
    if (optind == argc) {
        for (size_t i = 0; i < FUNCTION_COUNT; i++) chosen[count++] = &functions[i];
        for (size_t i = 0; i < HELPER_COUNT && !cases; i++) chosen_helpers[helper_count++] = &helpers[i];
        for (size_t i = 0; i < PARSER_COUNT && !cases; i++) chosen_parsers[parser_count++] = &parsers[i];
    } else {
        for (int i = optind; i < argc; i++) {
            const function *f = find(argv[i]);
            const helper *h = f ? NULL : find_helper(argv[i]);
            const parser *q = f || h ? NULL : find_parser(argv[i]);
            if (h) {
                if (helper_count < HELPER_COUNT) chosen_helpers[helper_count++] = h;
                continue;
            }
            if (q) {
                if (parser_count < PARSER_COUNT) chosen_parsers[parser_count++] = q;
                continue;
            }
            if (!f) { fprintf(stderr, "math-sweep: no function %s; -l lists them\n", argv[i]); return 2; }
            if (count < FUNCTION_COUNT) chosen[count++] = f;
        }
    }

    if (list) {
        for (size_t i = 0; i < FUNCTION_COUNT; i++)
            printf("%-11s %-31s %u ulp  %s\n", functions[i].name, kind_names[functions[i].kind],
                   functions[i].ulps, rule_names[functions[i].rule]);
        list_helpers();
        list_parsers();
        return 0;
    }

    if (cases && helper_count) {
        fprintf(stderr, "math-sweep: -c prints no cases of the compiler helpers, which test_compiler_rt "
                        "checks on its own\n");
        return 2;
    }
    if (cases && parser_count) {
        fprintf(stderr, "math-sweep: -c prints no cases of the parsers, whose hard cases are "
                        "tests/data/parse_float_cases.h, which their sweep checks\n");
        return 2;
    }

    if (cases) {
        print_case_header(chosen, count);
        for (size_t i = 0; i < count; i++) print_cases(chosen[i]);
        return 0;
    }

    printf("math-sweep: %zu functions, %ld threads, 2^%d floats, 2^%d samples of fmaf and powf and 2^%d of "
           "each double function, 2^%d texts of each parser, seed %llu, against glibc %s\n", count, threads,
           float_log2, __builtin_ctzll(float_samples), __builtin_ctzll(double_samples),
           __builtin_ctzll(parse_samples), (unsigned long long)seed, gnu_get_libc_version());
    if (helper_count) print_helper_banner(chosen_helpers, helper_count);
    double start = now();
    size_t failed = 0;
    for (size_t i = 0; i < count; i++)
        if (!sweep(chosen[i], (int)threads)) failed++;
    for (size_t i = 0; i < helper_count; i++)
        if (!sweep_helper(chosen_helpers[i], (int)threads)) failed++;
    for (size_t i = 0; i < parser_count; i++)
        if (!sweep_parser(chosen_parsers[i], (int)threads)) failed++;
    printf("%s: %zu functions, %zu with mismatches, %.1f s\n", failed ? "FAIL" : "PASS",
           count + helper_count + parser_count, failed, now() - start);
    return failed ? 1 : 0;
}

#endif
