/*
 * math_hyp.c — tanhf, erff, powf, log1pf and expm1f, under their lc_ names
 * and their standard ones.
 *
 * Each function is defined once, under its lc_ name, which
 * <lightc/math.h> declares, and its standard name is an alias of it,
 * which no lightc header declares (decision N-a): GCC and clang call
 * tanhf for __builtin_tanhf, as no target has an instruction for it. As
 * src/math_exp.c's are, the lc_ names are functions, not inline over the
 * builtins, so that no compiler folds a call on constants by its own
 * rules.
 *
 * tanhf, erff, log1pf and expm1f are correctly rounded: the float nearest
 * the exact value, ties to even, which tools/math-sweep.c's -r checks over
 * every float. Each is computed in double as an unevaluated sum hi + lo,
 * within about 2^-58 of the exact value relative to it, and rounded once
 * to a float by src/math_internal.h's round_sum, or sum_to_odd for a
 * subnormal result. powf is computed as e^(y ln x) the same way, and its
 * error is below 2^-51 of the result, so it is within half an ulp and
 * 2^-27 of one, and is not known to be correctly rounded for every pair:
 * tools/math-sweep.c checks it on random pairs. The functions use only
 * double addition, subtraction, multiplication, one division in tanhf,
 * and conversion, and integer operations on the bits, each written out in
 * the order it is done, and every source builds with -ffp-contract=off,
 * so that no multiply and add fuses on one arch and not the other: x86_64
 * and aarch64 give the same bits. They read no FP flag and set no errno,
 * and assume the default FP environment, rounding to nearest without
 * flushing subnormals.
 *
 * The methods build on src/math_exp.c's, P. T. P. Tang's table-driven exp
 * and log (ACM TOMS 15(2), 1989, and 16(4), 1990), whose tables and
 * reductions src/math_internal.h shares. Products are made exact by
 * cutting one factor to few enough bits that the product fits a double,
 * after Dekker ("A floating-point technique for extending the available
 * precision", Numerische Mathematik 18, 1971), and sums by his Fast2Sum
 * and Knuth's TwoSum. erff's polynomials interpolate erf at the Chebyshev
 * nodes of each interval; they were computed with MPFR at 256 bits and
 * rounded once each, and their error was measured against MPFR on a grid
 * of each interval: below 2^-60 of erf. The other polynomials are
 * truncated Taylor series, whose coefficients are 1/k! and (-1)^(k+1)/k,
 * rounded to double.
 */

#include <lightc/math.h>

#include "math_internal.h"

/* --- Exact operations --- */

typedef struct {
    double hi, lo;
} double_pair;

/* `x` with the low bits of its significand cleared, so that it keeps its
 * top 26, 27 or 29 bits: a product of two that keep 53 bits between them
 * is exact. */
#define TOP_26 0xfffffffff8000000u
#define TOP_27 0xfffffffffc000000u
#define TOP_29 0xffffffffff000000u

static inline double cut(double x, uint64_t mask) {
    return lc_double_from_bits(lc_double_to_bits(x) & mask);
}

/* --- e^x - 1 --- */

/*
 * e^x - 1 as hi + lo, with |lo| below 2^-7 |hi|, within about
 * 2^-61 of the exact value relative to it, for a double x from -18 to 89
 * that is not within 2^-25 of 0. As in expf, x = k ln2/64 + r with |r| at
 * most ln2/128, and e^x = 2^(k/64) (1 + q), q = e^r - 1. Here r is kept
 * as r + r_error, which the Cody and Waite reduction gives to within
 * 2^-85, and q to r^7, one term more than expf's, as its error counts
 * against e^x - 1, which is near r where k is small, not near 1:
 *
 *   e^x - 1 = (h - 1) + h r1 + (h (q - r1) + l (1 + q)),
 *
 * with the table entry 2^((k & 63)/64), scaled by 2^(k >> 6), in two
 * parts, h of 26 bits and l the rest, and r1 r's top 27 bits, so that
 * h r1 is exact. h - 1 is exact but for k from 53 * 64 up, where d_error
 * holds what it lost, and its sum with h r1 splits exactly into s and
 * s_error, as |h - 1| is at least |h r1| or 0. What remains is below
 * 2^-15 of h, and its roundings below 2^-68 of h, which is below 2^-60 of
 * e^x - 1 for k = ±1, where e^x - 1 is smallest against h.
 */
static inline double_pair expm1_core(double x) {
    double kd = x * EXP_INVERSE + ROUND_SHIFT;
    int32_t k = (int32_t)(uint32_t)lc_double_to_bits(kd);
    kd -= ROUND_SHIFT;
    double r_head = x - kd * EXP_LN2_HI;                /* exact */
    double r_tail = kd * EXP_LN2_LO;
    double r = r_head - r_tail;
    double r_error = (r_head - r) - r_tail;
    double r1 = cut(r, TOP_27);
    double r2 = r * r;
    double p = ((0x1p-1 + r * 0x1.5555555555555p-3) + r2 * (0x1.5555555555555p-5 + r * 0x1.1111111111111p-7))
             + (r2 * r2) * (0x1.6c16c16c16c17p-10 + r * 0x1.a01a01a01a01ap-13);
    double q_rest = ((r - r1) + r_error) + r2 * p;      /* q - r1 */
    const exp_entry *t = &lc_math_exp_table[(uint32_t)k & (EXP_N - 1)];
    double scale = lc_double_from_bits((uint64_t)((k >> 6) + 1023) << 52);
    double t_head = cut(t->hi, TOP_26);
    double h = t_head * scale;
    double l = ((t->hi - t_head) + t->lo) * scale;
    double d = h - 1.0;
    double d_error = (h - d) - 1.0;
    double hr = h * r1;                                 /* exact */
    double s = d + hr;
    double s_error = (d - s) + hr;
    double lo = (s_error + d_error) + (h * q_rest + (l + l * (r1 + q_rest)));
    return (double_pair){ s, lo };
}

