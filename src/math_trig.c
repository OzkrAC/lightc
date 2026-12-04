/*
 * math_trig.c — sinf, cosf and sincosf, under their lc_ names and their
 * standard ones.
 *
 * Each function is defined once, under its lc_ name, which
 * <lightc/math.h> declares, and its standard name is an alias of it,
 * which no lightc header declares (decision N-a): GCC and clang call sinf
 * for __builtin_sinf, as no target has an instruction for it, and both at
 * -O2 turn a sinf and a cosf of the same argument into one call of
 * sincosf, so sincosf takes the two results through pointers, as they
 * call it. The lc_ names are not inline over the builtins, as
 * src/math_exact.c's are: there is no instruction to inline, and a
 * builtin would let the compiler fold a call on constants by its own
 * rules, to a result that can differ from this file's.
 *
 * Each result is correctly rounded: the float nearest the exact value,
 * ties to even, which tools/math-sweep.c checks over every float, and
 * sincosf gives sinf's and cosf's bits, as it computes them in the same
 * operations. Each is computed in double as an unevaluated sum hi + lo,
 * within about 2^-61 of the exact value relative to it (2^-61.4 at most on
 * 2^21 floats against MPFR), which is rounded once to a float, as
 * src/math_exp.c rounds its sums. The functions use only double addition,
 * subtraction, multiplication and conversion, and integer operations, each
 * written out in the order it is done, and every source builds with
 * -ffp-contract=off, so that no multiply and add fuses on one arch and not
 * the other: x86_64 and aarch64 give the same bits. They read no FP flag
 * and set no errno, and assume the default FP environment, rounding to
 * nearest without flushing subnormals, as lightc never changes it. None of
 * them calls another, or a builtin, so neither compiler can turn this
 * file's own code into a call of a name it defines, which
 * tools/math-objects.sh checks.
 *
 * The method is table-driven, as P. T. P. Tang's "Table-lookup algorithms
 * for elementary functions and their error analysis" (Proceedings of the
 * 10th IEEE Symposium on Computer Arithmetic, 1991) describes it: x is
 * reduced to (k + f) 2pi/128, an integer k and f from -1/2 to 1/2, so
 * that r = f 2pi/128 is at most pi/128 in magnitude, and
 *
 *   sin x = sin(k 2pi/128) cos r + cos(k 2pi/128) sin r,
 *
 * with sin of the 128 angles in a table, and cos r and sin r by their
 * Taylor series, written as series in f. cos x is sin(x + pi/2), which is
 * k + 32 in the table. The reduction multiplies the float's integer
 * significand by the bits of 128/(2pi) in integers, as M. Payne and R.
 * Hanek, "Radian reduction for trigonometric functions" (SIGNUM Newsletter
 * 18(1), 1983), do, which is exact enough over the whole float range: k
 * mod 128 comes from the bits above the product's binary point, and f from
 * the 121 bits below it. Below 2^-6, x is its own reduced argument. The
 * constants were computed with Python's integers and fractions, pi by
 * Machin's formula at 1200 bits and sin of the angles by its series at the
 * same precision, and each rounded once; the series' coefficients are
 * (-1)^k/(2k)! and (-1)^k/(2k+1)!, times (2pi/128)^2k for the series in f,
 * rounded to double. tools/math-sweep.c's -r checks how each result
 * rounds.
 */

#include <lightc/math.h>

__extension__ typedef unsigned __int128 trig_wide;

/* The NaN with the bits `bits`, quiet. */
static inline float quiet_float(uint32_t bits) {
    return lc_float_from_bits(bits | 0x00400000u);
}

/*
 * hi + lo rounded to odd: the exact sum when it is a double, and otherwise
 * the one of the two doubles around it whose last bit is 1. `lo` is not
 * larger than `hi` in magnitude, or `hi` is 0, so s and the error of s
 * (Dekker's Fast2Sum) are exact. A double rounded to odd rounds to a float
 * as the exact sum would (S. Boldo and G. Melquiond, "Emulation of FMA and
 * correctly rounded sums: proved algorithms using rounding to odd", IEEE
 * Transactions on Computers 57(4), 2008). src/math_exp.c has the same.
 */
static inline double sum_to_odd(double hi, double lo) {
    double s = hi + lo;
    double error = (hi - s) + lo;
    uint64_t bits = lc_double_to_bits(s);
    uint64_t toward = (error > 0.0) == (s > 0.0) ? 1 : UINT64_MAX;
    uint64_t step = (uint64_t)(error != 0.0) & ~bits & 1;
    bits += toward & (0 - step);
    return lc_double_from_bits(bits);
}

/*
 * hi + lo, as sum_to_odd takes them, rounded once to a float. Its nearest
 * double, s, rounds to the float that the exact sum does unless s is a
 * halfway point between two floats, which has 0x10000000 in its 29 bits
 * below a float's last bit: only then is the sum rounded to odd. That
 * test is a normal float's, but the only results here below 2^-126, or
 * near it, are the sines of floats as small, which are those floats less
 * a part far too small to round them: so it holds for every result.
 */
static inline float round_sum(double hi, double lo) {
    double s = hi + lo;
    if (__builtin_expect((lc_double_to_bits(s) & 0x1fffffffu) == 0x10000000u, 0))
        return (float)sum_to_odd(hi, lo);
    return (float)s;
}

/*
 * For each i, sin(i 2pi/128), s, and the same times 2pi/128, q: each as hi,
 * rounded to 26 bits, so that its product with the 27 bits of a fraction's
 * hi is exact, and lo, the rest rounded, so that hi + lo is within 2^-79 of
 * it. The table is symmetric: the entry i + 64 is the entry i negated, bit
 * for bit, and the entries 0 and 64 are exactly 0.
 */
#define TRIG_N 128

typedef struct {
    double s_hi, s_lo, q_hi, q_lo;
} trig_entry;

