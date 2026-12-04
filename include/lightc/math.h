#ifndef LIGHTC_MATH_H
#define LIGHTC_MATH_H

#include "types.h"

/*
 * Floating-point math without libm. <math.h> is libc's, so a program on
 * lightc includes this header instead. <float.h> is the compiler's, and
 * still gives FLT_MAX, FLT_EPSILON, DBL_MANT_DIG and the rest.
 *
 * float is IEEE 754 binary32 and double is binary64, on both arches. This
 * header declares only lc_ names, and each part of it has a section of its
 * own. lightc has no libm, and nothing here needs one.
 */

/* --- The bits of a value --- */

/* The bits of `x`: the sign in bit 31, the exponent in bits 30 to 23 and
 * the fraction in bits 22 to 0. */
[[gnu::const]]
static inline uint32_t lc_float_to_bits(float x) {
    union { float value; uint32_t bits; } u = { .value = x };
    return u.bits;
}

/* The float whose bits are `bits`, laid out as lc_float_to_bits gives them.
 * Every pattern is a float, a signalling NaN too, and none is changed. */
[[gnu::const]]
static inline float lc_float_from_bits(uint32_t bits) {
    union { uint32_t bits; float value; } u = { .bits = bits };
    return u.value;
}

/* The bits of `x`: the sign in bit 63, the exponent in bits 62 to 52 and
 * the fraction in bits 51 to 0. */
[[gnu::const]]
static inline uint64_t lc_double_to_bits(double x) {
    union { double value; uint64_t bits; } u = { .value = x };
    return u.bits;
}

/* The double whose bits are `bits`, laid out as lc_double_to_bits gives
 * them. Every pattern is a double, a signalling NaN too, and none is
 * changed. */
[[gnu::const]]
static inline double lc_double_from_bits(uint64_t bits) {
    union { uint64_t bits; double value; } u = { .bits = bits };
    return u.value;
}

/* --- Classification --- */

/*
 * lc_isnan(x), lc_isinf(x), lc_isfinite(x) and lc_signbit(x) classify a
 * float or a double as <math.h>'s isnan, isinf, isfinite and signbit do,
 * and give a bool:
 *
 *   lc_isnan     x is a NaN, quiet or signalling, of either sign.
 *   lc_isinf     x is +infinity or -infinity.
 *   lc_isfinite  x is neither: a zero, a subnormal or a normal number.
 *   lc_signbit   the sign bit of x is set: for -0, a negative number,
 *                -infinity, and a NaN whose sign bit is set.
 *
 * Each is a type-generic macro that calls the function below for the type
 * of `x`: lc_float_isnan for a float, lc_double_isnan for a double, and so
 * on. `x` is evaluated once and is not converted, so a float is tested as
 * a float. Any other type, long double and the integers among them, does
 * not compile.
 *
 * They test the bits of `x`, not with __builtin_isnan and the like, so
 * that the compiler's flags do not change their answers. Under
 * -ffinite-math-only, which -ffast-math sets, GCC folds __builtin_isnan
 * and __builtin_isinf to false and __builtin_isfinite to true, and under
 * -fno-signed-zeros, which -ffast-math sets too, it folds
 * __builtin_signbit(x) to x < 0, which is false for -0 and for every NaN.
 * clang under -ffinite-math-only goes further: LLVM takes every float
 * argument and load to be neither a NaN nor an infinity, and folds a test
 * of its bits by that too. So under clang with __FINITE_MATH_ONLY__, which
 * -ffinite-math-only and -ffast-math define, each function below passes
 * the bits through an empty asm statement, which LLVM cannot see through;
 * it emits no instruction, but no test is then folded on a constant or
 * vectorized in a loop. These give the class of the value that `x` holds,
 * at every optimization level, with or without -ffast-math, with GCC and
 * with clang, as test_math_fast checks with each. clang also takes
 * -fno-honor-infinities and -fno-honor-nans alone, which define no macro:
 * under either, without -ffinite-math-only, clang may still fold lc_isinf
 * or lc_isnan. Under
 * -ffast-math, though, the compiler also rewrites arithmetic in ways
 * IEEE 754 does not allow, as when it folds x / x to 1 or fuses a * b - c
 * into one operation, so an expression that gives a NaN, an infinity or
 * -0 under IEEE 754 can give another value there: what these test is the
 * value the compiled code produced.
 */
