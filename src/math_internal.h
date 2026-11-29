/*
 * math_internal.h — what the math sources share, and no program may use:
 * the rounding of a sum of two doubles to a float, and the tables and
 * reductions of e^x and ln x, which src/math_exp.c built for expf and
 * logf and src/math_hyp.c builds on.
 *
 * The functions are static inline, and the constants are enumerators or
 * static const doubles: ci/abilint.sh would have tests/abi_check.c list a
 * macro. The three tables are defined once, in src/math_exp.c, and
 * declared here with hidden visibility: liblightc.a defines them as
 * read-only data, lc_math_exp_table, lc_math_log_inverse and
 * lc_math_log_table, which no lightc header declares, so that a program
 * that calls functions of both sources holds one copy of each.
 *
 * Every function here uses only double addition, subtraction,
 * multiplication and conversion, and integer operations on the bits, each
 * written out in the order it is done, and every source builds with
 * -ffp-contract=off: no multiply and add fuses on one arch and not the
 * other, so x86_64 and aarch64 give the same bits.
 */

#ifndef LIGHTC_SRC_MATH_INTERNAL_H
#define LIGHTC_SRC_MATH_INTERNAL_H

#include <lightc/math.h>

/* The NaN with the bits `bits`, quiet. */
static inline float quiet_float(uint32_t bits) {
    return lc_float_from_bits(bits | 0x00400000u);
}

/*
 * hi + lo rounded to odd: the exact sum when it is a double, and otherwise
 * the one of the two doubles around it whose last bit is 1. `lo` is not
 * larger than `hi` in magnitude, or `hi` is 0, so s and the error of s
 * (Dekker's Fast2Sum) are exact. A double rounded to odd, with its 53 bits
 * to a float's 24 or fewer, rounds to a float as the exact sum would,
 * normal or subnormal (S. Boldo and G. Melquiond, "Emulation of FMA and
 * correctly rounded sums: proved algorithms using rounding to odd", IEEE
 * Transactions on Computers 57(4), 2008): rounding hi + lo to a double
 * and then to a float would round twice, which is wrong when the double is
 * a float's halfway point.
 */
static inline double sum_to_odd(double hi, double lo) {
    double s = hi + lo;
    double error = (hi - s) + lo;
    uint64_t bits = lc_double_to_bits(s);
    /* The step to the neighbour toward hi + lo: up in magnitude when the
     * error has the sign of s. s is not 0 when the error is not. */
    uint64_t toward = (error > 0.0) == (s > 0.0) ? 1 : UINT64_MAX;
    uint64_t step = (uint64_t)(error != 0.0) & ~bits & 1;
    bits += toward & (0 - step);
    return lc_double_from_bits(bits);
}

/*
 * hi + lo, as sum_to_odd takes them, rounded once to a float, when the
 * sum is not below 2^-126, the smallest normal float, in magnitude. Its
 * nearest double, s, rounds to the float that the exact sum does unless s
 * is a halfway point between two floats: rounding to the nearest double
 * never crosses such a point, which is a double, but it can land on one.
 * Such an s has 0x10000000 in its 29 bits below a float's last bit, which
 * a branch that is almost never taken tests, and only then is the sum
 * rounded to odd, which keeps the side of the point that it is on. That
 * keeps sum_to_odd's ten operations off the common path.
 */
static inline float round_sum(double hi, double lo) {
    double s = hi + lo;
    if (__builtin_expect((lc_double_to_bits(s) & 0x1fffffffu) == 0x10000000u, 0))
        return (float)sum_to_odd(hi, lo);
    return (float)s;
}

/* --- e^x and 2^x --- */

/*
 * Both reduce x to k/64 + r/ln2, an integer k and |r| at most ln2/128,
 * so that the result is 2^(k >> 6) * 2^((k & 63)/64) * e^r. The table
 * holds 2^(j/64) for each j in two parts, hi rounded to double and lo the
 * rest rounded, so that hi + lo is within 2^-106 of it. e^r - 1 is
 * r + r^2 (1/2! + r/3! + ... + r^4/6!), the Taylor series through r^6,
 * whose truncation error is below 2^-65 for |r| <= ln2/128, and which
 * this evaluates in Estrin's order.
 */

enum { EXP_N = 64 };

typedef struct {
    double hi, lo;
} exp_entry;

/* 2^(j/64), for j from 0 to 63: src/math_exp.c. */
[[gnu::visibility("hidden")]] extern const exp_entry lc_math_exp_table[EXP_N];

/* 1.5 * 2^52: a double below 2^51 in magnitude, added to it, is rounded
 * to an integer, ties to even, and that integer is the low bits of the
 * sum. */
static const double ROUND_SHIFT = 0x1.8p52;

/*
 * 2^(k/64) * e^r, rounded once to a float: k from -9664 to 9664, |r| at
 * most ln2/128 and a little more. The table entry is scaled by 2^(k >> 6)
 * first, which is exact, as every value here is a normal double, from
 * 2^-212 up to 2^151, and which keeps the scaling off the path from r to
 * the result. The error is that of r, about 2^-53 of r, and the three
 * roundings of q, hi * q and lo, each about 2^-53 of q, which is below
 * 2^-7: about 2^-58 of the result. From k = -126 * 64 down the result may
 * be subnormal, where round_sum's test of the bits does not hold, and
 * the sum is rounded to odd, which holds there too; the float conversion
 * then gives 0 or a subnormal where the exact value would.
 */