static const trig_entry trig_table[TRIG_N] = {
    { 0.0, 0.0, 0.0, 0.0 },
    { 0x1.91f65fp-5, 0x1.0dd813e6ed42fp-33, 0x1.3bb3558p-9, -0x1.0e863636a5ebfp-36 },
    { 0x1.917a6cp-4, -0x1.eb25ea0f138c7p-31, 0x1.3b51fb8p-8, 0x1.44ff7bdde6974p-35 },
    { 0x1.2c8107p-3, -0x1.719ec5dd9ffebp-31, 0x1.d807d58p-8, -0x1.f8af4ccf4cc81p-35 },
    { 0x1.8f8b84p-3, -0x1.cb2cfaa4da337p-30, 0x1.39cd49p-7, -0x1.13fc1076dd23p-34 },
    { 0x1.f19f978p-3, 0x1.90af8d57a4222p-30, 0x1.86d51f8p-7, -0x1.c74723aac7088p-36 },
    { 0x1.294063p-2, -0x1.2a60fa574a369p-30, 0x1.d2ebec8p-7, 0x1.e7a9b4abe553bp-35 },
    { 0x1.58f9a78p-2, -0x1.2a701180f7eep-29, 0x1.0ef1618p-6, 0x1.30bca99604c8ap-33 },
    { 0x1.87de2a8p-2, -0x1.51569d2e59dbap-30, 0x1.33c5b4p-6, -0x1.19d93aae94595p-37 },
    { 0x1.b5d1008p-2, 0x1.e15cc02b66c59p-30, 0x1.57dc368p-6, 0x1.2352648e715d4p-33 },
    { 0x1.e2b5d38p-2, 0x1.bd8ec78362475p-36, 0x1.7b1ea8p-6, -0x1.06fb40815c4ep-35 },
    { 0x1.0738798p-1, 0x1.22ffed9697fafp-29, 0x1.9d7749p-6, 0x1.f65baa4a080b1p-34 },
    { 0x1.1c73b38p-1, 0x1.ae68c86c9774ap-29, 0x1.bed0eb8p-6, -0x1.4b67d1a9073b7p-35 },
    { 0x1.30ff8p-1, -0x1.8f47e58f7e631p-28, 0x1.df16fd8p-6, 0x1.812ee204b4bd8p-34 },
    { 0x1.44cf328p-1, -0x1.7b7114f3fc4afp-28, 0x1.fe3598p-6, 0x1.6b732e194646dp-34 },
    { 0x1.57d6938p-1, -0x1.b989b02eae413p-28, 0x1.0e0cc5p-5, -0x1.15c255dca518dp-32 },
    { 0x1.6a09e68p-1, -0x1.80c4336f74d05p-29, 0x1.1c58318p-5, 0x1.6eb17214edf1fp-32 },
    { 0x1.7b5df2p-1, 0x1.3557d76f0ac85p-28, 0x1.29f4418p-5, 0x1.fcfad8db8806ap-33 },
    { 0x1.8bc8068p-1, 0x1.8a8ba05a743dap-28, 0x1.36d89p-5, -0x1.b25d11b0c9aa7p-36 },
    { 0x1.9b3e048p-1, -0x1.8f17e98771434p-34, 0x1.42fd298p-5, -0x1.e967a1e0c7a5dp-33 },
    { 0x1.a9b6628p-1, 0x1.0ea1a3033ec62p-29, 0x1.4e5a908p-5, 0x1.33d9a63185ca3p-32 },
    { 0x1.b728348p-1, -0x1.7348e1378d3e6p-28, 0x1.58e9c38p-5, -0x1.4138646fdf755p-36 },
    { 0x1.c38b2fp-1, 0x1.80bdb0d23e9d1p-29, 0x1.62a43fp-5, -0x1.dee9628af9b15p-32 },
    { 0x1.ced7af8p-1, -0x1.e19c46879edafp-28, 0x1.6b84028p-5, 0x1.0994cd08dee82p-34 },
    { 0x1.d906bdp-1, -0x1.9ae573aea067cp-30, 0x1.7383958p-5, 0x1.da71a1c33280ep-32 },
    { 0x1.e212108p-1, -0x1.84bc8da0298eep-28, 0x1.7a9e098p-5, 0x1.1fde142724d58p-33 },
    { 0x1.e9f4158p-1, -0x1.39d225a27d387p-29, 0x1.80cefc8p-5, 0x1.f033d452cca88p-34 },
    { 0x1.f0a7ef8p-1, 0x1.c9186b952c7aep-28, 0x1.86129dp-5, 0x1.c7acc6d5a9dd5p-32 },
    { 0x1.f6297dp-1, -0x1.1469faa77a357p-34, 0x1.8a65ac8p-5, -0x1.f7aa0723f0712p-34 },
    { 0x1.fa7558p-1, -0x1.eeb5d2bd05465p-30, 0x1.8dc57f8p-5, -0x1.69e22396c511bp-34 },
    { 0x1.fd88dap-1, 0x1.e89292cf04139p-28, 0x1.9030018p-5, 0x1.fe79ff7a620eep-35 },
    { 0x1.ff621ep-1, 0x1.bcb6bef1d421fp-28, 0x1.91a3b5p-5, 0x1.b6ba059bb3a04p-32 },
    { 0x1p+0, 0.0, 0x1.921fb58p-5, -0x1.dde973dcb3b3ap-32 },
    { 0x1.ff621ep-1, 0x1.bcb6bef1d421fp-28, 0x1.91a3b5p-5, 0x1.b6ba059bb3a04p-32 },
    { 0x1.fd88dap-1, 0x1.e89292cf04139p-28, 0x1.9030018p-5, 0x1.fe79ff7a620eep-35 },
    { 0x1.fa7558p-1, -0x1.eeb5d2bd05465p-30, 0x1.8dc57f8p-5, -0x1.69e22396c511bp-34 },
    { 0x1.f6297dp-1, -0x1.1469faa77a357p-34, 0x1.8a65ac8p-5, -0x1.f7aa0723f0712p-34 },
    { 0x1.f0a7ef8p-1, 0x1.c9186b952c7aep-28, 0x1.86129dp-5, 0x1.c7acc6d5a9dd5p-32 },
    { 0x1.e9f4158p-1, -0x1.39d225a27d387p-29, 0x1.80cefc8p-5, 0x1.f033d452cca88p-34 },
    { 0x1.e212108p-1, -0x1.84bc8da0298eep-28, 0x1.7a9e098p-5, 0x1.1fde142724d58p-33 },
    { 0x1.d906bdp-1, -0x1.9ae573aea067cp-30, 0x1.7383958p-5, 0x1.da71a1c33280ep-32 },
    { 0x1.ced7af8p-1, -0x1.e19c46879edafp-28, 0x1.6b84028p-5, 0x1.0994cd08dee82p-34 },
    { 0x1.c38b2fp-1, 0x1.80bdb0d23e9d1p-29, 0x1.62a43fp-5, -0x1.dee9628af9b15p-32 },
    { 0x1.b728348p-1, -0x1.7348e1378d3e6p-28, 0x1.58e9c38p-5, -0x1.4138646fdf755p-36 },
    { 0x1.a9b6628p-1, 0x1.0ea1a3033ec62p-29, 0x1.4e5a908p-5, 0x1.33d9a63185ca3p-32 },
    { 0x1.9b3e048p-1, -0x1.8f17e98771434p-34, 0x1.42fd298p-5, -0x1.e967a1e0c7a5dp-33 },
    { 0x1.8bc8068p-1, 0x1.8a8ba05a743dap-28, 0x1.36d89p-5, -0x1.b25d11b0c9aa7p-36 },
    { 0x1.7b5df2p-1, 0x1.3557d76f0ac85p-28, 0x1.29f4418p-5, 0x1.fcfad8db8806ap-33 },
    { 0x1.6a09e68p-1, -0x1.80c4336f74d05p-29, 0x1.1c58318p-5, 0x1.6eb17214edf1fp-32 },
    { 0x1.57d6938p-1, -0x1.b989b02eae413p-28, 0x1.0e0cc5p-5, -0x1.15c255dca518dp-32 },
    { 0x1.44cf328p-1, -0x1.7b7114f3fc4afp-28, 0x1.fe3598p-6, 0x1.6b732e194646dp-34 },
    { 0x1.30ff8p-1, -0x1.8f47e58f7e631p-28, 0x1.df16fd8p-6, 0x1.812ee204b4bd8p-34 },
    { 0x1.1c73b38p-1, 0x1.ae68c86c9774ap-29, 0x1.bed0eb8p-6, -0x1.4b67d1a9073b7p-35 },
    { 0x1.0738798p-1, 0x1.22ffed9697fafp-29, 0x1.9d7749p-6, 0x1.f65baa4a080b1p-34 },
    { 0x1.e2b5d38p-2, 0x1.bd8ec78362475p-36, 0x1.7b1ea8p-6, -0x1.06fb40815c4ep-35 },
    { 0x1.b5d1008p-2, 0x1.e15cc02b66c59p-30, 0x1.57dc368p-6, 0x1.2352648e715d4p-33 },
    { 0x1.87de2a8p-2, -0x1.51569d2e59dbap-30, 0x1.33c5b4p-6, -0x1.19d93aae94595p-37 },
    { 0x1.58f9a78p-2, -0x1.2a701180f7eep-29, 0x1.0ef1618p-6, 0x1.30bca99604c8ap-33 },
    { 0x1.294063p-2, -0x1.2a60fa574a369p-30, 0x1.d2ebec8p-7, 0x1.e7a9b4abe553bp-35 },
    { 0x1.f19f978p-3, 0x1.90af8d57a4222p-30, 0x1.86d51f8p-7, -0x1.c74723aac7088p-36 },
    { 0x1.8f8b84p-3, -0x1.cb2cfaa4da337p-30, 0x1.39cd49p-7, -0x1.13fc1076dd23p-34 },
    { 0x1.2c8107p-3, -0x1.719ec5dd9ffebp-31, 0x1.d807d58p-8, -0x1.f8af4ccf4cc81p-35 },
    { 0x1.917a6cp-4, -0x1.eb25ea0f138c7p-31, 0x1.3b51fb8p-8, 0x1.44ff7bdde6974p-35 },
    { 0x1.91f65fp-5, 0x1.0dd813e6ed42fp-33, 0x1.3bb3558p-9, -0x1.0e863636a5ebfp-36 },
    { 0.0, 0.0, 0.0, 0.0 },
    { -0x1.91f65fp-5, -0x1.0dd813e6ed42fp-33, -0x1.3bb3558p-9, 0x1.0e863636a5ebfp-36 },
    { -0x1.917a6cp-4, 0x1.eb25ea0f138c7p-31, -0x1.3b51fb8p-8, -0x1.44ff7bdde6974p-35 },
    { -0x1.2c8107p-3, 0x1.719ec5dd9ffebp-31, -0x1.d807d58p-8, 0x1.f8af4ccf4cc81p-35 },
    { -0x1.8f8b84p-3, 0x1.cb2cfaa4da337p-30, -0x1.39cd49p-7, 0x1.13fc1076dd23p-34 },
    { -0x1.f19f978p-3, -0x1.90af8d57a4222p-30, -0x1.86d51f8p-7, 0x1.c74723aac7088p-36 },
    { -0x1.294063p-2, 0x1.2a60fa574a369p-30, -0x1.d2ebec8p-7, -0x1.e7a9b4abe553bp-35 },
    { -0x1.58f9a78p-2, 0x1.2a701180f7eep-29, -0x1.0ef1618p-6, -0x1.30bca99604c8ap-33 },
    { -0x1.87de2a8p-2, 0x1.51569d2e59dbap-30, -0x1.33c5b4p-6, 0x1.19d93aae94595p-37 },
    { -0x1.b5d1008p-2, -0x1.e15cc02b66c59p-30, -0x1.57dc368p-6, -0x1.2352648e715d4p-33 },
    { -0x1.e2b5d38p-2, -0x1.bd8ec78362475p-36, -0x1.7b1ea8p-6, 0x1.06fb40815c4ep-35 },
    { -0x1.0738798p-1, -0x1.22ffed9697fafp-29, -0x1.9d7749p-6, -0x1.f65baa4a080b1p-34 },
    { -0x1.1c73b38p-1, -0x1.ae68c86c9774ap-29, -0x1.bed0eb8p-6, 0x1.4b67d1a9073b7p-35 },
    { -0x1.30ff8p-1, 0x1.8f47e58f7e631p-28, -0x1.df16fd8p-6, -0x1.812ee204b4bd8p-34 },
    { -0x1.44cf328p-1, 0x1.7b7114f3fc4afp-28, -0x1.fe3598p-6, -0x1.6b732e194646dp-34 },
    { -0x1.57d6938p-1, 0x1.b989b02eae413p-28, -0x1.0e0cc5p-5, 0x1.15c255dca518dp-32 },
    { -0x1.6a09e68p-1, 0x1.80c4336f74d05p-29, -0x1.1c58318p-5, -0x1.6eb17214edf1fp-32 },
    { -0x1.7b5df2p-1, -0x1.3557d76f0ac85p-28, -0x1.29f4418p-5, -0x1.fcfad8db8806ap-33 },
    { -0x1.8bc8068p-1, -0x1.8a8ba05a743dap-28, -0x1.36d89p-5, 0x1.b25d11b0c9aa7p-36 },
    { -0x1.9b3e048p-1, 0x1.8f17e98771434p-34, -0x1.42fd298p-5, 0x1.e967a1e0c7a5dp-33 },
    { -0x1.a9b6628p-1, -0x1.0ea1a3033ec62p-29, -0x1.4e5a908p-5, -0x1.33d9a63185ca3p-32 },
    { -0x1.b728348p-1, 0x1.7348e1378d3e6p-28, -0x1.58e9c38p-5, 0x1.4138646fdf755p-36 },
    { -0x1.c38b2fp-1, -0x1.80bdb0d23e9d1p-29, -0x1.62a43fp-5, 0x1.dee9628af9b15p-32 },
    { -0x1.ced7af8p-1, 0x1.e19c46879edafp-28, -0x1.6b84028p-5, -0x1.0994cd08dee82p-34 },
    { -0x1.d906bdp-1, 0x1.9ae573aea067cp-30, -0x1.7383958p-5, -0x1.da71a1c33280ep-32 },
    { -0x1.e212108p-1, 0x1.84bc8da0298eep-28, -0x1.7a9e098p-5, -0x1.1fde142724d58p-33 },
    { -0x1.e9f4158p-1, 0x1.39d225a27d387p-29, -0x1.80cefc8p-5, -0x1.f033d452cca88p-34 },
    { -0x1.f0a7ef8p-1, -0x1.c9186b952c7aep-28, -0x1.86129dp-5, -0x1.c7acc6d5a9dd5p-32 },
    { -0x1.f6297dp-1, 0x1.1469faa77a357p-34, -0x1.8a65ac8p-5, 0x1.f7aa0723f0712p-34 },
    { -0x1.fa7558p-1, 0x1.eeb5d2bd05465p-30, -0x1.8dc57f8p-5, 0x1.69e22396c511bp-34 },
    { -0x1.fd88dap-1, -0x1.e89292cf04139p-28, -0x1.9030018p-5, -0x1.fe79ff7a620eep-35 },
    { -0x1.ff621ep-1, -0x1.bcb6bef1d421fp-28, -0x1.91a3b5p-5, -0x1.b6ba059bb3a04p-32 },
    { -0x1p+0, 0.0, -0x1.921fb58p-5, 0x1.dde973dcb3b3ap-32 },
    { -0x1.ff621ep-1, -0x1.bcb6bef1d421fp-28, -0x1.91a3b5p-5, -0x1.b6ba059bb3a04p-32 },
    { -0x1.fd88dap-1, -0x1.e89292cf04139p-28, -0x1.9030018p-5, -0x1.fe79ff7a620eep-35 },
    { -0x1.fa7558p-1, 0x1.eeb5d2bd05465p-30, -0x1.8dc57f8p-5, 0x1.69e22396c511bp-34 },
    { -0x1.f6297dp-1, 0x1.1469faa77a357p-34, -0x1.8a65ac8p-5, 0x1.f7aa0723f0712p-34 },
    { -0x1.f0a7ef8p-1, -0x1.c9186b952c7aep-28, -0x1.86129dp-5, -0x1.c7acc6d5a9dd5p-32 },
    { -0x1.e9f4158p-1, 0x1.39d225a27d387p-29, -0x1.80cefc8p-5, -0x1.f033d452cca88p-34 },
    { -0x1.e212108p-1, 0x1.84bc8da0298eep-28, -0x1.7a9e098p-5, -0x1.1fde142724d58p-33 },
    { -0x1.d906bdp-1, 0x1.9ae573aea067cp-30, -0x1.7383958p-5, -0x1.da71a1c33280ep-32 },
    { -0x1.ced7af8p-1, 0x1.e19c46879edafp-28, -0x1.6b84028p-5, -0x1.0994cd08dee82p-34 },
    { -0x1.c38b2fp-1, -0x1.80bdb0d23e9d1p-29, -0x1.62a43fp-5, 0x1.dee9628af9b15p-32 },
    { -0x1.b728348p-1, 0x1.7348e1378d3e6p-28, -0x1.58e9c38p-5, 0x1.4138646fdf755p-36 },
    { -0x1.a9b6628p-1, -0x1.0ea1a3033ec62p-29, -0x1.4e5a908p-5, -0x1.33d9a63185ca3p-32 },
    { -0x1.9b3e048p-1, 0x1.8f17e98771434p-34, -0x1.42fd298p-5, 0x1.e967a1e0c7a5dp-33 },
    { -0x1.8bc8068p-1, -0x1.8a8ba05a743dap-28, -0x1.36d89p-5, 0x1.b25d11b0c9aa7p-36 },
    { -0x1.7b5df2p-1, -0x1.3557d76f0ac85p-28, -0x1.29f4418p-5, -0x1.fcfad8db8806ap-33 },
    { -0x1.6a09e68p-1, 0x1.80c4336f74d05p-29, -0x1.1c58318p-5, -0x1.6eb17214edf1fp-32 },
    { -0x1.57d6938p-1, 0x1.b989b02eae413p-28, -0x1.0e0cc5p-5, 0x1.15c255dca518dp-32 },
    { -0x1.44cf328p-1, 0x1.7b7114f3fc4afp-28, -0x1.fe3598p-6, -0x1.6b732e194646dp-34 },
    { -0x1.30ff8p-1, 0x1.8f47e58f7e631p-28, -0x1.df16fd8p-6, -0x1.812ee204b4bd8p-34 },
    { -0x1.1c73b38p-1, -0x1.ae68c86c9774ap-29, -0x1.bed0eb8p-6, 0x1.4b67d1a9073b7p-35 },
    { -0x1.0738798p-1, -0x1.22ffed9697fafp-29, -0x1.9d7749p-6, -0x1.f65baa4a080b1p-34 },
    { -0x1.e2b5d38p-2, -0x1.bd8ec78362475p-36, -0x1.7b1ea8p-6, 0x1.06fb40815c4ep-35 },
    { -0x1.b5d1008p-2, -0x1.e15cc02b66c59p-30, -0x1.57dc368p-6, -0x1.2352648e715d4p-33 },
    { -0x1.87de2a8p-2, 0x1.51569d2e59dbap-30, -0x1.33c5b4p-6, 0x1.19d93aae94595p-37 },
    { -0x1.58f9a78p-2, 0x1.2a701180f7eep-29, -0x1.0ef1618p-6, -0x1.30bca99604c8ap-33 },
    { -0x1.294063p-2, 0x1.2a60fa574a369p-30, -0x1.d2ebec8p-7, -0x1.e7a9b4abe553bp-35 },
    { -0x1.f19f978p-3, -0x1.90af8d57a4222p-30, -0x1.86d51f8p-7, 0x1.c74723aac7088p-36 },
    { -0x1.8f8b84p-3, 0x1.cb2cfaa4da337p-30, -0x1.39cd49p-7, 0x1.13fc1076dd23p-34 },
    { -0x1.2c8107p-3, 0x1.719ec5dd9ffebp-31, -0x1.d807d58p-8, 0x1.f8af4ccf4cc81p-35 },
    { -0x1.917a6cp-4, 0x1.eb25ea0f138c7p-31, -0x1.3b51fb8p-8, -0x1.44ff7bdde6974p-35 },
    { -0x1.91f65fp-5, -0x1.0dd813e6ed42fp-33, -0x1.3bb3558p-9, 0x1.0e863636a5ebfp-36 },
};

