/*
 * math_exp.c — expf, exp2f, logf and log2f, under their lc_ names and
 * their standard ones.
 *
 * Each function is defined once, under its lc_ name, which
 * <lightc/math.h> declares, and its standard name is an alias of it,
 * which no lightc header declares (decision N-a): GCC calls expf for
 * __builtin_expf, as no target has an instruction for it. The lc_ names
 * are not inline over the builtins as src/math_exact.c's are: there is no
 * instruction to inline, and a builtin would let the compiler fold a call
 * on constants by its own rules, to a result that can differ from this
 * file's.
 *
 * Each result is correctly rounded: the float nearest the exact value,
 * ties to even, which tools/math-sweep.c checks over every float. Each is
 * computed in double as an unevaluated sum hi + lo, within about 2^-58 of
 * the exact value relative to it, and that sum is then rounded once to a
 * float (round_sum and sum_to_odd below). The functions use only
 * double addition, subtraction, multiplication and conversion, and integer
 * operations on the bits, each written out in the order it is done, and
 * every source builds with -ffp-contract=off, so that no multiply and add
 * fuses on one arch and not the other: x86_64 and aarch64 give the same
 * bits. They read no FP flag and set no errno. They assume the default FP
 * environment, rounding to nearest without flushing subnormals, as lightc
 * never changes it.
 *
 * The methods are P. T. P. Tang's, "Table-driven implementation of the
 * exponential function in IEEE floating-point arithmetic", ACM TOMS 15(2),
 * 1989, and "Table-driven implementation of the logarithm function in
 * IEEE floating-point arithmetic", ACM TOMS 16(4), 1990, carried out in
 * double for a float result. The tables and constants were computed with
 * Python's decimal module at 80 digits, and rounded once each; the
 * polynomials are truncated Taylor series, whose coefficients are 1/k! and
 * (-1)^(k+1)/k, rounded to double. tools/math-sweep.c's -r checks how
 * each result rounds.
 */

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

#define EXP_N 64

typedef struct {
    double hi, lo;
} exp_entry;