#define lc_isnan(x) \
    _Generic((x), float: lc_float_isnan, double: lc_double_isnan)(x)
#define lc_isinf(x) \
    _Generic((x), float: lc_float_isinf, double: lc_double_isinf)(x)
#define lc_isfinite(x) \
    _Generic((x), float: lc_float_isfinite, double: lc_double_isfinite)(x)
#define lc_signbit(x) \
    _Generic((x), float: lc_float_signbit, double: lc_double_signbit)(x)

/* Whether `x` is a NaN: lc_isnan for a float. */
[[gnu::const]]
static inline bool lc_float_isnan(float x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint32_t bits = lc_float_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffu) > 0x7f800000u;
#else
    return (lc_float_to_bits(x) & 0x7fffffffu) > 0x7f800000u;
#endif
}

/* Whether `x` is an infinity: lc_isinf for a float. */
[[gnu::const]]
static inline bool lc_float_isinf(float x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint32_t bits = lc_float_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffu) == 0x7f800000u;
#else
    return (lc_float_to_bits(x) & 0x7fffffffu) == 0x7f800000u;
#endif
}

/* Whether `x` is neither a NaN nor an infinity: lc_isfinite for a float. */
[[gnu::const]]
static inline bool lc_float_isfinite(float x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint32_t bits = lc_float_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffu) < 0x7f800000u;
#else
    return (lc_float_to_bits(x) & 0x7fffffffu) < 0x7f800000u;
#endif
}

/* Whether the sign bit of `x` is set: lc_signbit for a float. */
[[gnu::const]]
static inline bool lc_float_signbit(float x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint32_t bits = lc_float_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits >> 31) != 0;
#else
    return (lc_float_to_bits(x) >> 31) != 0;
#endif
}

/* Whether `x` is a NaN: lc_isnan for a double. */
[[gnu::const]]
static inline bool lc_double_isnan(double x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint64_t bits = lc_double_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffffffffffu) > 0x7ff0000000000000u;
#else
    return (lc_double_to_bits(x) & 0x7fffffffffffffffu) > 0x7ff0000000000000u;
#endif
}

/* Whether `x` is an infinity: lc_isinf for a double. */
[[gnu::const]]
static inline bool lc_double_isinf(double x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint64_t bits = lc_double_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffffffffffu) == 0x7ff0000000000000u;
#else
    return (lc_double_to_bits(x) & 0x7fffffffffffffffu) == 0x7ff0000000000000u;
#endif
}

/* Whether `x` is neither a NaN nor an infinity: lc_isfinite for a double. */
[[gnu::const]]
static inline bool lc_double_isfinite(double x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint64_t bits = lc_double_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits & 0x7fffffffffffffffu) < 0x7ff0000000000000u;
#else
    return (lc_double_to_bits(x) & 0x7fffffffffffffffu) < 0x7ff0000000000000u;
#endif
}

/* Whether the sign bit of `x` is set: lc_signbit for a double. */
[[gnu::const]]
static inline bool lc_double_signbit(double x) {
#if defined(__clang__) && defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__
    uint64_t bits = lc_double_to_bits(x);
    __asm__("" : "+r"(bits));
    return (bits >> 63) != 0;
#else
    return (lc_double_to_bits(x) >> 63) != 0;
#endif
}

/* --- Constants --- */

/*
 * Positive infinity and a quiet NaN, as floats, as <math.h>'s INFINITY and
 * NAN are. A float converts to a double exactly, class and sign kept, so
 * they serve for doubles too. LC_NAN's bits are 0x7fc00000: sign clear,
 * the quiet bit set and no payload. Both are constant expressions, which
 * static initializers can use. Under -ffinite-math-only they keep their
 * bits, and lc_isinf and lc_isnan still recognize them, but the compiler
 * then assumes no value is either, so arithmetic and comparisons on them
 * can give anything.
 */
#define LC_INFINITY (__builtin_inff())
#define LC_NAN      (__builtin_nanf(""))