/* --- Reduction --- */

/*
 * x reduced: x = (k + f) 2pi/128, with k taken mod 128 and f = hi + lo from
 * -1/2 to 1/2. hi has at most 27 significant bits, so that its product with
 * a table entry's hi is exact, and lo is the rest, within 2^-70 of f
 * relative to it.
 */
typedef struct {
    double   hi, lo;
    uint32_t k;
} trig_reduced;

/*
 * 128/(2pi), D, by windows of 128 bits, one per exponent.
 *
 * A float x of at least 2^-6 is m 2^e, m its 24-bit integer significand
 * and e from -29 to 104, and x/(2pi/128) = m 2^e D. Only that mod 128
 * matters, and a bit of D whose weight times 2^e is 2^7 or more adds a
 * multiple of 128 to it, as m is an integer; so the window of e, V, is the
 * 128 bits of D * 2^(e + 121) below 2^128, and m V mod 2^128 is x/(2pi/128)
 * mod 128 in fixed point, with its binary point at bit 121. The bits of D
 * below V are left out, which is at most m units of 2^-121: the fraction is
 * within 2^-97 of the exact one. The smallest fraction of any float of the
 * range is 2^-29.9, at 0x1.f37c8ap+90, and where the result is nearest 0,
 * k a multiple of 32, 2^-24.9, at 0x1.f37c8ap+95, as a scan of every float
 * with 192 bits of D finds: so the fraction is within 2^-67 of itself, and
 * within 2^-72 where the result is small. tests/data/math_trig_cases.h
 * has the floats nearest a multiple of pi/2. The entry of e is that of the
 * float's exponent field less 121, each as its low word and its high one.
 */