static const exp_entry exp_table[EXP_N] = {
    { 0x1p+0, 0.0 }, { 0x1.02c9a3e778061p+0, -0x1.19083535b085dp-56 },
    { 0x1.059b0d3158574p+0, 0x1.d73e2a475b465p-55 }, { 0x1.0874518759bc8p+0, 0x1.186be4bb284ffp-57 },
    { 0x1.0b5586cf9890fp+0, 0x1.8a62e4adc610bp-54 }, { 0x1.0e3ec32d3d1a2p+0, 0x1.03a1727c57b53p-59 },
    { 0x1.11301d0125b51p+0, -0x1.6c51039449b3ap-54 }, { 0x1.1429aaea92dep+0, -0x1.32fbf9af1369ep-54 },
    { 0x1.172b83c7d517bp+0, -0x1.19041b9d78a76p-55 }, { 0x1.1a35beb6fcb75p+0, 0x1.e5b4c7b4968e4p-55 },
    { 0x1.1d4873168b9aap+0, 0x1.e016e00a2643cp-54 }, { 0x1.2063b88628cd6p+0, 0x1.dc775814a8495p-55 },
    { 0x1.2387a6e756238p+0, 0x1.9b07eb6c70573p-54 }, { 0x1.26b4565e27cddp+0, 0x1.2bd339940e9d9p-55 },
    { 0x1.29e9df51fdee1p+0, 0x1.612e8afad1255p-55 }, { 0x1.2d285a6e4030bp+0, 0x1.0024754db41d5p-54 },
    { 0x1.306fe0a31b715p+0, 0x1.6f46ad23182e4p-55 }, { 0x1.33c08b26416ffp+0, 0x1.32721843659a6p-54 },
    { 0x1.371a7373aa9cbp+0, -0x1.63aeabf42eae2p-54 }, { 0x1.3a7db34e59ff7p+0, -0x1.5e436d661f5e3p-56 },
    { 0x1.3dea64c123422p+0, 0x1.ada0911f09ebcp-55 }, { 0x1.4160a21f72e2ap+0, -0x1.ef3691c309278p-58 },
    { 0x1.44e086061892dp+0, 0x1.89b7a04ef80dp-59 }, { 0x1.486a2b5c13cdp+0, 0x1.3c1a3b69062fp-56 },
    { 0x1.4bfdad5362a27p+0, 0x1.d4397afec42e2p-56 }, { 0x1.4f9b2769d2ca7p+0, -0x1.4b309d25957e3p-54 },
    { 0x1.5342b569d4f82p+0, -0x1.07abe1db13cadp-55 }, { 0x1.56f4736b527dap+0, 0x1.9bb2c011d93adp-54 },
    { 0x1.5ab07dd485429p+0, 0x1.6324c054647adp-54 }, { 0x1.5e76f15ad2148p+0, 0x1.ba6f93080e65ep-54 },
    { 0x1.6247eb03a5585p+0, -0x1.383c17e40b497p-54 }, { 0x1.6623882552225p+0, -0x1.bb60987591c34p-54 },
    { 0x1.6a09e667f3bcdp+0, -0x1.bdd3413b26456p-54 }, { 0x1.6dfb23c651a2fp+0, -0x1.bbe3a683c88abp-57 },
    { 0x1.71f75e8ec5f74p+0, -0x1.16e4786887a99p-55 }, { 0x1.75feb564267c9p+0, -0x1.0245957316dd3p-54 },
    { 0x1.7a11473eb0187p+0, -0x1.41577ee04992fp-55 }, { 0x1.7e2f336cf4e62p+0, 0x1.05d02ba15797ep-56 },
    { 0x1.82589994cce13p+0, -0x1.d4c1dd41532d8p-54 }, { 0x1.868d99b4492edp+0, -0x1.fc6f89bd4f6bap-54 },
    { 0x1.8ace5422aa0dbp+0, 0x1.6e9f156864b27p-54 }, { 0x1.8f1ae99157736p+0, 0x1.5cc13a2e3976cp-55 },
    { 0x1.93737b0cdc5e5p+0, -0x1.75fc781b57ebcp-57 }, { 0x1.97d829fde4e5p+0, -0x1.d185b7c1b85d1p-54 },
    { 0x1.9c49182a3f09p+0, 0x1.c7c46b071f2bep-56 }, { 0x1.a0c667b5de565p+0, -0x1.359495d1cd533p-54 },
    { 0x1.a5503b23e255dp+0, -0x1.d2f6edb8d41e1p-54 }, { 0x1.a9e6b5579fdbfp+0, 0x1.0fac90ef7fd31p-54 },
    { 0x1.ae89f995ad3adp+0, 0x1.7a1cd345dcc81p-54 }, { 0x1.b33a2b84f15fbp+0, -0x1.2805e3084d708p-57 },
    { 0x1.b7f76f2fb5e47p+0, -0x1.5584f7e54ac3bp-56 }, { 0x1.bcc1e904bc1d2p+0, 0x1.23dd07a2d9e84p-55 },
    { 0x1.c199bdd85529cp+0, 0x1.11065895048ddp-55 }, { 0x1.c67f12e57d14bp+0, 0x1.2884dff483cadp-54 },
    { 0x1.cb720dcef9069p+0, 0x1.503cbd1e949dbp-56 }, { 0x1.d072d4a07897cp+0, -0x1.cbc3743797a9cp-54 },
    { 0x1.d5818dcfba487p+0, 0x1.2ed02d75b3707p-55 }, { 0x1.da9e603db3285p+0, 0x1.c2300696db532p-54 },
    { 0x1.dfc97337b9b5fp+0, -0x1.1a5cd4f184b5cp-54 }, { 0x1.e502ee78b3ff6p+0, 0x1.39e8980a9cc8fp-55 },
    { 0x1.ea4afa2a490dap+0, -0x1.e9c23179c2893p-54 }, { 0x1.efa1bee615a27p+0, 0x1.dc7f486a4b6bp-54 },
    { 0x1.f50765b6e454p+0, 0x1.9d3e12dd8a18bp-54 }, { 0x1.fa7c1819e90d8p+0, 0x1.74853f3a5931ep-55 },
};

/* 1.5 * 2^52: a double below 2^51 in magnitude, added to it, is rounded
 * to an integer, ties to even, and that integer is the low bits of the
 * sum. */
#define ROUND_SHIFT 0x1.8p52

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
    const exp_entry *t = &exp_table[(uint32_t)k & (EXP_N - 1)];
    /* 2^(k >> 6), from 2^-151 to 2^150; k >> 6 rounds down. */
    double scale = lc_double_from_bits((uint64_t)((k >> 6) + 1023) << 52);
    double hi = t->hi * scale;
    double lo = hi * q + t->lo * scale;
    if (k > -126 * EXP_N) return round_sum(hi, lo);
    return (float)sum_to_odd(hi, lo);
}