/*
 * π, e and ln 2, correctly rounded: LC_PI, LC_E and LC_LN2 are doubles,
 * and LC_PI_F, LC_E_F and LC_LN2_F floats. Each is a decimal literal with
 * 36 digits after the point, far more than either type holds, which the
 * compiler rounds once, to the nearest value of its type: each float is
 * the nearest float to its constant, not the double rounded again.
 */
#define LC_PI    3.141592653589793238462643383279502884
#define LC_PI_F  3.141592653589793238462643383279502884f
#define LC_E     2.718281828459045235360287471352662498
#define LC_E_F   2.718281828459045235360287471352662498f
#define LC_LN2   0.693147180559945309417232121458176568
#define LC_LN2_F 0.693147180559945309417232121458176568f

/* --- Exact functions --- */

/*
 * lc_sqrtf, lc_floorf and the functions below are <math.h>'s functions of
 * the same names without lc_: each for floats, and each but lc_lrintf,
 * lc_fabsf, lc_copysignf, lc_frexpf, lc_ldexpf and lc_scalbnf for doubles
 * too. Each is exact: its result is the correctly rounded one, bit for
 * bit, with C23 Annex F's special values, and the same bits on x86_64 and
 * aarch64. No errno is set and no FP flag is read, and the rounding mode
 * is always to nearest, ties to even, as lightc never changes it. A NaN
 * in gives a quiet NaN out, whose sign and payload are not specified;
 * lc_fabsf and lc_copysignf alone keep a NaN as it is but for its sign
 * bit, a signalling one too, as IEEE 754 says they do.
 *
 * Where C leaves the result open, lightc gives:
 *
 *   lc_rintf, lc_nearbyintf   the same function: the nearest integer, ties
 *                             to even; and so lc_rint and lc_nearbyint;
 *   lc_fminf, lc_fmaxf        -0 for lc_fminf of -0 and +0, either way
 *                             round, and +0 for lc_fmaxf of them; a NaN
 *                             and a number give the number, and a
 *                             signalling NaN gives a quiet NaN, as
 *                             aarch64's fminnm and fmaxnm do; and so the
 *                             double forms;
 *   lc_lrintf                 the nearest long, ties to even, saturated:
 *                             0 for a NaN, LONG_MAX for 2^63 and above,
 *                             LONG_MIN below -2^63;
 *   lc_frexpf                 0 in *exponent for ±0, an infinity or a NaN.
 *
 * Each is a static inline function over the GCC builtin of its name, such
 * as __builtin_floorf, so it compiles to one instruction where the target
 * has one, also in a function with a target("...") attribute: sqrtss,
 * roundss (SSE4.1) and vfmadd (FMA) on x86_64; fsqrt, frintm and the other
 * frint, fmadd, fminnm and fmaxnm on aarch64. Elsewhere GCC calls the
 * function of the standard name, floorf or fmaf, which liblightc.a defines
 * and no lightc header declares, so a program calls only the lc_ names: on
 * baseline x86_64, the rounding functions, fma, fmin, fmax, frexp, ldexp
 * and scalbn are calls.
 *
 * clang takes the same builtins, but not all of them to the same results.
 * Its fmin and fmax are LLVM's minnum and maxnum, which may give either
 * zero for -0 and +0, and give the number for a signalling NaN; its frexp,
 * ldexp and scalbn are intrinsics that leave a NaN as it is and the
 * exponent of an infinity unspecified, and may fold ldexp(x, 0) to `x`;
 * and its lrint of a float out of range is no particular value. So under
 * clang lc_fminf, lc_fmaxf, lc_fmin, lc_fmax, lc_frexpf, lc_ldexpf and
 * lc_scalbnf call the library's function of the standard name, which a
 * declaration inside each names by an asm label, and lc_lrintf tests the
 * range on aarch64 too. A program built with clang must be built with
 * -ffreestanding, as lightc.pc's Cflags give: without it clang would take
 * the call for one to libm's, which it may turn back into its builtin. The
 * other builtins give these results under clang too.
 *
 * lc_sqrtf and lc_sqrt are one instruction under -fno-math-errno, which
 * lightc.pc's Cflags give. Without it GCC also tests for a negative
 * argument and then calls sqrtf, which gives the same result. Under
 * -ffast-math, though, GCC may rewrite these as it rewrites the program's
 * own arithmetic: it may give +0 for -0, or the other argument of lc_fminf
 * for a NaN. And when either compiler folds a call on constants, or
 * otherwise sees that an argument is a signalling NaN, it may take it for
 * a quiet one, or let it through unquieted: a signalling NaN comes out
 * quiet from a call made at run time.
 */