typedef struct {
    uint64_t lo, hi;
} trig_window;

static const trig_window trig_windows[134] = {
    { 0x9c882a53f84eafa3u, 0x0000000145f306dcu }, { 0x391054a7f09d5f47u, 0x000000028be60db9u },
    { 0x7220a94fe13abe8fu, 0x0000000517cc1b72u }, { 0xe441529fc2757d1fu, 0x0000000a2f9836e4u },
    { 0xc882a53f84eafa3eu, 0x000000145f306dc9u }, { 0x91054a7f09d5f47du, 0x00000028be60db93u },
    { 0x220a94fe13abe8fau, 0x000000517cc1b727u }, { 0x441529fc2757d1f5u, 0x000000a2f9836e4eu },
    { 0x882a53f84eafa3eau, 0x00000145f306dc9cu }, { 0x1054a7f09d5f47d4u, 0x0000028be60db939u },
    { 0x20a94fe13abe8fa9u, 0x00000517cc1b7272u }, { 0x41529fc2757d1f53u, 0x00000a2f9836e4e4u },
    { 0x82a53f84eafa3ea6u, 0x0000145f306dc9c8u }, { 0x054a7f09d5f47d4du, 0x000028be60db9391u },
    { 0x0a94fe13abe8fa9au, 0x0000517cc1b72722u }, { 0x1529fc2757d1f534u, 0x0000a2f9836e4e44u },
    { 0x2a53f84eafa3ea69u, 0x000145f306dc9c88u }, { 0x54a7f09d5f47d4d3u, 0x00028be60db93910u },
    { 0xa94fe13abe8fa9a6u, 0x000517cc1b727220u }, { 0x529fc2757d1f534du, 0x000a2f9836e4e441u },
    { 0xa53f84eafa3ea69bu, 0x00145f306dc9c882u }, { 0x4a7f09d5f47d4d37u, 0x0028be60db939105u },
    { 0x94fe13abe8fa9a6eu, 0x00517cc1b727220au }, { 0x29fc2757d1f534ddu, 0x00a2f9836e4e4415u },
    { 0x53f84eafa3ea69bbu, 0x0145f306dc9c882au }, { 0xa7f09d5f47d4d377u, 0x028be60db9391054u },
    { 0x4fe13abe8fa9a6eeu, 0x0517cc1b727220a9u }, { 0x9fc2757d1f534ddcu, 0x0a2f9836e4e44152u },
    { 0x3f84eafa3ea69bb8u, 0x145f306dc9c882a5u }, { 0x7f09d5f47d4d3770u, 0x28be60db9391054au },
    { 0xfe13abe8fa9a6ee0u, 0x517cc1b727220a94u }, { 0xfc2757d1f534ddc0u, 0xa2f9836e4e441529u },
    { 0xf84eafa3ea69bb81u, 0x45f306dc9c882a53u }, { 0xf09d5f47d4d37703u, 0x8be60db9391054a7u },
    { 0xe13abe8fa9a6ee06u, 0x17cc1b727220a94fu }, { 0xc2757d1f534ddc0du, 0x2f9836e4e441529fu },
    { 0x84eafa3ea69bb81bu, 0x5f306dc9c882a53fu }, { 0x09d5f47d4d377036u, 0xbe60db9391054a7fu },
    { 0x13abe8fa9a6ee06du, 0x7cc1b727220a94feu }, { 0x2757d1f534ddc0dbu, 0xf9836e4e441529fcu },
    { 0x4eafa3ea69bb81b6u, 0xf306dc9c882a53f8u }, { 0x9d5f47d4d377036du, 0xe60db9391054a7f0u },
    { 0x3abe8fa9a6ee06dbu, 0xcc1b727220a94fe1u }, { 0x757d1f534ddc0db6u, 0x9836e4e441529fc2u },
    { 0xeafa3ea69bb81b6cu, 0x306dc9c882a53f84u }, { 0xd5f47d4d377036d8u, 0x60db9391054a7f09u },
    { 0xabe8fa9a6ee06db1u, 0xc1b727220a94fe13u }, { 0x57d1f534ddc0db62u, 0x836e4e441529fc27u },
    { 0xafa3ea69bb81b6c5u, 0x06dc9c882a53f84eu }, { 0x5f47d4d377036d8au, 0x0db9391054a7f09du },
    { 0xbe8fa9a6ee06db14u, 0x1b727220a94fe13au }, { 0x7d1f534ddc0db629u, 0x36e4e441529fc275u },
    { 0xfa3ea69bb81b6c52u, 0x6dc9c882a53f84eau }, { 0xf47d4d377036d8a5u, 0xdb9391054a7f09d5u },
    { 0xe8fa9a6ee06db14au, 0xb727220a94fe13abu }, { 0xd1f534ddc0db6295u, 0x6e4e441529fc2757u },
    { 0xa3ea69bb81b6c52bu, 0xdc9c882a53f84eafu }, { 0x47d4d377036d8a56u, 0xb9391054a7f09d5fu },
    { 0x8fa9a6ee06db14acu, 0x727220a94fe13abeu }, { 0x1f534ddc0db62959u, 0xe4e441529fc2757du },
    { 0x3ea69bb81b6c52b3u, 0xc9c882a53f84eafau }, { 0x7d4d377036d8a566u, 0x9391054a7f09d5f4u },
    { 0xfa9a6ee06db14accu, 0x27220a94fe13abe8u }, { 0xf534ddc0db629599u, 0x4e441529fc2757d1u },
    { 0xea69bb81b6c52b32u, 0x9c882a53f84eafa3u }, { 0xd4d377036d8a5664u, 0x391054a7f09d5f47u },
    { 0xa9a6ee06db14acc9u, 0x7220a94fe13abe8fu }, { 0x534ddc0db6295993u, 0xe441529fc2757d1fu },
    { 0xa69bb81b6c52b327u, 0xc882a53f84eafa3eu }, { 0x4d377036d8a5664fu, 0x91054a7f09d5f47du },
    { 0x9a6ee06db14acc9eu, 0x220a94fe13abe8fau }, { 0x34ddc0db6295993cu, 0x441529fc2757d1f5u },
    { 0x69bb81b6c52b3278u, 0x882a53f84eafa3eau }, { 0xd377036d8a5664f1u, 0x1054a7f09d5f47d4u },
    { 0xa6ee06db14acc9e2u, 0x20a94fe13abe8fa9u }, { 0x4ddc0db6295993c4u, 0x41529fc2757d1f53u },
    { 0x9bb81b6c52b32788u, 0x82a53f84eafa3ea6u }, { 0x377036d8a5664f10u, 0x054a7f09d5f47d4du },
    { 0x6ee06db14acc9e21u, 0x0a94fe13abe8fa9au }, { 0xddc0db6295993c43u, 0x1529fc2757d1f534u },
    { 0xbb81b6c52b327887u, 0x2a53f84eafa3ea69u }, { 0x77036d8a5664f10eu, 0x54a7f09d5f47d4d3u },
    { 0xee06db14acc9e21cu, 0xa94fe13abe8fa9a6u }, { 0xdc0db6295993c439u, 0x529fc2757d1f534du },
    { 0xb81b6c52b3278872u, 0xa53f84eafa3ea69bu }, { 0x7036d8a5664f10e4u, 0x4a7f09d5f47d4d37u },
    { 0xe06db14acc9e21c8u, 0x94fe13abe8fa9a6eu }, { 0xc0db6295993c4390u, 0x29fc2757d1f534ddu },
    { 0x81b6c52b32788720u, 0x53f84eafa3ea69bbu }, { 0x036d8a5664f10e41u, 0xa7f09d5f47d4d377u },
    { 0x06db14acc9e21c82u, 0x4fe13abe8fa9a6eeu }, { 0x0db6295993c43904u, 0x9fc2757d1f534ddcu },
    { 0x1b6c52b327887208u, 0x3f84eafa3ea69bb8u }, { 0x36d8a5664f10e410u, 0x7f09d5f47d4d3770u },
    { 0x6db14acc9e21c820u, 0xfe13abe8fa9a6ee0u }, { 0xdb6295993c439041u, 0xfc2757d1f534ddc0u },
    { 0xb6c52b3278872083u, 0xf84eafa3ea69bb81u }, { 0x6d8a5664f10e4107u, 0xf09d5f47d4d37703u },
    { 0xdb14acc9e21c820fu, 0xe13abe8fa9a6ee06u }, { 0xb6295993c439041fu, 0xc2757d1f534ddc0du },
    { 0x6c52b3278872083fu, 0x84eafa3ea69bb81bu }, { 0xd8a5664f10e4107fu, 0x09d5f47d4d377036u },
    { 0xb14acc9e21c820ffu, 0x13abe8fa9a6ee06du }, { 0x6295993c439041feu, 0x2757d1f534ddc0dbu },
    { 0xc52b3278872083fcu, 0x4eafa3ea69bb81b6u }, { 0x8a5664f10e4107f9u, 0x9d5f47d4d377036du },
    { 0x14acc9e21c820ff2u, 0x3abe8fa9a6ee06dbu }, { 0x295993c439041fe5u, 0x757d1f534ddc0db6u },
    { 0x52b3278872083fcau, 0xeafa3ea69bb81b6cu }, { 0xa5664f10e4107f94u, 0xd5f47d4d377036d8u },
    { 0x4acc9e21c820ff28u, 0xabe8fa9a6ee06db1u }, { 0x95993c439041fe51u, 0x57d1f534ddc0db62u },
    { 0x2b3278872083fca2u, 0xafa3ea69bb81b6c5u }, { 0x5664f10e4107f945u, 0x5f47d4d377036d8au },
    { 0xacc9e21c820ff28bu, 0xbe8fa9a6ee06db14u }, { 0x5993c439041fe516u, 0x7d1f534ddc0db629u },
    { 0xb3278872083fca2cu, 0xfa3ea69bb81b6c52u }, { 0x664f10e4107f9458u, 0xf47d4d377036d8a5u },
    { 0xcc9e21c820ff28b1u, 0xe8fa9a6ee06db14au }, { 0x993c439041fe5163u, 0xd1f534ddc0db6295u },
    { 0x3278872083fca2c7u, 0xa3ea69bb81b6c52bu }, { 0x64f10e4107f9458eu, 0x47d4d377036d8a56u },
    { 0xc9e21c820ff28b1du, 0x8fa9a6ee06db14acu }, { 0x93c439041fe5163au, 0x1f534ddc0db62959u },
    { 0x278872083fca2c75u, 0x3ea69bb81b6c52b3u }, { 0x4f10e4107f9458eau, 0x7d4d377036d8a566u },
    { 0x9e21c820ff28b1d5u, 0xfa9a6ee06db14accu }, { 0x3c439041fe5163abu, 0xf534ddc0db629599u },
    { 0x78872083fca2c757u, 0xea69bb81b6c52b32u }, { 0xf10e4107f9458eafu, 0xd4d377036d8a5664u },
    { 0xe21c820ff28b1d5eu, 0xa9a6ee06db14acc9u }, { 0xc439041fe5163abdu, 0x534ddc0db6295993u },
    { 0x8872083fca2c757bu, 0xa69bb81b6c52b327u }, { 0x10e4107f9458eaf7u, 0x4d377036d8a5664fu },
};