/*
 * e^x: k is x * 64/ln2 rounded, and r = x - k ln2/64 in Cody and Waite's
 * two parts: EXP_LN2_HI has 38 bits, so that k times it is exact for
 * |k| < 2^15, and x minus that is exact too, as the two are within a
 * factor 2 (Sterbenz), or k is 0. +0 from -104 down, where e^x is below
 * 2^-150, half the smallest subnormal; +infinity from 89, where it is
 * above the largest float; between those and 88 in magnitude the core
 * gives the subnormals, 0 and the infinities by its rounding.
 */
#define EXP_INVERSE   0x1.71547652b82fep+6      /* 64/ln2 */
#define EXP_LN2_HI    0x1.62e42fefa0000p-7      /* ln2/64, 38 bits */
#define EXP_LN2_LO    0x1.cf79abc9e3b3ap-46     /* ln2/64 - EXP_LN2_HI */

float lc_expf(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x42b00000u) {                     /* 88 or more, or a NaN */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        if (bits >= 0xc2d00000u) return 0.0f;           /* -104 and below */
        if (bits >= 0x42b20000u && bits < 0x80000000u) return LC_INFINITY;   /* 89 and above */
    }
    double xd = x;
    double kd = xd * EXP_INVERSE + ROUND_SHIFT;
    int32_t k = (int32_t)(uint32_t)lc_double_to_bits(kd);
    kd -= ROUND_SHIFT;
    double r = (xd - kd * EXP_LN2_HI) - kd * EXP_LN2_LO;
    return exp_finish(r, k);
}

/*
 * 2^x: x * 64 is exact, and so is its fraction t, of 24 bits at most;
 * r = t ln2/64 is t times EXP2_LN2_HI, of 29 bits, which is exact, plus t
 * times the rest, rounded once. +0 from -150 down, as 2^-150 is a tie that
 * goes to 0, and +infinity from 128.
 */
#define EXP2_LN2_HI   0x1.62e42ffp-7            /* ln2/64, 29 bits */
#define EXP2_LN2_LO   -0x1.718432a1b0e26p-41    /* ln2/64 - EXP2_LN2_HI */

float lc_exp2f(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x43000000u) {                     /* 128 or more, or a NaN */
        if (magnitude > 0x7f800000u) return quiet_float(bits);
        if (bits < 0x80000000u) return LC_INFINITY;     /* 128 and above */
        if (bits >= 0xc3160000u) return 0.0f;           /* -150 and below */
    }
    double z = (double)x * EXP_N;
    double kd = z + ROUND_SHIFT;
    int32_t k = (int32_t)(uint32_t)lc_double_to_bits(kd);
    kd -= ROUND_SHIFT;
    double t = z - kd;
    double r = t * EXP2_LN2_HI + t * EXP2_LN2_LO;
    return exp_finish(r, k);
}

[[gnu::const, gnu::alias("lc_expf")]] float expf(float x);
[[gnu::const, gnu::alias("lc_exp2f")]] float exp2f(float x);

/* --- ln x and log2 x --- */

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

#define LOG_N   64
#define LOG_LOW 0x3f350000u     /* 0.70703125 */

typedef struct {
    double hi, lo;
} log_entry;