/* The square root of `x`, correctly rounded: -0 for -0, and a NaN for any
 * x below 0. */
[[gnu::const]]
static inline float lc_sqrtf(float x) {
    return __builtin_sqrtf(x);
}

/* The square root of `x`, correctly rounded: lc_sqrtf for a double. */
[[gnu::const]]
static inline double lc_sqrt(double x) {
    return __builtin_sqrt(x);
}

/* The largest integer not above `x`, as a float: -1 for -0.5, and `x`
 * itself for ±0, an infinity and any float of 2^23 or more. */
[[gnu::const]]
static inline float lc_floorf(float x) {
    return __builtin_floorf(x);
}

/* The largest integer not above `x`: lc_floorf for a double, where every
 * double of 2^52 or more is an integer. */
[[gnu::const]]
static inline double lc_floor(double x) {
    return __builtin_floor(x);
}

/* The smallest integer not below `x`, as a float: -0 for -0.5. */
[[gnu::const]]
static inline float lc_ceilf(float x) {
    return __builtin_ceilf(x);
}

/* The smallest integer not below `x`: lc_ceilf for a double. */
[[gnu::const]]
static inline double lc_ceil(double x) {
    return __builtin_ceil(x);
}

/* `x` rounded toward zero to an integer, as a float, with the sign of `x`:
 * -0 for -0.5. */
[[gnu::const]]
static inline float lc_truncf(float x) {
    return __builtin_truncf(x);
}

/* `x` rounded toward zero to an integer: lc_truncf for a double. */
[[gnu::const]]
static inline double lc_trunc(double x) {
    return __builtin_trunc(x);
}

/* The integer nearest `x`, as a float, ties away from zero: 3 for 2.5 and
 * -3 for -2.5, with the sign of `x`. */
[[gnu::const]]
static inline float lc_roundf(float x) {
    return __builtin_roundf(x);
}

/* The integer nearest `x`, ties away from zero: lc_roundf for a double. */
[[gnu::const]]
static inline double lc_round(double x) {
    return __builtin_round(x);
}

/* The integer nearest `x`, as a float, ties to even: 2 for 2.5 and for
 * 1.5, with the sign of `x`. It is lc_nearbyintf: the rounding mode is
 * always to nearest, and no flag is read. */
[[gnu::const]]
static inline float lc_rintf(float x) {
    return __builtin_nearbyintf(x);
}

/* The integer nearest `x`, ties to even: lc_rintf for a double. */
[[gnu::const]]
static inline double lc_rint(double x) {
    return __builtin_nearbyint(x);
}

/* The integer nearest `x`, as a float, ties to even: lc_rintf. */
[[gnu::const]]
static inline float lc_nearbyintf(float x) {
    return __builtin_nearbyintf(x);
}

/* The integer nearest `x`, ties to even: lc_rint. */
[[gnu::const]]
static inline double lc_nearbyint(double x) {
    return __builtin_nearbyint(x);
}

/*
 * The long nearest `x`, ties to even, saturated: 0 for a NaN, LONG_MAX for
 * 2^63, +infinity and every float between, and LONG_MIN for -infinity and
 * every float below -2^63; -2^63 itself is LONG_MIN, exactly. On x86_64
 * this is cvtss2si after a test of the range, as that instruction gives
 * LONG_MIN for each of those; aarch64's fcvtzs saturates as this does, so
 * under GCC the test there is only for a constant `x`, which GCC folds by
 * its own rules. clang's lrint gives no particular value out of range, so
 * under clang the test is made on both arches.
 */
[[gnu::const]]
static inline long lc_lrintf(float x) {
#if defined(__aarch64__) && !defined(__clang__)
    if (!__builtin_constant_p(x)) return __builtin_lrintf(x);
#endif
    uint32_t magnitude = lc_float_to_bits(x) & 0x7fffffffu;
    if (magnitude >= 0x5f000000u) {             /* 2^63 or more, or a NaN */
        if (magnitude > 0x7f800000u) return 0;
        return lc_float_signbit(x) ? -__LONG_MAX__ - 1 : __LONG_MAX__;
    }
    return __builtin_lrintf(x);
}