/*
 * The fraction f of a reduction as two doubles, when |f| is below 2^-10:
 * |f| normalized, so that hi is its first 27 bits and lo the 53 after
 * them, which keeps lo within 2^-79 of f relative to it. f is the signed
 * 128-bit number of words f_hi64 and f_lo64, times 2^-128.
 */
[[gnu::noinline, gnu::cold]]
static trig_reduced trig_small_fraction(uint64_t f_hi64, uint64_t f_lo64, uint32_t k) {
    /* |f| * 2^128, the two's complement negated when f is negative. Every
     * shift here is of one word, as GCC at -Os calls libgcc's __ashlti3 for
     * a variable shift of two. */
    uint64_t negative = f_hi64 >> 63, flip = 0 - negative;
    uint64_t a_lo = (f_lo64 ^ flip) + negative;
    uint64_t a_hi = (f_hi64 ^ flip) + (negative & (a_lo == 0));
    /* Normalized: the top 1 moved to bit 127, lz the shift. */
    int lz = 0;
    if (a_hi == 0) {
        a_hi = a_lo;
        a_lo = 0;
        lz = 64;
    }
    int top = __builtin_clzll(a_hi | 1);
    lz += top;
    a_hi = (a_hi << top) | ((a_lo >> 1) >> (63 - top));
    a_lo <<= top;
    int64_t hi_bits = (int64_t)(a_hi >> 37);                                        /* 27 bits */
    int64_t lo_bits = (int64_t)(((a_hi & 0x0000001fffffffffu) << 16) | (a_lo >> 48));  /* 53 bits */
    double scale = lc_double_from_bits(((uint64_t)(1023 - 27 - lz) << 52) | (negative << 63));
    trig_reduced z;
    z.hi = (double)hi_bits * scale;
    z.lo = (double)lo_bits * (scale * 0x1p-53);
    z.k = k;
    return z;
}