static const float log_inverse[LOG_N] = {
    0x1.681682p+0f, 0x1.642c86p+0f, 0x1.605816p+0f, 0x1.5c9882p+0f,
    0x1.58ed24p+0f, 0x1.555556p+0f, 0x1.51d07ep+0f, 0x1.4e5e0ap+0f,
    0x1.4afd6ap+0f, 0x1.47ae14p+0f, 0x1.446f86p+0f, 0x1.414142p+0f,
    0x1.3e22ccp+0f, 0x1.3b13b2p+0f, 0x1.381382p+0f, 0x1.3521dp+0f,
    0x1.323e34p+0f, 0x1.2f684cp+0f, 0x1.2c9fb4p+0f, 0x1.29e412p+0f,
    0x1.27350cp+0f, 0x1.24924ap+0f, 0x1.21fb78p+0f, 0x1.1f7048p+0f,
    0x1.1cf06ap+0f, 0x1.1a7b96p+0f, 0x1.181182p+0f, 0x1.15b1e6p+0f,
    0x1.135c82p+0f, 0x1.111112p+0f, 0x1.0ecf56p+0f, 0x1.0c9714p+0f,
    0x1.0a681p+0f, 0x1.08421p+0f, 0x1.0624dep+0f, 0x1.041042p+0f,
    0x1.020408p+0f, 0x1p+0f, 0x1.f81f82p-1f, 0x1.f07c2p-1f,
    0x1.e9131ap-1f, 0x1.e1e1e2p-1f, 0x1.dae608p-1f, 0x1.d41d42p-1f,
    0x1.cd8568p-1f, 0x1.c71c72p-1f, 0x1.c0e07p-1f, 0x1.bacf92p-1f,
    0x1.b4e81cp-1f, 0x1.af286cp-1f, 0x1.a98ef6p-1f, 0x1.a41a42p-1f,
    0x1.9ec8eap-1f, 0x1.99999ap-1f, 0x1.948b1p-1f, 0x1.8f9c18p-1f,
    0x1.8acb9p-1f, 0x1.861862p-1f, 0x1.818182p-1f, 0x1.7d05f4p-1f,
    0x1.78a4c8p-1f, 0x1.745d18p-1f, 0x1.702e06p-1f, 0x1.6c16c2p-1f,
};
static const log_entry log_table[LOG_N] = {
    { -0x1.5d5bdfa596p-2, 0x1.ac16a087123dcp-47 }, { -0x1.522ae1b38a4p-2, 0x1.5a8f7e9603514p-49 },
    { -0x1.4718dc171c4p-2, -0x1.b043ed3052c06p-50 }, { -0x1.3c25255333p-2, -0x1.7aad4b5d39007p-46 },
    { -0x1.314f20fd35cp-2, -0x1.a6514b47887c8p-47 }, { -0x1.269623134dcp-2, 0x1.d61f10477b7a5p-48 },
    { -0x1.1bf99425a6cp-2, 0x1.ce915767d3e49p-48 }, { -0x1.1178e6c27e4p-2, -0x1.e058ce29909c7p-48 },
    { -0x1.071385f4d58p-2, -0x1.89c5b16ed4d3cp-48 }, { -0x1.f991c3cb3bp-3, -0x1.b83ecc9fadf3p-46 },
    { -0x1.e530edde71p-3, -0x1.b1c4ebeea7db6p-52 }, { -0x1.d10383e656p-3, 0x1.9b37e7528118fp-47 },
    { -0x1.bd0874c3bd8p-3, -0x1.56fdd35649fa7p-48 }, { -0x1.a93ed8c8ad8p-3, -0x1.ca6f2bf4e2507p-47 },
    { -0x1.95a5b2ef7p-3, -0x1.64de859547ac4p-47 }, { -0x1.823c18551ap-3, -0x1.deddb9a6873d8p-46 },
    { -0x1.6f012477568p-3, -0x1.54c6434948ee8p-46 }, { -0x1.5bf407b544p-3, 0x1.27823eb67ed71p-46 },
    { -0x1.4913d2733b8p-3, 0x1.6018d56835065p-46 }, { -0x1.365fc6c159p-3, -0x1.07ea073971f71p-53 },
    { -0x1.23d715e49cp-3, -0x1.f71471fd5840ep-47 }, { -0x1.1178ee227e8p-3, 0x1.d410e6315f01dp-46 },
    { -0x1.fe89129dbdp-4, -0x1.5945360bdd4b1p-46 }, { -0x1.da72783844p-4, -0x1.a81401fa7c1dep-46 },
    { -0x1.b6ac7c9ad6p-4, 0x1.4bca02c90993bp-46 }, { -0x1.9335e4d595p-4, 0x1.9df478a8585a2p-46 },
    { -0x1.700d3deeacp-4, -0x1.1258dafacba84p-49 }, { -0x1.4d31165208p-4, 0x1.53c2582f4d745p-48 },
    { -0x1.2aa0580471p-4, -0x1.d180ea39fcf5bp-46 }, { -0x1.08599959e4p-4, 0x1.96ddd6f24e582p-46 },
    { -0x1.ccb7265ddcp-5, 0x1.b6612484ecf08p-46 }, { -0x1.894a8349fcp-5, 0x1.b3b95d173667ep-46 },
    { -0x1.466ad942dep-5, -0x1.c2c6450c2c168p-48 }, { -0x1.0415c89e74p-5, -0x1.011c05c9c81fep-47 },
    { -0x1.8492858c8cp-6, -0x1.2f2d737f1412fp-47 }, { -0x1.0205a38934p-6, -0x1.666c9f3706305p-46 },
    { -0x1.01014f589p-7, 0x1.0c96b999d413ep-46 }, { 0.0, 0.0 },
    { 0x1.fc0a890fcp-7, 0x1.f207cf6d3a147p-50 }, { 0x1.f82990e784p-6, -0x1.8ff660e5d2dc6p-47 },
    { 0x1.77459be32ep-5, -0x1.6e54e58198f38p-48 }, { 0x1.f0a30a0116p-5, 0x1.53b0be64b3622p-48 },
    { 0x1.341d7461bdp-4, 0x1.dd129980db65ap-48 }, { 0x1.6f0d272e57p-4, -0x1.2cd106d99604cp-46 },
    { 0x1.a926d8a4adp-4, 0x1.5bf942f53151cp-46 }, { 0x1.e27074e2afp-4, 0x1.73f4f543ea9bbp-47 },
    { 0x1.0d77e8cd09p-3, -0x1.a599688e7069ep-47 }, { 0x1.29552c41ff8p-3, -0x1.6911fd1335a9bp-46 },
    { 0x1.44d2b38cb8p-3, -0x1.6b841614c5ae7p-46 }, { 0x1.5ff3060a79p-3, 0x1.ea6439f0fa58ep-46 },
    { 0x1.7ab890410d8p-3, 0x1.091fe36b2d74bp-47 }, { 0x1.9525a80f458p-3, -0x1.4879becffd1cap-47 },
    { 0x1.af3c91880cp-3, -0x1.c331a31ae832p-55 }, { 0x1.c8ff7a79a98p-3, 0x1.12d612ebba243p-46 },
    { 0x1.e27075e2afp-3, 0x1.7374f543f5465p-46 }, { 0x1.fb918bd5e4p-3, -0x1.bc72aaaf291dcp-47 },
    { 0x1.0a3250a739p-2, 0x1.dfbee7f9aadb9p-47 }, { 0x1.1675c97aba8p-2, -0x1.eedc6338d139ap-46 },
    { 0x1.22941e6cf78p-2, 0x1.691442847cb76p-46 }, { 0x1.2e8e2bee11cp-2, 0x1.30bc2cc91bda6p-46 },
    { 0x1.3a64c596944p-2, 0x1.e9e72f35cec96p-46 }, { 0x1.4618ba21c6p-2, -0x1.3582f48772f77p-46 },
    { 0x1.51aad7c2df8p-2, 0x1.6fde49ea28a8p-49 }, { 0x1.5d1bda55808p-2, 0x1.cf988d8ca1475p-46 },
};
static const log_entry log2_table[LOG_N] = {
    { -0x1.f804b0fc4b4p-2, -0x1.741ad19c6c0acp-46 }, { -0x1.e7df61b2e24p-2, 0x1.2bcc8e1d9ed98p-50 },
    { -0x1.d7e6c094aep-2, -0x1.026e39dcdd78ap-46 }, { -0x1.c819d91c728p-2, -0x1.01a4e55c10257p-49 },
    { -0x1.b877c9a0edcp-2, -0x1.9af37ec9263c1p-46 }, { -0x1.a8ff99fab98p-2, -0x1.1ce47a4aad8cep-46 },
    { -0x1.99b06fafae4p-2, 0x1.35018bd6007ecp-47 }, { -0x1.8a897eb027cp-2, 0x1.fc53e1c515d1ep-47 },
    { -0x1.7b89f015dd8p-2, 0x1.c923a99c70b9fp-46 }, { -0x1.6cb0f45c5dcp-2, -0x1.cbc42d14db11dp-46 },
    { -0x1.5dfdcd96814p-2, 0x1.d07bee742273ep-46 }, { -0x1.4f6fbe9a15p-2, 0x1.cf0c8999229cfp-47 },
    { -0x1.41060263138p-2, -0x1.40a911acfb5fcp-46 }, { -0x1.32bff1d262p-2, -0x1.a693940a5a46ap-47 },
    { -0x1.249cd663a54p-2, -0x1.3268b2613384dp-48 }, { -0x1.169c06a7938p-2, -0x1.75761e42db01fp-47 },
    { -0x1.08bcddc88c4p-2, 0x1.8c17ce9c2884fp-46 }, { -0x1.f5fd8c01b88p-3, 0x1.33daa0c45bc43p-46 },
    { -0x1.dac224f29e8p-3, 0x1.c4ddc8be20ac6p-48 }, { -0x1.bfc6745e588p-3, 0x1.5e0081173ad16p-46 },
    { -0x1.a509500525p-3, -0x1.0e8563be727b8p-50 }, { -0x1.8a898953f68p-3, -0x1.5d7b9c0661066p-47 },
    { -0x1.70460263cf8p-3, -0x1.e8e60197789a6p-46 }, { -0x1.563dc4114f8p-3, 0x1.f51ca52b9f12fp-46 },
    { -0x1.3c6fad7aa88p-3, -0x1.9dae7a67c0d2ap-48 }, { -0x1.22dadb7209p-3, -0x1.c7c1773c9dc89p-48 },
    { -0x1.097e425d3p-3, 0x1.efcc6d362c33p-48 }, { -0x1.e0b1af47dap-4, -0x1.08cc4a95d00d6p-48 },
    { -0x1.aed3a581bp-4, 0x1.c57d72fcee45fp-47 }, { -0x1.7d605d9f9ap-4, -0x1.23b3081894b01p-47 },
    { -0x1.4c55ffab95p-4, 0x1.0159c82970a56p-46 }, { -0x1.1bb314bc12p-4, -0x1.434c9eb87fb92p-46 },
    { -0x1.d6ebb51766p-5, 0x1.0f34dc9e98094p-46 }, { -0x1.773935884ep-5, -0x1.13284c174a359p-48 },
    { -0x1.184bb3164p-5, -0x1.a85ddf9277cf2p-47 }, { -0x1.743f41d468p-6, 0x1.6f3b7c24bf844p-49 },
    { -0x1.72c7ae965p-7, -0x1.bfc1cf9a703p-46 }, { 0.0, 0.0 },
    { 0x1.6e7966ead8p-6, 0x1.5891a2b7128ebp-47 }, { 0x1.6bad2043a8p-5, 0x1.e43388e6d806fp-47 },
    { 0x1.0eb392fe7ap-4, -0x1.086762146e3cep-47 }, { 0x1.663f6e3b3dp-4, -0x1.137d831bdcdb1p-46 },
    { 0x1.bc841cd434p-4, 0x1.b4a4b0e49e702p-46 }, { 0x1.08c587b8a88p-3, -0x1.d3bd5d7fd01edp-46 },
    { 0x1.32aea1c2dep-3, 0x1.4020d2a6c20cbp-48 }, { 0x1.5c01a22e69p-3, -0x1.b8351cf9a2f95p-48 },
    { 0x1.84c2be74448p-3, 0x1.8ccd54cc8bef3p-46 }, { 0x1.acf5de2afc8p-3, -0x1.b2d03e3eabaa4p-46 },
    { 0x1.d49ee012d3p-3, 0x1.7638971941edbp-47 }, { 0x1.fbc16a1ed2p-3, 0x1.4cd2f4a36a41bp-48 },
    { 0x1.11307dc446p-2, -0x1.3df5bb6d76206p-50 }, { 0x1.2440796db68p-2, 0x1.866378dfa6984p-47 },
    { 0x1.37124a7b0e4p-2, 0x1.7a57972e38808p-46 }, { 0x1.49a7834b7d4p-2, 0x1.45ab78d04eddbp-49 },
    { 0x1.5c01a2e7134p-2, -0x1.2a3d7738dfb95p-46 }, { 0x1.6e22207524p-2, -0x1.256616c858f28p-47 },
    { 0x1.800a59ccb5p-2, -0x1.1cd7ea002dc95p-46 }, { 0x1.91bba6c447cp-2, 0x1.cec076e83a226p-46 },
    { 0x1.a3375ec3374p-2, -0x1.5f332aae1490ap-46 }, { 0x1.b47ebfcfdd4p-2, 0x1.e8747ef52c7bdp-48 },
    { 0x1.c592fb2eeacp-2, 0x1.2ff78a339d106p-46 }, { 0x1.d6753b2085cp-2, -0x1.5f9c471eb0fe1p-47 },
    { 0x1.e726a9208b4p-2, -0x1.0891da63abf42p-48 }, { 0x1.f7a85434874p-2, -0x1.2dfa159c9185fp-46 },
};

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
    double r = (double)m * (double)log_inverse[i] - 1.0;
    double r2 = r * r;
    double tail = r2 * (((-0x1p-1 + r * 0x1.5555555555555p-2) + r2 * (-0x1p-2 + r * 0x1.999999999999ap-3))
                        + (r2 * r2) * ((-0x1.5555555555555p-3 + r * 0x1.2492492492492p-3) + r2 * -0x1p-3));
    return (log_reduced){ e, i, r, tail };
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