/*
 * e^x - 1: -1 from -18 down, where it is above -1 by less than 2^-25, half
 * the step below 1; +infinity from 89, as expf; and x itself for |x| below
 * 2^-25, where x^2/2 is below half an ulp of x, which keeps the sign of a
 * zero.
 */
float lc_expm1f(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x41900000u) {                     /* 18 or more, or a NaN */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        if (bits >= 0x80000000u) return -1.0f;          /* -18 and below, -infinity too */
        if (bits >= 0x42b20000u) return LC_INFINITY;    /* 89 and above */
    } else if (magnitude < 0x33000000u) {               /* below 2^-25 */
        return x;
    }
    double_pair e = expm1_core(x);
    return round_sum(e.hi, e.lo);
}

/*
 * tanh x = E / (E + 2), E = e^(2|x|) - 1, with the sign of x: ±1 from 10
 * on, where tanh is within 2^-27 of 1 (it rounds to 1 from 9.0109), and x
 * itself below 2^-12, where x^3/3 is below half an ulp of x. E and E + 2
 * are pairs; the quotient's first part, q1, is E's high part times
 * 1/(E + 2), cut to 26 bits, so that q1 times (E + 2)'s top 27 bits is
 * exact and the remainder E - q1 (E + 2) is, but for terms below 2^-77 of
 * E. The remainder over E + 2 is the second part. Their sum is within
 * 2^-60 of tanh x relative to it, as E's error relative to E bounds the
 * quotient's.
 */
float lc_tanhf(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x41200000u) {                     /* 10 or more, or a NaN */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        return lc_float_from_bits((bits & 0x80000000u) | 0x3f800000u);
    }
    if (magnitude < 0x39800000u) return x;              /* below 2^-12 */
    double a = (double)lc_float_from_bits(magnitude);
    double_pair e = expm1_core(a + a);
    double eh = e.hi + e.lo;
    double el = (e.hi - eh) + e.lo;
    double dh = eh + 2.0;                               /* E + 2 = dh + dl, by TwoSum */
    double dv = dh - eh;
    double dl = ((eh - (dh - dv)) + (2.0 - dv)) + el;
    double inverse = 1.0 / dh;
    double q1 = cut(eh * inverse, TOP_26);
    double d_head = cut(dh, TOP_27);
    double remainder = (eh - q1 * d_head) + (el - q1 * ((dh - d_head) + dl));
    float t = round_sum(q1, remainder * inverse);
    return lc_float_from_bits(lc_float_to_bits(t) | (bits & 0x80000000u));
}

/* --- ln(1 + x) --- */

/*
 * ln(1 + x), by logf's reduction of 1 + x, which is not a float: its
 * interval i and power of 2 e come from the float nearest 1 + x, and r is
 * computed from x itself. With c = 2^-e log_inverse[i],
 *
 *   r = c (1 + x) - 1 = (c - 1) + c x,
 *
 * c x is exact, as a product of two floats, and so is c - 1 but for e from
 * 30 up, where r_error holds what it lost; and their sum is exact, as it
 * is below 2^-6 and its bits run no lower than c - 1's and c x's. Then
 * ln(1 + x) = e ln2 + ln(1/log_inverse[i]) + ln(1 + r), as in logf. -inf
 * for -1, a NaN below it, +infinity for +infinity, and x itself for |x|
 * below 2^-25, where x^2/2 is below half an ulp of x.
 */
float lc_log1pf(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude < 0x33000000u) return x;              /* below 2^-25, ±0 too */
    if (bits >= 0x7f800000u) {                          /* +infinity, a NaN, or below -2^-25 */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        if (bits == 0x7f800000u) return x;
        if (bits >= 0xbf800000u) return bits == 0xbf800000u ? -LC_INFINITY : LC_NAN;
    }
    float u = 1.0f + x;                                 /* rounded: it picks the interval */
    uint32_t from_low = lc_float_to_bits(u) - LOG_LOW;
    int32_t e = (int32_t)from_low >> 23;                /* -24 to 128 */
    uint32_t i = (from_low >> 17) & (LOG_N - 1);
    double c = (double)lc_math_log_inverse[i] * lc_double_from_bits((uint64_t)(1023 - e) << 52);
    double c1 = c - 1.0;
    double r_error = (-1.0 - c1) + c;
    double r = c1 + c * (double)x;
    double ed = e;
    double hi = ed * LOG_LN2_HI + lc_math_log_table[i].hi;
    double s = hi + r;
    double error = (hi - s) + r;
    double lo = error + (((ed * LOG_LN2_LO + lc_math_log_table[i].lo) + r_error) + log_tail(r));
    return round_sum(s, lo);
}