/*
 * The reduction of a finite float of at least 2^-6, of magnitude bits
 * `magnitude`: the product above gives k, rounded to nearest, and the
 * fraction f as a 128-bit signed fixed-point number. When |f| is 2^-10 or
 * more, as it is for all but about 1 float in 500, its first 64 bits are
 * cut at bit 37: hi is the signed integer above, of 27 bits, and lo the 37
 * below and 16 more, a non-negative integer of 53 bits, each exact as a
 * double and scaled by a power of 2, which leaves lo within 2^-80 of f, so
 * 2^-70 of it. A smaller |f| is normalized first.
 */
static inline trig_reduced trig_reduce(uint32_t magnitude) {
    uint64_t m = (magnitude & 0x007fffffu) | 0x00800000u;
    const trig_window *v = &trig_windows[(magnitude >> 23) - 121];
    trig_wide product = (trig_wide)m * v->lo;
    uint64_t p_hi = (uint64_t)(product >> 64) + m * v->hi;
    uint64_t p_lo = (uint64_t)product;
    /* f * 2^128, the bits below the binary point, as a signed number: it
     * is negative, and k one more, when the fraction is 1/2 or more. */
    uint64_t f_hi64 = (p_hi << 7) | (p_lo >> 57);
    uint64_t f_lo64 = p_lo << 7;
    uint32_t k = (uint32_t)(p_hi >> 57) + (uint32_t)(f_hi64 >> 63);
    if (__builtin_expect(((f_hi64 + 0x0040000000000000u) >> 55) == 0, 0))   /* |f| below 2^-10 */
        return trig_small_fraction(f_hi64, f_lo64, k);
    /* f_hi64 shifted right by 37 with its sign, which C leaves to the
     * compiler for a negative int64_t: the unsigned shift, less 2^27 when
     * the sign bit was set. */
    int64_t hi_bits = (int64_t)(f_hi64 >> 37) - (int64_t)((f_hi64 >> 63) << 27);
    int64_t lo_bits = (int64_t)(((f_hi64 & 0x0000001fffffffffu) << 16) | (f_lo64 >> 48));
    trig_reduced z;
    z.hi = (double)hi_bits * 0x1p-27;
    z.lo = (double)lo_bits * 0x1p-80;
    z.k = k;
    return z;
}