#define LOG_LN2_HI    0x1.62e42fefa3ap-1        /* ln2, a multiple of 2^-44 */
#define LOG_LN2_LO    -0x1.0ca86c3898dp-49      /* ln2 - LOG_LN2_HI */

/*
 * ln x: -infinity for ±0, a NaN below 0, +infinity for +infinity, and +0
 * for 1. hi = e ln2 + table hi is exact; r is smaller than hi in
 * magnitude, or hi is 0, so hi + r splits exactly into s and its error,
 * and the rest, below 2^-14, is added to the error.
 */
float lc_logf(float x) {
    uint32_t bits = lc_float_to_bits(x);
    int32_t e = 0;
    if (bits - 0x00800000u >= 0x7f000000u) {            /* not a positive normal float */
        if ((bits & 0x7fffffffu) > 0x7f800000u) return quiet_float(bits);
        if ((bits & 0x7fffffffu) == 0) return -LC_INFINITY;
        if (bits & 0x80000000u) return LC_NAN;          /* below 0, -infinity too */
        if (bits == 0x7f800000u) return x;
        bits = normalize_subnormal(bits);
        e = -23;
    }
    log_reduced z = log_reduce(bits, e);
    double ed = z.e;
    double hi = ed * LOG_LN2_HI + log_table[z.i].hi;
    double s = hi + z.r;
    double error = (hi - s) + z.r;
    double lo = error + ((ed * LOG_LN2_LO + log_table[z.i].lo) + z.tail);
    return round_sum(s, lo);
}