/* --- erf x --- */

/*
 * erf x, odd, is ±1 from 3.9375 on, as it rounds to 1 from 3.9192. Below
 * 1/8 it is x (c + z Q(z)), z = x^2, with c = 2/sqrt(pi) in two parts, the
 * first of 24 bits so that its product with x is exact, and Q, of degree
 * 5, through the Chebyshev nodes of [0, 1/64]. From 1/8 to 4 the interval
 * [j/8, (j+1)/8) has a polynomial of degree 10 in t = x - (2j+1)/16, exact
 * as x has at most 22 bits below 2^-5 there: its constant term in two
 * parts, and its term in t too, the first of 30 bits so that its product
 * with t is exact, and their sum split exactly, as the constant term, at
 * least 0.2, is the larger. The rest is below 2^-9.
 */
typedef struct {
    double c0_hi, c0_lo, c1_hi, c1_lo;
    double c[9];            /* the terms in t^2 to t^10 */
} erf_interval;

#define ERF_C_HI 0x1.20dd76p+0              /* 2/sqrt(pi), 24 bits */
#define ERF_C_LO -0x1.f7ac925dca38bp-25     /* 2/sqrt(pi) - ERF_C_HI */

static const double erf_small[6] = {
    -0x1.812746b0379e7p-2, 0x1.ce2f21a042bbfp-4, -0x1.b82ce3126f28bp-6,
    0x1.565bcca1619cbp-8, -0x1.c02c0f3c2a6bfp-11, 0x1.f6b6576730363p-14,
};
static const erf_interval erf_table[31] = {
    { 0x1.ac45e37fe2526p-3, 0x1.48d48536c61e3p-57, 0x1.16e2d708p+0, 0x1.3cd8c5fbae96bp-32, /* [1/8, 2/8): 2^-60.4 */
      { -0x1.a254428ddb453p-3, -0x1.59b3da8e1df88p-2, 0x1.988648fe87e9p-4, 0x1.8034272e59eedp-4, -0x1.09e7bce2dfcd3p-5,
        -0x1.516b07a3098e9p-6, 0x1.038d289a70094p-7, 0x1.e0d7c3c00bad6p-9, -0x1.948ddc8732161p-10 } },
    { 0x1.5da9f415ff23fp-2, -0x1.a72e51e19194bp-59, 0x1.05fd3ec8p+0, 0x1.f614bc12d7e24p-31, /* [2/8, 3/8): 2^-61.6 */
      { -0x1.477c8e7ee733dp-2, -0x1.1917b60acab0dp-2, 0x1.322a728d4eae3p-3, 0x1.04c50a9c44435p-4, -0x1.7ce764ebcf422p-5,
        -0x1.68aabb527c5b8p-7, 0x1.62aa6d6b488c7p-7, 0x1.6baecf2b3a622p-10, -0x1.07252a68ac1d8p-9 } },
    { 0x1.db081ce6e2a48p-2, -0x1.7ff0a3296d9ccp-56, 0x1.dd167c5p-1, -0x1.8316ad3b748a7p-32, /* [3/8, 4/8): 2^-64.1 */
      { -0x1.a173acc35a985p-2, -0x1.889a80f4adbap-3, 0x1.6c2eea0d1796ap-3, 0x1.b064543f503e9p-6, -0x1.a3fd9fc92e5eep-5,
        0x1.0604235bd122bp-13, 0x1.678b3a8036f92p-7, -0x1.1d18f8788eb11p-10, -0x1.e599fac9e2db4p-10 } },
    { 0x1.25b8a88b6dd7fp-1, 0x1.9534a3b5bd215p-55, 0x1.a5074e2p-1, 0x1.576204d3c303cp-33, /* [4/8, 5/8): 2^-62.3 */
      { -0x1.d9a837e5824e4p-2, -0x1.9c41d1d5fb702p-4, 0x1.75bebc1b18c41p-3, -0x1.6410ad7ae7ccap-7, -0x1.7df88909dfd95p-5,
        0x1.4a5449e4fe71p-7, 0x1.18f363c278c13p-7, -0x1.8c87e763689b2p-9, -0x1.35d171de0d7eep-10 } },
    { 0x1.569243d2b3a9bp-1, 0x1.8eef7012e8df5p-56, 0x1.681ff248p-1, 0x1.a55820033c45p-32, /* [5/8, 6/8): 2^-62.1 */
      { -0x1.ef2bed2786b25p-2, -0x1.a4254557dbe87p-7, 0x1.532415c2679a6p-3, -0x1.558b4c4ef9fabp-5, -0x1.1b7ad5b7d69dfp-5,
        0x1.1201b531ca391p-6, 0x1.2995ea6c59e99p-8, -0x1.021a8d8daf693p-8, -0x1.1602983e537dep-12 } },
    { 0x1.7fb9bfaed8078p-1, 0x1.66cf14bcad032p-56, 0x1.2a8dceep-1, -0x1.c98c522a81ap-33, /* [6/8, 7/8): 2^-62.5 */
      { -0x1.e5267029187cp-2, 0x1.fe0796bb9c1a1p-5, 0x1.0fa23021ad1cap-3, -0x1.fa21ebc54f4ccp-5, -0x1.31546d5f70a77p-6,
        0x1.37e52f0fe6e92p-6, 0x1.097cfb629de5bp-13, -0x1.e76e2c8f44252p-9, 0x1.309d3ac108fe6p-11 } },
    { 0x1.a1551a16aaeafp-1, 0x1.a558a46df5f67p-57, 0x1.dfca26f8p-2, -0x1.2203c187a4c5p-33, /* [7/8, 8/8): 2^-63.0 */
      { -0x1.c1cd84866038fp-2, 0x1.e4c9975da0629p-4, 0x1.747e31bf47dd9p-4, -0x1.1d1f000f70b98p-4, -0x1.476541964b678p-9,
        0x1.1a8171945a19fp-6, -0x1.cb8a83256cd81p-9, -0x1.5761039e109f5p-9, 0x1.23b4aa2e26cd9p-10 } },
    { 0x1.bbef0fbde6221p-1, -0x1.322c1148e0d48p-55, 0x1.75a91a8p-2, -0x1.65a25d73ed392p-35, /* [8/8, 9/8): 2^-65.3 */
      { -0x1.8d03ac274201cp-2, 0x1.3954778d6a145p-3, 0x1.88e0f7b1844c2p-5, -0x1.0f7c15f7a61b5p-4, 0x1.5e22cf9ab14c3p-7,
        0x1.9ad2916ca4784p-7, -0x1.704ea5efec935p-8, -0x1.235ecc6169109p-10, 0x1.434aadd05cf1cp-10 } },
    { 0x1.d0580b2cfd249p-1, 0x1.4fca6318dfee9p-55, 0x1.1a0dc518p-2, 0x1.4c9a65d5579eap-33, /* [9/8, 10/8): 2^-63.9 */
      { -0x1.4ef05a0f95eebp-2, 0x1.5648b5dc475f7p-3, 0x1.40fbaba445b61p-7, -0x1.c0db89d345093p-5, 0x1.388c3ebe6615dp-6,
        0x1.aecba47778c84p-8, -0x1.8bca4176f54e9p-8, 0x1.47dbb5b65534ap-12, 0x1.05875b2aaa6ddp-10 } },
    { 0x1.df85ea8db188ep-1, -0x1.f71e8254d11a9p-55, 0x1.9cb5bd58p-3, -0x1.b27779c54e02fp-34, /* [10/8, 11/8): 2^-64.3 */
      { -0x1.0ed7443f85c33p-2, 0x1.5066cda84be19p-3, -0x1.419fa10b6ecf8p-6, -0x1.3f417620c48eap-5, 0x1.6d1d724b7c3b9p-6,
        0x1.e379e8edcef35p-11, -0x1.4cc915051bedfp-8, 0x1.54451d77e994ep-10, 0x1.2616d3d25712p-11 } },
    { 0x1.ea7730ed0bbb9p-1, 0x1.2c5bd7ce1388bp-55, 0x1.24a7b85p-3, -0x1.63b4758840e75p-34, /* [11/8, 12/8): 2^-65.5 */
      { -0x1.a4b118ef01593p-3, 0x1.319c7a75f93aep-3, -0x1.3db5bed47fc97p-5, -0x1.7019bdacc98cap-6, 0x1.59d3aa415088ap-6,
        -0x1.b3247c882f354p-9, -0x1.b477621aaa6a7p-9, 0x1.bf3707cc5760cp-10, 0x1.a878148c4ea96p-14 } },
    { 0x1.f21c9f12f0677p-1, -0x1.7efe429672266p-58, 0x1.92470a6p-4, 0x1.b69654f166f78p-36, /* [12/8, 13/8): 2^-64.5 */
      { -0x1.3a47801c56a57p-3, 0x1.0453f90d3be8ep-3, -0x1.8a7c6a23923fp-5, -0x1.075c0887c2846p-7, 0x1.16f9c9c2dffd3p-6,
        -0x1.74c2da069f8cap-8, -0x1.760c91138c4b8p-10, 0x1.a3435eddf455cp-10, -0x1.01c80df224185p-12 } },
    { 0x1.f74a6d9a38383p-1, 0x1.c33a329423946p-55, 0x1.0bf97e98p-4, -0x1.06ace2e225153p-35, /* [13/8, 14/8): 2^-66.1 */
      { -0x1.c435059d09788p-4, 0x1.a3687c1eaf28dp-4, -0x1.9647a30b16a6cp-5, 0x1.69810614350ccp-9, 0x1.7e8755dd7852fp-7,
        -0x1.9be726d2156e2p-8, 0x1.3a93daf661d7ap-13, 0x1.3172ceb201747p-10, -0x1.b7a43e8bf4f38p-12 } },
    { 0x1.fab0dd89d1309p-1, -0x1.ae61bd9db1babp-55, 0x1.5a08e858p-5, 0x1.793f043d921b3p-36, /* [14/8, 15/8): 2^-65.2 */
      { -0x1.399812926bc23p-4, 0x1.4140efb719c2p-4, -0x1.7535a61a41abbp-5, 0x1.374c88c97b7b5p-7, 0x1.a40709e43e188p-8,
        -0x1.6dc07fc4131aap-8, 0x1.2ee6abd0d0a9fp-10, 0x1.452b62961c72ap-11, -0x1.c262433b33937p-12 } },
    { 0x1.fcdacca0bfb73p-1, -0x1.2c33d88729e43p-55, 0x1.b116099p-6, 0x1.ff73708ddf3c7p-38, /* [15/8, 16/8): 2^-67.1 */
      { -0x1.a38d59456f77dp-5, 0x1.d5bd91b6afe7bp-5, -0x1.3b35dcbc801d4p-5, 0x1.9d76b0a40bd38p-7, 0x1.14c887ab56ae2p-9,
        -0x1.117f53cf7423dp-8, 0x1.9b476da1a49fbp-10, 0x1.1f423ea764095p-13, -0x1.5b7cbcd1fc3p-12 } },
    { 0x1.fe307f2b503dp-1, -0x1.8a555000387f8p-57, 0x1.06ae13bp-6, 0x1.a64a9d0216393p-39, /* [16/8, 17/8): 2^-66.1 */
      { -0x1.0ee3844e59be7p-5, 0x1.48b127f8ed5bfp-5, -0x1.f155b4e7d8bdep-6, 0x1.aa2c0757e4c35p-7, -0x1.bbf7e27d668abp-11,
        -0x1.5478fca49e464p-9, 0x1.8eae0d7179a64p-10, -0x1.904240197698bp-13, -0x1.9117a598e3d76p-13 } },
    { 0x1.fefcce6813974p-1, -0x1.b27cf5025d1c8p-58, 0x1.34d7dbc8p-7, -0x1.250347999646dp-40, /* [17/8, 18/8): 2^-67.1 */
      { -0x1.51cc18621fc23p-6, 0x1.b925a99886722p-6, -0x1.71e7d408c8b4bp-6, 0x1.7ea58083dd6dp-7, -0x1.46eb9d236fdbap-9,
        -0x1.40336e1333bb1p-10, 0x1.3b37e45880f22p-10, -0x1.6af67ce454ebcp-12, -0x1.04be8e6801182p-14 } },
    { 0x1.ff733814af88cp-1, 0x1.0a87238cea4f9p-56, 0x1.5ff2751p-8, -0x1.87dfcd53a354p-44, /* [18/8, 19/8): 2^-67.5 */
      { -0x1.96f0575a63ae5p-7, 0x1.1c5a643f040afp-6, -0x1.04f5caaf21829p-6, 0x1.382a146ce02b5p-7, -0x1.95cab93e380fcp-9,
        -0x1.d2fea5e004917p-13, 0x1.9f511c35cd4c6p-11, -0x1.7ce9094aee506p-12, 0x1.c7f838b2375c5p-16 } },
    { 0x1.ffb5bdf67fe6fp-1, 0x1.4e830346f6e7fp-62, 0x1.84ba3008p-9, -0x1.ad797e79dab55p-40, /* [19/8, 20/8): 2^-68.4 */
      { -0x1.d9c2ea85a927dp-8, 0x1.60898536e0e5cp-7, -0x1.5eb1c899f097p-7, 0x1.d854f73fceba9p-8, -0x1.897719ac9e993p-9,
        0x1.88cd974f77d5fp-12, 0x1.b325d44600e32p-12, -0x1.37e3e746c855ap-12, 0x1.2a53233482ba9p-14 } },
    { 0x1.ffd9f78c7524ap-1, 0x1.04ed6ff98e45dp-55, 0x1.a024366p-10, -0x1.11c85bca085a6p-43, /* [20/8, 21/8): 2^-69.0 */
      { -0x1.0a9732d5284ddp-8, 0x1.a4bf47a43050ep-8, -0x1.c23802d8a5967p-8, 0x1.4f4007061896cp-8, -0x1.4c9a2c9f6b903p-9,
        0x1.4f7a566726dd8p-11, 0x1.18b089f88b7b3p-13, -0x1.a4da5caa2c049p-13, 0x1.4b0505d255f81p-14 } },
    { 0x1.ffed167b12ac2p-1, -0x1.ddc0ce3ed8fcbp-55, 0x1.afc85e1p-11, -0x1.f47bc739c113fp-45, /* [21/8, 22/8): 2^-69.4 */
      { -0x1.221a9f326bef4p-9, 0x1.e3c9aab90c34fp-9, -0x1.14b1b98141e52p-8, 0x1.c1c19b9c2a626p-9, -0x1.feac3dbfd6946p-10,
        0x1.63e895d07015bp-11, -0x1.444175ba415f1p-15, -0x1.c971c04697df5p-14, 0x1.12322413b702ep-14 } },
    { 0x1.fff6dee89352ep-1, 0x1.b96c0ba13851dp-55, 0x1.b23a5a2p-12, 0x1.f2106a89ff6e2p-43, /* [22/8, 23/8): 2^-69.5 */
      { -0x1.315107613c673p-10, 0x1.0c243329aa3cap-9, -0x1.46301162620dep-9, 0x1.1e84d0ffad116p-9, -0x1.6b418726d714cp-10,
        0x1.36edf541dabd3p-11, -0x1.f78717c3083f4p-14, -0x1.535bb16c33594p-15, 0x1.712f9a5f1440ep-15 } },
    { 0x1.fffbb8f1049c6p-1, 0x1.d2c6266b51f27p-56, 0x1.a740684p-13, 0x1.32a81d3d61e2ep-48, /* [23/8, 24/8): 2^-70.1 */
      { -0x1.36d34c8f1c26ap-11, 0x1.1eb6e149755d7p-10, -0x1.714eb8cc096f8p-10, 0x1.5bec08bc03266p-10, -0x1.e4621d811f917p-11,
        0x1.e1b7dad286d53p-12, -0x1.24565b3ee9d5fp-13, 0x1.9a1f709e6ea3ep-20, 0x1.8fd465527300fp-16 } },
    { 0x1.fffe0e0140857p-1, -0x1.6aa36f86c14ddp-57, 0x1.8fdc1b3p-14, -0x1.184268c9c578bp-45, /* [24/8, 25/8): 2^-70.7 */
      { -0x1.322484cf12da9p-12, 0x1.27dc1bc6d0e51p-11, -0x1.9202f465eb982p-11, 0x1.93b4c96f0818p-11, -0x1.30e9e6124ddfbp-11,
        0x1.555bb5f25f329p-12, -0x1.055994fc57bc2p-13, 0x1.675da202496b8p-16, 0x1.2e5ddb4d2326cp-17 } },
    { 0x1.ffff2436a21dcp-1, -0x1.3607959a29d36p-55, 0x1.6e2367ep-15, -0x1.ec038b420ca89p-46, /* [25/8, 26/8): 2^-71.6 */
      { -0x1.23c436c36fdaap-13, 0x1.26bf00867b84cp-12, -0x1.a51fb50b16793p-12, 0x1.c08253735c0c1p-12, -0x1.6c3dbfddd7799p-12,
        0x1.c1dd2df5856ccp-13, -0x1.94c385a186bddp-14, 0x1.be3cce1d06f25p-16, 0x1.a1e4d8a15d829p-23 } },
    { 0x1.ffffa1de8c582p-1, 0x1.832540129302ap-55, 0x1.44f21e48p-16, 0x1.054ed9c0b8eadp-48, /* [26/8, 27/8): 2^-72.9 */
      { -0x1.0d18811478658p-14, 0x1.1b964d43901b8p-13, -0x1.a8d7851f27683p-13, 0x1.ddd6df975a7edp-13, -0x1.9e52b7a70da1bp-13,
        0x1.165b29786316cp-13, -0x1.1b75d41f9bc98p-14, 0x1.915846182dbafp-16, -0x1.00fc87b1c023ap-18 } },
    { 0x1.ffffd8e1a2f22p-1, -0x1.c10adf6b19989p-55, 0x1.1783cebp-17, -0x1.ebb782a4fdbb3p-48, /* [27/8, 28/8): 2^-76.9 */
      { -0x1.e06a8b37e5b91p-16, 0x1.07978c7b8494fp-14, -0x1.9d039884f9651p-14, 0x1.e8d1145e9ebf9p-14, -0x1.c1f7250dcca3p-14,
        0x1.458b9df017f7dp-14, -0x1.6eb0661f86a78p-15, 0x1.3304c7dd859b8p-16, -0x1.42434d8e3938bp-18 } },
    { 0x1.fffff039f9e8fp-1, -0x1.9d1bcd6174e99p-55, 0x1.d21397e8p-19, 0x1.6cced6dd136d8p-50, /* [28/8, 29/8): 2^-74.4 */
      { -0x1.9f19734d29cf7p-17, 0x1.d982bd41d6176p-16, -0x1.8320fc4837292p-15, 0x1.e0a1cb240188fp-15, -0x1.d384222df1a73p-15,
        0x1.696d9f6f90cc8p-15, -0x1.bb6e37de26625p-16, 0x1.a53c8ed71f583p-17, -0x1.1c6960d358a12p-18 } },
    { 0x1.fffff9d446cccp-1, -0x1.bb06bab98bc7ep-57, 0x1.789fb718p-20, -0x1.2a8a2941501acp-51, /* [29/8, 30/8): 2^-74.2 */
      { -0x1.5b333cc7f98f2p-18, 0x1.9b12fdbf8b0c3p-17, -0x1.5e06923144bedp-16, 0x1.c6a071a2e57b8p-16, -0x1.d178cb04103ccp-16,
        0x1.7e29ad5fc7f44p-16, -0x1.f92031bc94ca6p-17, 0x1.0999692c27a79p-17, -0x1.a77b8f8a88904p-19 } },
    { 0x1.fffffda86faa9p-1, -0x1.d230252d68f25p-56, 0x1.26f9df88p-21, -0x1.731f4bd83c2efp-52, /* [30/8, 31/8): 2^-74.4 */
      { -0x1.1926290adc88bp-19, 0x1.5900c02d8d30ap-18, -0x1.3166de6a8b816p-17, 0x1.9dfcc34471d49p-17, -0x1.bcab1edae17b4p-17,
        0x1.81cd34a6abedfp-17, -0x1.106e8a60dc618p-17, 0x1.381625f4a232cp-18, -0x1.199e0387ac66p-19 } },
    { 0x1.ffffff233ee1dp-1, 0x1.db123ed17221dp-55, 0x1.bfd75558p-23, 0x1.1df0f9a7c1aadp-54, /* [31/8, 32/8): 2^-74.9 */
      { -0x1.b8d7f804d2e7fp-21, 0x1.17f93e513add7p-19, -0x1.013b0457ceaa6p-18, 0x1.6b245da622e26p-18, -0x1.980775536438bp-18,
        0x1.7491a9112b908p-18, -0x1.17505436e9c81p-18, 0x1.58a03b55a8528p-19, -0x1.576a874a8c1c1p-20 } },
};