/* --- The series and the sum --- */

/*
 * With Q = 2pi/128 and r = Q f, the reduced argument in radians, |r| at
 * most pi/128: cos r - 1, and (sin r - r)/Q, as series in f, the Taylor
 * series of cos and sin through r^8 and r^9, whose coefficients are
 * (-1)^k Q^2k/(2k)! and (-1)^k Q^2k/(2k + 1)!, rounded. Their truncation
 * errors are below 2^-75 of 1 and 2^-78 of f. They are computed from f,
 * the double nearest hi + lo, whose error of 2^-53 of f makes one of about
 * 2^-64 of the result in each.
 */
typedef struct {
    double c, s;
} trig_series;

static inline trig_series trig_series_of(double f) {
    double f2 = f * f, f4 = f2 * f2;
    double c = f2 * ((-0x1.3bd3cc9be45dep-10 + f2 * 0x1.03c1f081b5ac4p-22)
                     + f4 * (-0x1.55d3c7e3cbffap-36 + f2 * 0x1.e1f506891babbp-51));
    double s = (f * f2) * ((-0x1.a51a6625307d3p-12 + f2 * 0x1.9f9cb402bc46cp-25)
                           + f4 * (-0x1.86a8e4720db67p-39 + f2 * 0x1.ac6805cf350a6p-54));
    trig_series p;
    p.c = c;
    p.s = s;
    return p;
}