/* `x` times `y`, plus `z`, rounded once: the exact x * y + z, correctly
 * rounded. A NaN for an infinity times 0, and for an infinite product
 * plus the opposite infinity, but not for a finite product too large for a
 * float plus an infinity, which gives that infinity. */
[[gnu::const]]
static inline float lc_fmaf(float x, float y, float z) {
    return __builtin_fmaf(x, y, z);
}

/* `x` times `y`, plus `z`, rounded once: lc_fmaf for a double. */
[[gnu::const]]
static inline double lc_fma(double x, double y, double z) {
    return __builtin_fma(x, y, z);
}

/* The smaller of `x` and `y`: the number when one is a NaN, -0 for -0 and
 * +0 in either order, and a quiet NaN when both are NaNs or either is a
 * signalling NaN. */
[[gnu::const]]
static inline float lc_fminf(float x, float y) {
#if defined(__clang__)
    [[gnu::const]] extern float lc_math_fminf_(float, float) __asm__("fminf");
    return lc_math_fminf_(x, y);
#else
    return __builtin_fminf(x, y);
#endif
}

/* The smaller of `x` and `y`: lc_fminf for a double. */
[[gnu::const]]
static inline double lc_fmin(double x, double y) {
#if defined(__clang__)
    [[gnu::const]] extern double lc_math_fmin_(double, double) __asm__("fmin");
    return lc_math_fmin_(x, y);
#else
    return __builtin_fmin(x, y);
#endif
}

/* The larger of `x` and `y`: the number when one is a NaN, +0 for -0 and
 * +0 in either order, and a quiet NaN when both are NaNs or either is a
 * signalling NaN. */
[[gnu::const]]
static inline float lc_fmaxf(float x, float y) {
#if defined(__clang__)
    [[gnu::const]] extern float lc_math_fmaxf_(float, float) __asm__("fmaxf");
    return lc_math_fmaxf_(x, y);
#else
    return __builtin_fmaxf(x, y);
#endif
}

/* The larger of `x` and `y`: lc_fmaxf for a double. */
[[gnu::const]]
static inline double lc_fmax(double x, double y) {
#if defined(__clang__)
    [[gnu::const]] extern double lc_math_fmax_(double, double) __asm__("fmax");
    return lc_math_fmax_(x, y);
#else
    return __builtin_fmax(x, y);
#endif
}

/* `x` with its sign bit clear: a NaN keeps its other bits, a signalling
 * one too. */
[[gnu::const]]
static inline float lc_fabsf(float x) {
    return __builtin_fabsf(x);
}

/* `x` with the sign bit of `y`, whatever `y` is, a NaN too: a NaN `x`
 * keeps its other bits. */
[[gnu::const]]
static inline float lc_copysignf(float x, float y) {
    return __builtin_copysignf(x, y);
}

/*
 * `x` split into a fraction and a power of 2: the result has the sign of
 * `x` and a magnitude in [0.5, 1), and `x` is the result times 2 to the
 * power stored in *exponent. A subnormal `x` gives a normal fraction. For
 * ±0 and an infinity the result is `x`, for a NaN a quiet NaN, and for
 * each of them *exponent is 0.
 */
static inline float lc_frexpf(float x, int *exponent) {
#if defined(__clang__)
    extern float lc_math_frexpf_(float, int *) __asm__("frexpf");
    return lc_math_frexpf_(x, exponent);
#else
    return __builtin_frexpf(x, exponent);
#endif
}

/* `x` times 2 to the power `n`, rounded once: exact unless the result is
 * subnormal, and an infinity or ±0, of the sign of `x`, when it is too
 * large or too small for a float. Any int `n` is taken. */
[[gnu::const]]
static inline float lc_ldexpf(float x, int n) {
#if defined(__clang__)
    [[gnu::const]] extern float lc_math_ldexpf_(float, int) __asm__("ldexpf");
    return lc_math_ldexpf_(x, n);
#else
    return __builtin_ldexpf(x, n);
#endif
}