float lc_erff(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x407c0000u) {                     /* 3.9375 or more, or a NaN */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        return lc_float_from_bits((bits & 0x80000000u) | 0x3f800000u);
    }
    double a = (double)lc_float_from_bits(magnitude);
    double hi, lo;
    if (magnitude < 0x3e000000u) {                      /* below 1/8 */
        if (magnitude == 0) return x;
        double z = a * a, z2 = z * z;
        double q = ((erf_small[0] + z * erf_small[1]) + z2 * (erf_small[2] + z * erf_small[3]))
                 + (z2 * z2) * (erf_small[4] + z * erf_small[5]);
        hi = ERF_C_HI * a;
        lo = ERF_C_LO * a + (a * z) * q;
        if (magnitude < 0x00800000u) {                  /* subnormal: so may the result be */
            float t = (float)sum_to_odd(hi, lo);
            return lc_float_from_bits(lc_float_to_bits(t) | (bits & 0x80000000u));
        }
    } else {
        int32_t j = (int32_t)(a * 8.0);                 /* 1 to 31 */
        const erf_interval *c = &erf_table[j - 1];
        double t = a - (double)(2 * j + 1) * 0x1p-4;
        double t2 = t * t, t4 = t2 * t2;
        double p = (((c->c[0] + t * c->c[1]) + t2 * (c->c[2] + t * c->c[3]))
                    + t4 * ((c->c[4] + t * c->c[5]) + t2 * (c->c[6] + t * c->c[7])))
                 + (t4 * t4) * c->c[8];
        double head = c->c1_hi * t;                     /* exact */
        hi = c->c0_hi + head;
        lo = ((c->c0_hi - hi) + head) + (c->c0_lo + (c->c1_lo * t + t2 * p));
    }
    float result = round_sum(hi, lo);
    return lc_float_from_bits(lc_float_to_bits(result) | (bits & 0x80000000u));
}