static inline float exp_finish(double r, int32_t k) {
    double r2 = r * r;
    double p = (0x1p-1 + r * 0x1.5555555555555p-3)
             + r2 * ((0x1.5555555555555p-5 + r * 0x1.1111111111111p-7) + r2 * 0x1.6c16c16c16c17p-10);
    double q = r + r2 * p;
    const exp_entry *t = &lc_math_exp_table[(uint32_t)k & (EXP_N - 1)];
    /* 2^(k >> 6), from 2^-151 to 2^150; k >> 6 rounds down. */
    double scale = lc_double_from_bits((uint64_t)((k >> 6) + 1023) << 52);
    double hi = t->hi * scale;
    double lo = hi * q + t->lo * scale;
    if (k > -126 * EXP_N) return round_sum(hi, lo);
    return (float)sum_to_odd(hi, lo);
}

/* e^x's reduction, as src/math_exp.c's lc_expf makes it: k is x * 64/ln2
 * rounded, and r = x - k ln2/64, with ln2/64 in Cody and Waite's two
 * parts. EXP_LN2_HI has 38 bits, so that k times it is exact for
 * |k| < 2^15. */
static const double EXP_INVERSE = 0x1.71547652b82fep+6;      /* 64/ln2 */
static const double EXP_LN2_HI  = 0x1.62e42fefa0000p-7;      /* ln2/64, 38 bits */
static const double EXP_LN2_LO  = 0x1.cf79abc9e3b3ap-46;     /* ln2/64 - EXP_LN2_HI */

/* --- ln x --- */

/*
 * x = 2^e * m, with m from LOG_LOW, about sqrt(1/2), up to twice that, so
 * that e ln2 and ln m never cancel: m is the bits of x less e in the
 * exponent field, and e and the index i of m's interval come from the bits
 * of x less those of LOG_LOW. Each of the 64 intervals holds 2^17
 * consecutive floats, 2^-7 wide below 1 and 2^-6 above, and the one
 * around 1, i = 37, runs from 1 - 2^-8 to 1 + 2^-7. log_inverse[i] is a
 * float near 1 over the interval's middle, and exactly 1 for i = 37, so
 * that r = m * log_inverse[i] - 1 is exact, as a product of two floats is
 * and as the product is within a factor 2 of 1, and at most 2^-7 in
 * magnitude. Then
 *
 *   ln x = e ln2 + ln(1/log_inverse[i]) + ln(1 + r),
 *
 * with ln(1/log_inverse[i]) in log_table, and its log2 in log2_table, each
 * in two parts: hi a multiple of 2^-44, as LOG_LN2_HI is, so that e times
 * that plus hi is exact, and lo the rest, rounded. ln(1 + r) is r plus
 * the tail r^2 (-1/2 + r/3 - ... - r^6/8), the Taylor series through r^8,
 * whose truncation error is below 2^-66 for |r| <= 2^-7. Near 1, where
 * e = 0 and i = 37, the result is r plus the tail, each exact or rounded
 * within 2^-53 of the tail, so the error stays relative to it.
 */

enum {
    LOG_N   = 64,
    LOG_LOW = 0x3f350000,       /* 0.70703125 */
};

typedef struct {
    double hi, lo;
} log_entry;

/* log_inverse[i] and ln(1/log_inverse[i]), for i from 0 to 63:
 * src/math_exp.c. */
[[gnu::visibility("hidden")]] extern const float lc_math_log_inverse[LOG_N];
[[gnu::visibility("hidden")]] extern const log_entry lc_math_log_table[LOG_N];

/* ln(1 + r) - r, the tail of the series through r^8, for |r| <= 2^-7. */
static inline double log_tail(double r) {
    double r2 = r * r;
    return r2 * (((-0x1p-1 + r * 0x1.5555555555555p-2) + r2 * (-0x1p-2 + r * 0x1.999999999999ap-3))
                 + (r2 * r2) * ((-0x1.5555555555555p-3 + r * 0x1.2492492492492p-3) + r2 * -0x1p-3));
}

/* The reduction of a positive normal float, of bits `bits`: its power of
 * 2, the index of its interval, r and the tail of ln(1 + r). */
typedef struct {
    int32_t  e;
    uint32_t i;
    double   r, tail;
} log_reduced;

static inline log_reduced log_reduce(uint32_t bits, int32_t e) {
    uint32_t from_low = bits - LOG_LOW;
    e += (int32_t)from_low >> 23;                       /* rounds down */
    uint32_t i = (from_low >> 17) & (LOG_N - 1);
    float m = lc_float_from_bits(LOG_LOW + (from_low & 0x007fffffu));
    double r = (double)m * (double)lc_math_log_inverse[i] - 1.0;
    return (log_reduced){ e, i, r, log_tail(r) };
}

/*
 * The bits of a positive normal float that is x times 2^23, x being a
 * positive subnormal: its top 1 is moved to bit 23 and the exponent field
 * set to match, in integers, so that a flushing FP mode would not turn x
 * into 0.
 */
static inline uint32_t normalize_subnormal(uint32_t bits) {
    int shift = __builtin_clz(bits) - 8;
    return (bits << shift) + ((uint32_t)(23 - shift) << 23);
}

static const double LOG_LN2_HI = 0x1.62e42fefa3ap-1;        /* ln2, a multiple of 2^-44 */
static const double LOG_LN2_LO = -0x1.0ca86c3898dp-49;      /* ln2 - LOG_LN2_HI */

#endif /* LIGHTC_SRC_MATH_INTERNAL_H */