/* `x` times 2 to the power `n`, rounded once: lc_ldexpf, as a float's
 * radix is 2. */
[[gnu::const]]
static inline float lc_scalbnf(float x, int n) {
#if defined(__clang__)
    [[gnu::const]] extern float lc_math_scalbnf_(float, int) __asm__("scalbnf");
    return lc_math_scalbnf_(x, n);
#else
    return __builtin_scalbnf(x, n);
#endif
}

/* --- Exponentials and logarithms --- */

/*
 * lc_expf, lc_exp2f, lc_logf and lc_log2f are <math.h>'s expf, exp2f,
 * logf and log2f. Each is correctly rounded: its result is the float
 * nearest the exact value, ties to even, for every float, so within half
 * an ulp, where lightc promises 1 ulp. The special values are C23 Annex
 * F's, and the bits are the same on x86_64 and aarch64. No errno is set
 * and no FP flag is read, and the default FP environment is assumed:
 * rounding to nearest, subnormals kept. A NaN in gives a quiet NaN out,
 * of no particular sign or payload.
 *
 * They are functions of liblightc.a, not inline: no target has an
 * instruction for them. So they give the same result whatever the
 * compiler and its flags, -ffast-math too, and on constants, which the
 * compiler cannot fold. liblightc.a also defines expf, exp2f, logf and
 * log2f, the same functions under the standard names, which GCC and clang
 * call for __builtin_expf and the like, and which no lightc header
 * declares.
 */

/* e to the power `x`, correctly rounded. It is 1 for ±0, +infinity from
 * about 88.72 and for +infinity, a subnormal below about -87.34, and +0
 * below about -103.97 and for -infinity. */
[[gnu::const]]
float lc_expf(float x);

/* 2 to the power `x`, correctly rounded. It is exact for an integer `x`
 * from -149 to 127, 1 for ±0, +infinity from 128 and for +infinity, a
 * subnormal below -126, and +0 from -150 down and for -infinity. */
[[gnu::const]]
float lc_exp2f(float x);

/* The natural logarithm of `x`, correctly rounded. It is -infinity for
 * ±0, a NaN for any `x` below 0, -infinity included, +0 for 1, and
 * +infinity for +infinity. */
[[gnu::const]]
float lc_logf(float x);

/* The base-2 logarithm of `x`, correctly rounded. It has lc_logf's
 * special values, and is exactly `e` for `x` = 2^e, from -149 to 127. */
[[gnu::const]]
float lc_log2f(float x);

/* --- Sines and cosines --- */

/*
 * lc_sinf, lc_cosf and lc_sincosf are <math.h>'s sinf and cosf, and the
 * sincosf that GNU libcs add, of `x` in radians. Each is correctly
 * rounded: its result is the float nearest the exact value, ties to even,
 * for every float, so within half an ulp, where lightc promises 1 ulp.
 * Every float is reduced by multiples of 2pi with enough bits of pi, so a
 * huge `x` is as correctly rounded as a small one.
 * A NaN or an infinity gives a NaN, ±0 gives ±0 from lc_sinf and 1 from
 * lc_cosf, and the bits are the same on x86_64 and aarch64. No errno is
 * set and no FP flag is read, and the default FP environment is assumed:
 * rounding to nearest, subnormals kept. A NaN in gives a quiet NaN out, of
 * no particular sign or payload.
 *
 * They are functions of liblightc.a, not inline, as lc_expf is: no flag
 * of the caller's changes their results, and a call on constants is not
 * folded. liblightc.a also defines sinf, cosf and sincosf, the same
 * functions under the standard names, which GCC and clang call for
 * __builtin_sinf and the like, and for a sine and a cosine of the same
 * argument, which both may join into one call of sincosf; no lightc header
 * declares them.
 */

/* The sine of `x`, correctly rounded. It is `x` itself, -0 for -0, for
 * every `x` of magnitude up to 0x1.d12edp-12, about 0.000444. */
[[gnu::const]]
float lc_sinf(float x);

/* The cosine of `x`, correctly rounded. It is 1 for every `x` of
 * magnitude up to 2^-12, ±0 among them. */
[[gnu::const]]
float lc_cosf(float x);