/* --- x^y --- */

enum { NOT_INTEGER, ODD, EVEN };

/* The significant bits of a positive normal double: 1 for a power of 2. */
static inline unsigned significant_bits(double v) {
    uint64_t m = (lc_double_to_bits(v) & 0x000fffffffffffffu) | 0x0010000000000000u;
    return 53 - (unsigned)__builtin_ctzll(m);
}

/* v^n, n from 1 up, by squaring: exact when v^n has at most 53 bits. */
static inline double power_of(double v, unsigned n) {
    double result = 1.0;
    for (;;) {
        if (n & 1) result *= v;
        n >>= 1;
        if (n == 0) return result;
        v *= v;
    }
}

/* Whether a finite, nonzero float of magnitude bits `magnitude` is an
 * integer, and if so, whether it is odd: every float of 2^24 or more is an
 * even integer. */
static inline int integer_kind(uint32_t magnitude) {
    if (magnitude < 0x3f800000u) return NOT_INTEGER;    /* below 1 */
    if (magnitude >= 0x4b800000u) return EVEN;          /* 2^24 and above */
    int fraction = 150 - (int)(magnitude >> 23);        /* bits below the units bit */
    uint32_t m = (magnitude & 0x007fffffu) | 0x00800000u;
    if (m & ((1u << fraction) - 1)) return NOT_INTEGER;
    return (m >> fraction) & 1 ? ODD : EVEN;
}