/*
 * log2 x: as ln x, with e exact instead of e ln2 and the tail times 1/ln2.
 * r times 1/ln2 is not exact, so r is cut to its top 24 bits, r_hi, whose
 * product with LOG_INVLN2_HI, of 29 bits, is: that is the term that joins
 * hi, and the rest of r times 1/ln2, below 2^-24 of it, joins the tail.
 * e for x = 2^e exactly.
 */
#define LOG_INVLN2    0x1.71547652b82fep+0      /* 1/ln2 */
#define LOG_INVLN2_HI 0x1.7154765p+0            /* 1/ln2, 29 bits */
#define LOG_INVLN2_LO 0x1.5c17f0bbbe88p-31      /* 1/ln2 - LOG_INVLN2_HI */

float lc_log2f(float x) {
    uint32_t bits = lc_float_to_bits(x);
    int32_t e = 0;
    if (bits - 0x00800000u >= 0x7f000000u) {
        if ((bits & 0x7fffffffu) > 0x7f800000u) return quiet_float(bits);
        if ((bits & 0x7fffffffu) == 0) return -LC_INFINITY;
        if (bits & 0x80000000u) return LC_NAN;          /* below 0, -infinity too */
        if (bits == 0x7f800000u) return x;
        bits = normalize_subnormal(bits);
        e = -23;
    }
    log_reduced z = log_reduce(bits, e);
    double r_hi = lc_double_from_bits(lc_double_to_bits(z.r) & 0xffffffffe0000000u);
    double r_lo = z.r - r_hi;
    double lead = r_hi * LOG_INVLN2_HI;
    double hi = (double)z.e + log2_table[z.i].hi;
    double s = hi + lead;
    double error = (hi - s) + lead;
    double lo = error + (log2_table[z.i].lo + ((r_lo * LOG_INVLN2 + r_hi * LOG_INVLN2_LO) + z.tail * LOG_INVLN2));
    return round_sum(s, lo);
}

[[gnu::const, gnu::alias("lc_logf")]] float logf(float x);
[[gnu::const, gnu::alias("lc_log2f")]] float log2f(float x);