/*
 * cos r - 1 and sin r - r for |r| below 2^-6, the same Taylor series as
 * series in r itself, with the coefficients (-1)^k/(2k)! and
 * (-1)^k/(2k + 1)! rounded to double: for a float that small, which is its
 * own reduced argument.
 */
static inline trig_series trig_small_series(double r) {
    double r2 = r * r, r4 = r2 * r2;
    double c = r2 * ((-0x1p-1 + r2 * 0x1.5555555555555p-5)
                     + r4 * (-0x1.6c16c16c16c17p-10 + r2 * 0x1.a01a01a01a01ap-16));
    double s = (r * r2) * ((-0x1.5555555555555p-3 + r2 * 0x1.1111111111111p-7)
                           + r4 * (-0x1.a01a01a01a01ap-13 + r2 * 0x1.71de3a556c734p-19));
    trig_series p;
    p.c = c;
    p.s = s;
    return p;
}

/*
 * a cos r + b sin r, rounded once to a float, for a and b two entries' s,
 * so that b's q is b Q, and f = hi + lo:
 *
 *   a hi + bq hi f hi + (a lo + bq hi f lo + bq lo f + a (cos r - 1) + bq (sin r - r)/Q),
 *
 * with a and bq rounded to double in the last two products. bq's hi times
 * f's hi is exact, of 26 and 27 bits. a's hi is 0, or larger than that
 * product, which is at most pi/128, as every other entry is at least
 * sin(2pi/128): so the sum of the two splits exactly into s and its error.
 * The rest is at most about 2^-10 of the result, and each of its terms is
 * within about 2^-51 of itself.
 */
static inline float trig_sum(double a_hi, double a_lo, double b_hi, double b_lo, trig_reduced z,
                             double f, trig_series p) {
    double lead = b_hi * z.hi;
    double s = a_hi + lead;
    double error = (a_hi - s) + lead;
    double a = a_hi + a_lo, b = b_hi + b_lo;
    double lo = error + ((a_lo + (b_hi * z.lo + b_lo * f)) + (a * p.c + b * p.s));
    return round_sum(s, lo);
}

/* --- The functions --- */

/*
 * sin x: sin |x| with the sign of x, as rounding to nearest is symmetric,
 * so -0 for -0. Below 2^-6, |x| + (sin |x| - |x|); from there a is the
 * entry k and b the entry k + 32, cos(k 2pi/128). A NaN for an infinity,
 * and a quiet NaN for a NaN.
 */
float lc_sinf(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) return magnitude > 0x7f800000u ? quiet_float(bits) : LC_NAN;
    float y;
    if (magnitude < 0x3c800000u) {                      /* below 2^-6 */
        double r = lc_float_from_bits(magnitude);
        y = round_sum(r, trig_small_series(r).s);
    } else {
        trig_reduced z = trig_reduce(magnitude);
        double f = z.hi + z.lo;
        trig_series p = trig_series_of(f);
        const trig_entry *a = &trig_table[z.k & (TRIG_N - 1)], *b = &trig_table[(z.k + TRIG_N / 4) & (TRIG_N - 1)];
        y = trig_sum(a->s_hi, a->s_lo, b->q_hi, b->q_lo, z, f, p);
    }
    return lc_float_from_bits(lc_float_to_bits(y) ^ (bits & 0x80000000u));
}

/* cos x: cos |x|, which is sin(|x| + pi/2), k + 32, with the same f: its a
 * is the entry k + 32, and its b the entry k + 64, which is the entry k
 * negated. Below 2^-6, 1 + (cos |x| - 1). A NaN for an infinity, and a
 * quiet NaN for a NaN. */
float lc_cosf(float x) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) return magnitude > 0x7f800000u ? quiet_float(bits) : LC_NAN;
    if (magnitude < 0x3c800000u)                        /* below 2^-6 */
        return round_sum(1.0, trig_small_series(lc_float_from_bits(magnitude)).c);
    trig_reduced z = trig_reduce(magnitude);
    double f = z.hi + z.lo;
    trig_series p = trig_series_of(f);
    const trig_entry *a = &trig_table[z.k & (TRIG_N - 1)], *b = &trig_table[(z.k + TRIG_N / 4) & (TRIG_N - 1)];
    return trig_sum(b->s_hi, b->s_lo, -a->q_hi, -a->q_lo, z, f, p);
}

/* sin x and cos x, each by the operations of lc_sinf and lc_cosf, in the
 * same order, on one reduction: so their bits. */
void lc_sincosf(float x, float *sine, float *cosine) {
    uint32_t bits = lc_float_to_bits(x), magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) {
        float nan = magnitude > 0x7f800000u ? quiet_float(bits) : LC_NAN;
        *sine = nan;
        *cosine = nan;
        return;
    }
    float y, c;
    if (magnitude < 0x3c800000u) {                      /* below 2^-6 */
        double r = lc_float_from_bits(magnitude);
        trig_series p = trig_small_series(r);
        y = round_sum(r, p.s);
        c = round_sum(1.0, p.c);
    } else {
        trig_reduced z = trig_reduce(magnitude);
        double f = z.hi + z.lo;
        trig_series p = trig_series_of(f);
        const trig_entry *a = &trig_table[z.k & (TRIG_N - 1)], *b = &trig_table[(z.k + TRIG_N / 4) & (TRIG_N - 1)];
        y = trig_sum(a->s_hi, a->s_lo, b->q_hi, b->q_lo, z, f, p);
        c = trig_sum(b->s_hi, b->s_lo, -a->q_hi, -a->q_lo, z, f, p);
    }
    *sine = lc_float_from_bits(lc_float_to_bits(y) ^ (bits & 0x80000000u));
    *cosine = c;
}

[[gnu::const, gnu::alias("lc_sinf")]] float sinf(float x);
[[gnu::const, gnu::alias("lc_cosf")]] float cosf(float x);
[[gnu::alias("lc_sincosf")]] void sincosf(float x, float *sine, float *cosine);