/*
 * x^y, by C23 Annex F's special values first: 1 for y = ±0 and for x = 1,
 * whatever the other, a quiet NaN too, but a quiet NaN for a signalling
 * one, as IEEE 754 and glibc have it; a NaN for any other NaN; for y = ±inf, 1
 * when x = -1, and +infinity or +0 as |x| is above or below 1 and y is
 * +inf, the other way round for -inf; for x = ±0 and ±infinity, +infinity
 * or +0 by the signs, with x's sign when y is an odd integer; a NaN for x
 * below 0 and y not an integer. Then |x|^y, negated for x below 0 and y
 * odd:
 *
 *   - for y an integer from 1 to 27 and x of b significant bits with
 *     b y <= 53, x^y in double by squaring, which is exact, rounded once:
 *     x^2 and the other powers whose exact value is halfway between two
 *     floats round to even. Besides these, only y = n/2 and n/4, n odd,
 *     give such powers: x^y = c^n needs x = c^2 or c^4 times an even
 *     power of 2, for an odd c whose c^n has 25 bits, while for n/8 or
 *     finer, c^8 is a float only for c up to 7, and none of their odd
 *     powers has 25 bits. So for y = n/4 from 1/4 to 27.75 and a root of x
 *     that is exact, as its square shows, the root to the n in double by
 *     squaring, when that is exact, rounded once; and for y = 1/2 the
 *     square root in double rounded to a float, which is correctly
 *     rounded, as a double has more than twice a float's bits and two
 *     more (S. A. Figueroa, "When is double rounding innocuous?", SIGNUM
 *     Newsletter 30(3), 1995);
 *   - otherwise e^(y ln x): ln x = s + lo by logf's reduction, the sum
 *     normalized, s cut to 29 bits, s1, so that y s1 is exact, and
 *     y (s - s1 + lo) beside it, below 2^-28 of the product, which
 *     expf's reduction and core take as t = th + tl, with +infinity above
 *     89.5 and +0 below -104.5, where |x|^y is beyond the largest float or
 *     below half the smallest subnormal. ln x is within 2^-66 of its value,
 *     or 2^-58 of it relative near 1, so t is within 2^-52 for |t| up to
 *     104, and the result within 2^-52 + 2^-58 of x^y relative to it.
 */