/* The sine and the cosine of `x`, stored in *sine and *cosine. They are
 * the bits of lc_sinf(x) and lc_cosf(x), for every `x`, from one reduction
 * of `x`. This is sincosf's signature, so that the function is the one GCC
 * and clang call for a sine and a cosine of the same argument. */
void lc_sincosf(float x, float *sine, float *cosine);

/* --- Hyperbolic tangent, error function, powers, ln(1 + x) and e^x - 1 --- */

/*
 * lc_tanhf, lc_erff, lc_powf, lc_log1pf and lc_expm1f are <math.h>'s
 * tanhf, erff, powf, log1pf and expm1f. lc_tanhf, lc_erff, lc_log1pf and
 * lc_expm1f are correctly rounded for every float, as lc_expf is; lc_powf
 * is within half an ulp and 2^-27 of one of the exact value, so within
 * 1 ulp, where lightc promises 2 ulp for each. lc_powf is correctly
 * rounded on each of the 2^32 random pairs that tools/math-sweep.c draws
 * from its hard regions, and for each pair whose exact power is halfway
 * between two floats, such as 257^3 and 66049^1.5, which round to even,
 * but that is not known for every pair of floats. The special values are C23 Annex F's, and the bits are the same
 * on x86_64 and aarch64. No errno is set and no FP flag is read, and the
 * default FP environment is assumed: rounding to nearest, subnormals kept.
 * A NaN in gives a quiet NaN out, of no particular sign or payload.
 *
 * As lc_expf is, each is a function of liblightc.a, not inline, so no
 * compiler flag changes its results, and a call on constants is not
 * folded. liblightc.a also defines tanhf, erff, powf, log1pf and expm1f,
 * the same functions under the standard names, which GCC and clang call
 * for __builtin_tanhf and the like, and which no lightc header declares.
 */

/* The hyperbolic tangent of `x`, correctly rounded. It is odd, `x` itself
 * for |x| below 2^-12, ±1 from about 9.011 on in magnitude, and ±1 for
 * ±infinity. */
[[gnu::const]]
float lc_tanhf(float x);

/* The error function of `x`, 2/sqrt(pi) times the integral of e^(-t^2)
 * from 0 to `x`, correctly rounded. It is odd, ±0 for ±0, ±1 from about
 * 3.9192 on in magnitude, and ±1 for ±infinity. */
[[gnu::const]]
float lc_erff(float x);

/*
 * `x` to the power `y`, within 1 ulp, with C23 Annex F's special values.
 * It is 1 for `y` = ±0 and for `x` = 1, whatever the other, a quiet NaN
 * too, but a quiet NaN for a signalling one, as IEEE 754 has it; and 1
 * for `x` = -1 and `y` = ±infinity. For `y` = -infinity it is +infinity
 * when |x| is below 1 and +0 when above, and the reverse for +infinity.
 * For `x` = ±0 and `y` below 0 it is -infinity when `x` is -0 and `y` an
 * odd integer, and +infinity otherwise; for `y` above 0, -0 and +0 the
 * same way. For `x` = ±infinity and `y` below 0 it is -0 when `x` is
 * -infinity and `y` an odd integer, and +0 otherwise; for `y` above 0,
 * -infinity and +infinity the same way. For `x` below 0 and `y` finite,
 * it is a NaN when `y` is not an integer, and has the sign of `x` when `y`
 * is an odd one. Results beyond the largest float are infinite, and those
 * below half the smallest subnormal are 0, each with that sign.
 */
[[gnu::const]]
float lc_powf(float x, float y);

/* The natural logarithm of 1 + `x`, correctly rounded, also where 1 + `x`
 * is not a float. It is -infinity for -1, a NaN below -1, -infinity
 * included, `x` itself for |x| below 2^-25, and +infinity for +infinity. */
[[gnu::const]]
float lc_log1pf(float x);

/* e to the power `x`, less 1, correctly rounded, also where that is near
 * 0. It is `x` itself for |x| below 2^-25, -1 from about -17.33 down and
 * for -infinity, and +infinity from about 88.72 and for +infinity. */
[[gnu::const]]
float lc_expm1f(float x);

#endif /* LIGHTC_MATH_H */