float lc_powf(float x, float y) {
    uint32_t xb = lc_float_to_bits(x), yb = lc_float_to_bits(y);
    uint32_t xm = xb & 0x7fffffffu, ym = yb & 0x7fffffffu;
    if (ym == 0 || xb == 0x3f800000u) {
        uint32_t other = ym == 0 ? xb : yb;             /* a signalling NaN gives a quiet one */
        if ((other & 0x7fc00000u) == 0x7f800000u && (other & 0x003fffffu)) return quiet_float(other);
        return 1.0f;
    }
    if (xm > 0x7f800000u || ym > 0x7f800000u) return quiet_float(xm > 0x7f800000u ? xb : yb);
    if (ym == 0x7f800000u) {                            /* y = ±infinity */
        if (xm == 0x3f800000u) return 1.0f;             /* x = -1 */
        return (xm > 0x3f800000u) == (yb < 0x80000000u) ? LC_INFINITY : 0.0f;
    }
    int kind = integer_kind(ym);
    uint32_t sign = (xb >> 31) && kind == ODD ? 0x80000000u : 0;
    if (xm == 0 || xm == 0x7f800000u)                   /* x = ±0 or ±infinity */
        return lc_float_from_bits(((xm == 0) == (yb >> 31) ? 0x7f800000u : 0) | sign);
    if ((xb >> 31) && kind == NOT_INTEGER) return LC_NAN;
    double ax = (double)lc_float_from_bits(xm);
    if (kind != NOT_INTEGER && yb < 0x41e00000u) {      /* an integer from 1 to 27 */
        unsigned n = (unsigned)y;
        if (significant_bits(ax) * n <= 53)
            return lc_float_from_bits(lc_float_to_bits((float)power_of(ax, n)) | sign);
    } else if (yb >= 0x3e800000u && yb < 0x41e00000u && (ym & (0x007fffffu >> ((ym >> 23) - 125))) == 0) {
        /* y = n/4, not an integer, from 1/4 to 27.75, and x above 0 */
        double root = lc_sqrt(ax);
        if (yb == 0x3f000000u) return (float)root;      /* y = 1/2 */
        unsigned n = (unsigned)(y * 4.0f);
        bool exact = significant_bits(root) <= 26 && root * root == ax;
        if (n & 1) {                                    /* the fourth root */
            double square = root;
            root = lc_sqrt(square);
            exact = exact && significant_bits(root) <= 26 && root * root == square;
        } else {
            n >>= 1;
        }
        if (exact && significant_bits(root) * n <= 53) return (float)power_of(root, n);
    }
    int32_t e = 0;
    if (xm < 0x00800000u) {
        xm = normalize_subnormal(xm);
        e = -23;
    }
    log_reduced z = log_reduce(xm, e);
    double ed = z.e;
    double hi = ed * LOG_LN2_HI + lc_math_log_table[z.i].hi;
    double s = hi + z.r;
    double lo = ((hi - s) + z.r) + ((ed * LOG_LN2_LO + lc_math_log_table[z.i].lo) + z.tail);
    double ln = s + lo;                 /* the pair normalized: near 1, lo is up to 2^-8 of s */
    double ln_lo = (s - ln) + lo;
    double yd = y;
    double s1 = cut(ln, TOP_29);
    double th = yd * s1;                                /* exact */
    double tl = yd * ((ln - s1) + ln_lo);
    if (th > 89.5 || th < -104.5) return lc_float_from_bits((th > 0 ? 0x7f800000u : 0) | sign);
    double kd = th * EXP_INVERSE + ROUND_SHIFT;
    int32_t k = (int32_t)(uint32_t)lc_double_to_bits(kd);
    kd -= ROUND_SHIFT;
    double r = (th - kd * EXP_LN2_HI) + (tl - kd * EXP_LN2_LO);
    return lc_float_from_bits(lc_float_to_bits(exp_finish(r, k)) | sign);
}

[[gnu::const, gnu::alias("lc_expm1f")]] float expm1f(float x);
[[gnu::const, gnu::alias("lc_tanhf")]] float tanhf(float x);
[[gnu::const, gnu::alias("lc_log1pf")]] float log1pf(float x);
[[gnu::const, gnu::alias("lc_erff")]] float erff(float x);
[[gnu::const, gnu::alias("lc_powf")]] float powf(float x, float y);
