/*
 * test_compiler_rt — the helpers of src/compiler_rt.c, which GCC calls for
 * _Float16, __bf16 and popcount, called directly and as GCC and clang call
 * them.
 *
 * Every conversion is checked against a reference written from the
 * definition and independent of the helpers' bit work: the value of each
 * positive _Float16 and __bf16 pattern as a double, from its integer
 * significand times a power of two (main fills the two tables before the
 * first test), and the nearest such value to the input, the even one of
 * two as near, found by a binary search over the patterns, whose values
 * rise with them. Each difference the search compares is exact in a
 * double. A NaN gives the quiet NaN of src/compiler_rt.c's comment: the
 * sign, the quiet bit and the top bits of the fraction.
 *
 *   - Every one of the 65,536 patterns of a _Float16 and of a __bf16 is
 *     widened, and narrowed back to its own bits but for the signalling
 *     NaNs, which come back quiet: 1022 of a _Float16 and 126 of a __bf16.
 *     Every _Float16 is also widened to a double and narrowed to a __bf16.
 *   - Floats are narrowed on each sign and exponent, with every value of
 *     the bits the result keeps and, below them, a tie, one more or less,
 *     zero and all ones; and on random ones. Doubles are narrowed on the
 *     ties between every two neighbouring results, a step either side at
 *     the double's last place and at a float's, which a double rounded to
 *     a float first would round twice, and on random ones.
 *   - Where the CPU converts, the hardware is compared too: F16C's
 *     vcvtps2ph and vcvtph2ps on x86_64, and on aarch64 fcvt, and bfcvt
 *     when the CPU has BF16 (qemu-user's emulated CPU has). x86_64's only
 *     float to __bf16 instruction, AVX512_BF16's vcvtneps2bf16, treats
 *     subnormal inputs as zero, so none is compared there.
 *   - The conversions of the language, (float)h and the rest, are checked
 *     too, which GCC and clang make calls of on x86_64 and partly on
 *     aarch64, so this program links only because liblightc.a defines
 *     each helper either calls: configure links it with no libgcc. They
 *     leave the signalling NaNs out, which GCC takes for quiet ones unless
 *     -fsignaling-nans: it folds (_Float16)(float)h to h, and clang
 *     compiles (float)b to a shift that keeps a __bf16 signalling.
 *   - The rounding mode is set toward zero and the flags cleared, and the
 *     helpers still round to nearest even and raise no flag.
 *   - The popcounts are compared with a count of one bit at a time on
 *     every 16-bit pattern at each place in the word, and on random words,
 *     and __builtin_popcount, popcountl and popcountll, which are calls of
 *     __popcountdi2 on x86_64, on the same words.
 *
 * Every float against the hardware, all 2^32, takes minutes: that sweep is
 * N.8's nightly lane, not this suite's.
 */

#include "test.h"
#include <lightc/cpu.h>
#include <lightc/math.h>

/* The helpers, which no lightc header declares, with libgcc's signatures,
 * as GCC calls them. */
float __extendhfsf2(_Float16);
double __extendhfdf2(_Float16);
float __extendbfsf2(__bf16);
_Float16 __truncsfhf2(float);
_Float16 __truncdfhf2(double);
__bf16 __truncsfbf2(float);
__bf16 __truncdfbf2(double);
__bf16 __trunchfbf2(_Float16);
int __popcountsi2(uint32_t);
int __popcountdi2(uint64_t);

#define HALF_INFINITY 0x7c00u
#define BF16_INFINITY 0x7f80u

/* --- Bits --- */

[[gnu::always_inline]] static inline uint16_t half_bits(_Float16 x) {
    union { _Float16 value; uint16_t bits; } u = { .value = x };
    return u.bits;
}

[[gnu::always_inline]] static inline _Float16 half_from(uint16_t bits) {
    union { uint16_t bits; _Float16 value; } u = { .bits = bits };
    return u.value;
}

[[gnu::always_inline]] static inline uint16_t bf16_bits(__bf16 x) {
    union { __bf16 value; uint16_t bits; } u = { .value = x };
    return u.bits;
}

[[gnu::always_inline]] static inline __bf16 bf16_from(uint16_t bits) {
    union { uint16_t bits; __bf16 value; } u = { .bits = bits };
    return u.value;
}

static bool half_is_signalling(uint16_t h) {
    return (h & 0x7c00u) == 0x7c00u && (h & 0x3ffu) != 0 && !(h & 0x200u);
}

static bool bf16_is_signalling(uint16_t b) {
    return (b & 0x7f80u) == 0x7f80u && (b & 0x7fu) != 0 && !(b & 0x40u);
}

/* --- The reference --- */

/* 2^-160 to 2^140, made by halving and doubling 1, all exact. */
static double powers[301];
#define POWER(n) (powers[(n) + 160])

/* The value of each positive pattern of a _Float16, 0 to the infinity, and
 * of a __bf16, as a double. The infinity's is the value it would have were
 * the exponent unbounded, 2^16 and 2^128: rounding to nearest gives the
 * infinity from halfway between the largest finite value and that, as
 * IEEE 754 has it. */
static double half_values[HALF_INFINITY + 1];
static double bf16_values[BF16_INFINITY + 1];

/* The value of the positive pattern p of a format of `fraction` fraction
 * bits and exponent bias `bias`: its significand, with the implicit bit
 * for a normal one, in units of its last place. */
static double pattern_value(uint32_t p, int fraction, int bias) {
    uint32_t exponent = p >> fraction;
    uint32_t significand = p & ((1u << fraction) - 1);
    if (exponent == 0) return (double)significand * POWER(1 - bias - fraction);
    return (double)(significand | (1u << fraction)) * POWER((int)exponent - bias - fraction);
}

static void fill_tables(void) {
    double p = 1.0;
    for (int n = 0; n <= 140; n++, p *= 2.0) POWER(n) = p;
    p = 1.0;
    for (int n = 0; n >= -160; n--, p *= 0.5) POWER(n) = p;
    for (uint32_t i = 0; i <= HALF_INFINITY; i++) half_values[i] = pattern_value(i, 10, 15);
    for (uint32_t i = 0; i <= BF16_INFINITY; i++) bf16_values[i] = pattern_value(i, 7, 127);
}

/*
 * The positive pattern, of those from 0 to `infinity` whose values are in
 * `values`, nearest to x, a double from 0 up and not a NaN: of two as near,
 * the even one, and the infinity for x at or beyond its value. The search
 * ends with values[lo] <= x < values[hi] and hi = lo + 1, so x - values[lo]
 * and values[hi] - x are exact by Sterbenz's lemma, each operand within a
 * factor of 2 of the other, but where values[lo] is 0, whose difference is
 * x, or x is below half of values[hi], whose difference then rounds to no
 * less than that half, still above x.
 */
static uint32_t nearest(const double *values, uint32_t infinity, double x) {
    if (x >= values[infinity]) return infinity;
    uint32_t lo = 0, hi = infinity;
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (values[mid] <= x) lo = mid;
        else hi = mid;
    }
    double below = x - values[lo], above = values[hi] - x;
    if (below < above) return lo;
    if (above < below) return hi;
    return lo & 1 ? hi : lo;
}

/* The _Float16 and the __bf16 nearest a double, with its sign, or the quiet
 * NaN with the top bits of its fraction. */
static uint16_t reference_double_to_half(uint64_t bits) {
    uint16_t sign = (uint16_t)((bits >> 48) & 0x8000u);
    uint64_t magnitude = bits & 0x7fffffffffffffffu;
    if (magnitude > 0x7ff0000000000000u)
        return (uint16_t)(sign | 0x7e00u | ((magnitude >> 42) & 0x1ffu));
    return (uint16_t)(sign | nearest(half_values, HALF_INFINITY, lc_double_from_bits(magnitude)));
}

static uint16_t reference_double_to_bf16(uint64_t bits) {
    uint16_t sign = (uint16_t)((bits >> 48) & 0x8000u);
    uint64_t magnitude = bits & 0x7fffffffffffffffu;
    if (magnitude > 0x7ff0000000000000u)
        return (uint16_t)(sign | 0x7fc0u | ((magnitude >> 45) & 0x3fu));
    return (uint16_t)(sign | nearest(bf16_values, BF16_INFINITY, lc_double_from_bits(magnitude)));
}

/* A float's are its double's: a float widens to a double exactly, and its
 * NaN's fraction moves to the top of the double's. */
static uint16_t reference_float_to_half(uint32_t bits) {
    return reference_double_to_half(lc_double_to_bits((double)lc_float_from_bits(bits)) |
                                    ((uint64_t)(bits & 0x80000000u) << 32));
}

static uint16_t reference_float_to_bf16(uint32_t bits) {
    return reference_double_to_bf16(lc_double_to_bits((double)lc_float_from_bits(bits)) |
                                    ((uint64_t)(bits & 0x80000000u) << 32));
}

/* The value of a _Float16 or a __bf16 as a double, exactly: the table's
 * with its sign, the infinity's infinite, or the quiet NaN of its sign
 * whose fraction is the 16-bit one at the top of the double's. */
static uint64_t reference_half_to_double(uint16_t h) {
    uint64_t sign = (uint64_t)(h & 0x8000u) << 48;
    uint16_t magnitude = h & 0x7fffu;
    if (magnitude > HALF_INFINITY)
        return sign | 0x7ff8000000000000u | ((uint64_t)(magnitude & 0x3ffu) << 42);
    if (magnitude == HALF_INFINITY) return sign | 0x7ff0000000000000u;
    return sign | lc_double_to_bits(half_values[magnitude]);
}

static uint64_t reference_bf16_to_double(uint16_t b) {
    uint64_t sign = (uint64_t)(b & 0x8000u) << 48;
    uint16_t magnitude = b & 0x7fffu;
    if (magnitude > BF16_INFINITY)
        return sign | 0x7ff8000000000000u | ((uint64_t)(magnitude & 0x7fu) << 45);
    if (magnitude == BF16_INFINITY) return sign | 0x7ff0000000000000u;
    return sign | lc_double_to_bits(bf16_values[magnitude]);
}

/* A double that a float holds, as that float: exact, NaNs too. */
static uint32_t float_of_double(uint64_t bits) {
    return lc_float_to_bits((float)lc_double_from_bits(bits));
}

/* --- The hardware --- */

#if defined(__x86_64__)

static bool have_half_hardware(void) {
    return (lc_cpu_features() & LC_CPU_X86_F16C) != 0;
}

static bool have_bf16_hardware(void) {
    return false;
}

/* vcvtps2ph with the rounding of its immediate, 0: to nearest even. */
static uint16_t hardware_float_to_half(uint32_t bits) {
    float in = lc_float_from_bits(bits), out;
    __asm__("vcvtps2ph $0, %1, %0" : "=x"(out) : "x"(in));
    return (uint16_t)lc_float_to_bits(out);
}

static uint32_t hardware_half_to_float(uint16_t bits) {
    float in = lc_float_from_bits(bits), out;
    __asm__("vcvtph2ps %1, %0" : "=x"(out) : "x"(in));
    return lc_float_to_bits(out);
}

static uint16_t hardware_float_to_bf16(uint32_t bits) {
    (void)bits;
    return 0;
}

#elif defined(__aarch64__)

static bool have_half_hardware(void) {
    return true;
}

static bool have_bf16_hardware(void) {
    return (lc_cpu_features() & LC_CPU_AARCH64_BF16) != 0;
}

/* fcvt, which rounds as FPCR says, to nearest even as a process starts. */
static uint16_t hardware_float_to_half(uint32_t bits) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\tfcvt h7, s7\n\tfmov %w0, s7" : "=r"(out) : "r"(bits) : "v7");
    return (uint16_t)out;
}

static uint32_t hardware_half_to_float(uint16_t bits) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\tfcvt s7, h7\n\tfmov %w0, s7" : "=r"(out) : "r"((uint32_t)bits) : "v7");
    return out;
}

/* bfcvt h7, s7, encoded, so no assembler needs to know BF16. */
static uint16_t hardware_float_to_bf16(uint32_t bits) {
    uint32_t out;
    __asm__("fmov s7, %w1\n\t.inst 0x1e6340e7\n\tfmov %w0, s7" : "=r"(out) : "r"(bits) : "v7");
    return (uint16_t)out;
}

#endif

/* --- Reporting --- */

/* The mismatches of the test that runs, in its own process: the first few
 * are printed, and the test then asserts that there were none. */
static int mismatches;

static void mismatch(const char *what, uint64_t input, uint64_t got, uint64_t want) {
    if (mismatches++ >= 8) return;
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(" of ");
    lc_print_hex(TEST_FD, input);
    _test_print_text(": got ");
    lc_print_hex(TEST_FD, got);
    _test_print_text(", want ");
    lc_print_hex(TEST_FD, want);
    _test_print_text("\n");
}

#define EXPECT(what, input, got, want)                              \
    do {                                                            \
        uint64_t got_ = (got), want_ = (want);                      \
        if (got_ != want_) mismatch(what, (input), got_, want_);    \
    } while (0)

/* --- Every 16-bit pattern --- */

static void test_half_to_float_every_pattern(void) {
    bool hardware = have_half_hardware();
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t h = (uint16_t)i;
        uint32_t want = float_of_double(reference_half_to_double(h));
        EXPECT("__extendhfsf2", h, lc_float_to_bits(__extendhfsf2(half_from(h))), want);
        EXPECT("(float)h", h, lc_float_to_bits((float)half_from(h)), want);
        if (hardware) EXPECT("vcvtph2ps or fcvt", h, hardware_half_to_float(h), want);
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

static void test_half_to_double_every_pattern(void) {
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t h = (uint16_t)i;
        uint64_t want = reference_half_to_double(h);
        EXPECT("__extendhfdf2", h, lc_double_to_bits(__extendhfdf2(half_from(h))), want);
        EXPECT("(double)h", h, lc_double_to_bits((double)half_from(h)), want);
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

/* Widened and narrowed back: the same bits, but for a signalling NaN,
 * which comes back with its quiet bit set, as F16C and fcvt give it. GCC
 * takes signalling NaNs for quiet ones unless -fsignaling-nans, and folds
 * (_Float16)(float)h to h at -O2, so the language's round trip leaves them
 * out. */
static void test_half_round_trip_every_pattern(void) {
    int signalling = 0;
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t h = (uint16_t)i;
        uint16_t want = h;
        if (half_is_signalling(h)) {
            want |= 0x200u;
            signalling++;
        }
        EXPECT("through float", h, half_bits(__truncsfhf2(__extendhfsf2(half_from(h)))), want);
        EXPECT("through double", h, half_bits(__truncdfhf2(__extendhfdf2(half_from(h)))), want);
        if (half_is_signalling(h)) continue;
        EXPECT("(_Float16)(float)h", h, half_bits((_Float16)(float)half_from(h)), want);
        EXPECT("(_Float16)(double)h", h, half_bits((_Float16)(double)half_from(h)), want);
    }
    TEST_ASSERT_EQ(mismatches, 0);
    TEST_ASSERT_EQ(signalling, 1022);
}

static void test_bf16_to_float_every_pattern(void) {
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t b = (uint16_t)i;
        uint32_t want = float_of_double(reference_bf16_to_double(b));
        EXPECT("__extendbfsf2", b, lc_float_to_bits(__extendbfsf2(bf16_from(b))), want);
        if (!bf16_is_signalling(b))
            EXPECT("(float)b", b, lc_float_to_bits((float)bf16_from(b)), want);
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

/* As for a _Float16: a signalling NaN comes back quiet, and the language's
 * round trip leaves those out. */
static void test_bf16_round_trip_every_pattern(void) {
    int signalling = 0;
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t b = (uint16_t)i;
        uint16_t want = b;
        if (bf16_is_signalling(b)) {
            want |= 0x40u;
            signalling++;
        }
        EXPECT("through float", b, bf16_bits(__truncsfbf2(__extendbfsf2(bf16_from(b)))), want);
        EXPECT("through double", b,
               bf16_bits(__truncdfbf2((double)__extendbfsf2(bf16_from(b)))), want);
        if (!bf16_is_signalling(b))
            EXPECT("(__bf16)(float)b", b, bf16_bits((__bf16)(float)bf16_from(b)), want);
    }
    TEST_ASSERT_EQ(mismatches, 0);
    TEST_ASSERT_EQ(signalling, 126);
}

/* clang 18, CI's, compiles (__bf16)h of a _Float16 as a copy of its bits
 * at -O0, and crashed at -O2 on this file while it held the cast; clang 21
 * widens it to a float and narrows that, calling __extendhfsf2 and
 * __truncsfbf2. The cast is checked with GCC and clang 21 on, and
 * (__bf16)(float)h, which rounds once as a float holds every _Float16
 * exactly, with every compiler. */
#if defined(__clang__) && __clang_major__ < 21
#  define HALF_TO_BF16_CAST_CHECKED 0
#else
#  define HALF_TO_BF16_CAST_CHECKED 1
#endif

static void test_half_to_bf16_every_pattern(void) {
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t h = (uint16_t)i;
        uint16_t want = reference_double_to_bf16(reference_half_to_double(h));
        EXPECT("__trunchfbf2", h, bf16_bits(__trunchfbf2(half_from(h))), want);
        if (!half_is_signalling(h))
            EXPECT("(__bf16)(float)h", h, bf16_bits((__bf16)(float)half_from(h)), want);
#if HALF_TO_BF16_CAST_CHECKED
        EXPECT("(__bf16)h", h, bf16_bits((__bf16)half_from(h)), want);
#endif
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

/* --- Floats narrowed --- */

static uint64_t random_state = 0x9e3779b97f4a7c15u;

static uint64_t random_word(void) {
    uint64_t x = random_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    random_state = x;
    return x;
}

static void check_float_to_half(uint32_t bits, bool hardware) {
    uint16_t want = reference_float_to_half(bits);
    float f = lc_float_from_bits(bits);
    EXPECT("__truncsfhf2", bits, half_bits(__truncsfhf2(f)), want);
    EXPECT("(_Float16)f", bits, half_bits((_Float16)f), want);
    if (hardware) EXPECT("vcvtps2ph or fcvt", bits, hardware_float_to_half(bits), want);
}

/*
 * Each sign and exponent: in the exponents of a _Float16's range and a
 * step beyond, 2^-26 to 2^16, every value of the 10 fraction bits a
 * normal result keeps, and below them a tie, one more and one less, zero
 * and all ones; a subnormal result keeps fewer bits, whose ties these
 * reach too. In the others, which give a zero, an infinity or a NaN,
 * 16 values of those bits. Then 2^18 random floats.
 */
static void test_float_to_half(void) {
    bool hardware = have_half_hardware();
    static const uint32_t below[] = { 0, 1, 0xfff, 0x1000, 0x1001, 0x1fff };
    for (uint32_t sign = 0; sign < 2; sign++) {
        for (uint32_t exponent = 0; exponent < 256; exponent++) {
            bool dense = exponent >= 101 && exponent <= 143;
            for (uint32_t kept = 0; kept < 1024; kept += dense ? 1 : 67) {
                for (uint32_t j = 0; j < sizeof below / sizeof below[0]; j++)
                    check_float_to_half(sign << 31 | exponent << 23 | kept << 13 | below[j], hardware);
            }
        }
    }
    for (int i = 0; i < 1 << 18; i++) check_float_to_half((uint32_t)random_word(), hardware);
    TEST_ASSERT_EQ(mismatches, 0);
}

static void check_float_to_bf16(uint32_t bits, bool hardware) {
    uint16_t want = reference_float_to_bf16(bits);
    float f = lc_float_from_bits(bits);
    EXPECT("__truncsfbf2", bits, bf16_bits(__truncsfbf2(f)), want);
    EXPECT("(__bf16)f", bits, bf16_bits((__bf16)f), want);
    if (hardware) EXPECT("bfcvt", bits, hardware_float_to_bf16(bits), want);
}

/* Each sign and exponent, the subnormals' too, as a __bf16 has a float's
 * exponents: every value of the 7 fraction bits a __bf16 keeps, and below
 * them a tie, one more and one less, zero and all ones. Then 2^18 random
 * floats. */
static void test_float_to_bf16(void) {
    bool hardware = have_bf16_hardware();
    static const uint32_t below[] = { 0, 1, 0x7fff, 0x8000, 0x8001, 0xffff };
    for (uint32_t sign = 0; sign < 2; sign++) {
        for (uint32_t exponent = 0; exponent < 256; exponent++) {
            for (uint32_t kept = 0; kept < 128; kept++) {
                for (uint32_t j = 0; j < sizeof below / sizeof below[0]; j++)
                    check_float_to_bf16(sign << 31 | exponent << 23 | kept << 16 | below[j], hardware);
            }
        }
    }
    for (int i = 0; i < 1 << 18; i++) check_float_to_bf16((uint32_t)random_word(), hardware);
    TEST_ASSERT_EQ(mismatches, 0);
}

/* --- Doubles narrowed --- */

/* On aarch64, fcvt narrows a double to a _Float16 in one rounding, and is
 * compared too; x86_64 has no such instruction without AVX512_FP16. */
static void check_double_to_half(uint64_t bits) {
    uint16_t want = reference_double_to_half(bits);
    double d = lc_double_from_bits(bits);
    EXPECT("__truncdfhf2", bits, half_bits(__truncdfhf2(d)), want);
    EXPECT("(_Float16)d", bits, half_bits((_Float16)d), want);
#if defined(__aarch64__)
    uint32_t out;
    __asm__("fmov d7, %x1\n\tfcvt h7, d7\n\tfmov %w0, s7" : "=r"(out) : "r"(bits) : "v7");
    EXPECT("fcvt", bits, out, want);
#endif
}

static void check_double_to_bf16(uint64_t bits) {
    uint16_t want = reference_double_to_bf16(bits);
    double d = lc_double_from_bits(bits);
    EXPECT("__truncdfbf2", bits, bf16_bits(__truncdfbf2(d)), want);
    EXPECT("(__bf16)d", bits, bf16_bits((__bf16)d), want);
}

/*
 * Around the tie between each two neighbouring positive results, `values`
 * p and p + 1: the tie, a step either side at the double's last place, a
 * step either side of 2^-25 of the tie, less than half a float's last
 * place there, which a double rounded to a float first would round to the
 * tie and then to the even one, and the two results themselves. With both
 * signs.
 */
static void check_around_ties(const double *values, uint32_t infinity, void (*check)(uint64_t)) {
    for (uint32_t p = 0; p < infinity; p++) {
        double tie = (values[p] + values[p + 1]) * 0.5;
        uint64_t bits = lc_double_to_bits(tie);
        double float_step = tie * 0x1p-25;
        double near[] = { tie, tie + float_step, tie - float_step, values[p], values[p + 1] };
        for (uint32_t j = 0; j < sizeof near / sizeof near[0]; j++) {
            uint64_t b = lc_double_to_bits(near[j]);
            check(b);
            check(b | 0x8000000000000000u);
        }
        check(bits + 1);
        check(bits - 1);
        check((bits + 1) | 0x8000000000000000u);
        check((bits - 1) | 0x8000000000000000u);
    }
}

/* Random doubles whose exponents span `low` to `high`, both signs. */
static void check_random_doubles(int low, int high, void (*check)(uint64_t)) {
    for (int i = 0; i < 1 << 17; i++) {
        uint64_t r = random_word();
        uint64_t exponent = (uint64_t)(1023 + low + (int)(r % (uint64_t)(high - low + 1)));
        check((random_word() & 0x800fffffffffffffu) | exponent << 52);
    }
}

static void test_double_to_half(void) {
    check_around_ties(half_values, HALF_INFINITY, check_double_to_half);
    check_random_doubles(-40, 20, check_double_to_half);
    TEST_ASSERT_EQ(mismatches, 0);
}

static void test_double_to_bf16(void) {
    check_around_ties(bf16_values, BF16_INFINITY, check_double_to_bf16);
    check_random_doubles(-150, 130, check_double_to_bf16);
    TEST_ASSERT_EQ(mismatches, 0);
}

/* --- Named cases --- */

/* What src/compiler_rt.c's comment says, case by case, in both directions
 * where there are two: the zeros keep their signs, the infinities and the
 * thresholds of overflow and underflow, the ties to even at each end, and
 * the NaNs, whose quiet bit is set and whose top fraction bits are kept. */
static void test_named_cases(void) {
    static const struct { uint32_t in; uint16_t out; } to_half[] = {
        { 0x00000000, 0x0000 }, { 0x80000000, 0x8000 },     /* zeros */
        { 0x3f800000, 0x3c00 },                             /* 1 */
        { 0x3f801000, 0x3c00 }, { 0x3f803000, 0x3c02 },     /* ties to even */
        { 0x3f801001, 0x3c01 },
        { 0x477fe000, 0x7bff }, { 0x477fefff, 0x7bff },     /* 65504, below the tie */
        { 0x477ff000, 0x7c00 }, { 0xc77ff000, 0xfc00 },     /* 65520: the tie, to infinity */
        { 0x7f7fffff, 0x7c00 }, { 0x7f800000, 0x7c00 }, { 0xff800000, 0xfc00 },
        { 0x38800000, 0x0400 }, { 0x387fe000, 0x0400 },     /* 2^-14; the tie below it */
        { 0x33800000, 0x0001 }, { 0x33000000, 0x0000 },     /* 2^-24; 2^-25, a tie */
        { 0xb3000000, 0x8000 }, { 0x33000001, 0x0001 },
        { 0x33c00000, 0x0002 }, { 0x34200000, 0x0002 },     /* 1.5 and 2.5 times 2^-24 */
        { 0x00000001, 0x0000 }, { 0x80000001, 0x8000 },     /* float subnormals */
        { 0x7fc00000, 0x7e00 }, { 0xffc00000, 0xfe00 },     /* NaNs */
        { 0x7f800001, 0x7e00 }, { 0x7f802000, 0x7e01 },
        { 0x7fbfe000, 0x7fff }, { 0xffffffff, 0xffff },
    };
    for (uint32_t i = 0; i < sizeof to_half / sizeof to_half[0]; i++)
        EXPECT("__truncsfhf2", to_half[i].in, half_bits(__truncsfhf2(lc_float_from_bits(to_half[i].in))),
               to_half[i].out);

    static const struct { uint16_t in; uint32_t out; } from_half[] = {
        { 0x0000, 0x00000000 }, { 0x8000, 0x80000000 }, { 0x0001, 0x33800000 },
        { 0x03ff, 0x387fc000 }, { 0x0400, 0x38800000 }, { 0x7bff, 0x477fe000 },
        { 0x7c00, 0x7f800000 }, { 0xfc00, 0xff800000 },
        { 0x7e00, 0x7fc00000 }, { 0x7c01, 0x7fc02000 }, { 0x7d55, 0x7feaa000 },
        { 0xfdff, 0xffffe000 },
    };
    for (uint32_t i = 0; i < sizeof from_half / sizeof from_half[0]; i++)
        EXPECT("__extendhfsf2", from_half[i].in, lc_float_to_bits(__extendhfsf2(half_from(from_half[i].in))),
               from_half[i].out);

    static const struct { uint32_t in; uint16_t out; } to_bf16[] = {
        { 0x00000000, 0x0000 }, { 0x80000000, 0x8000 }, { 0x3f808000, 0x3f80 },
        { 0x3f818000, 0x3f82 }, { 0x3f808001, 0x3f81 },
        { 0x7f7f7fff, 0x7f7f }, { 0x7f7f8000, 0x7f80 }, { 0x7f7fffff, 0x7f80 },
        { 0xff7f8000, 0xff80 },
        { 0x00000001, 0x0000 }, { 0x00008000, 0x0000 }, { 0x00008001, 0x0001 },
        { 0x00018000, 0x0002 }, { 0x007fffff, 0x0080 }, { 0x807fffff, 0x8080 },
        { 0x7f800001, 0x7fc0 }, { 0x7fbfffff, 0x7fff }, { 0xff810000, 0xffc1 },
    };
    for (uint32_t i = 0; i < sizeof to_bf16 / sizeof to_bf16[0]; i++)
        EXPECT("__truncsfbf2", to_bf16[i].in, bf16_bits(__truncsfbf2(lc_float_from_bits(to_bf16[i].in))),
               to_bf16[i].out);

    static const struct { uint16_t in; uint32_t out; } from_bf16[] = {
        { 0x0001, 0x00010000 }, { 0x8080, 0x80800000 }, { 0x7f81, 0x7fc10000 },
        { 0xffc0, 0xffc00000 }, { 0x7fff, 0x7fff0000 },
    };
    for (uint32_t i = 0; i < sizeof from_bf16 / sizeof from_bf16[0]; i++)
        EXPECT("__extendbfsf2", from_bf16[i].in, lc_float_to_bits(__extendbfsf2(bf16_from(from_bf16[i].in))),
               from_bf16[i].out);

    /* Rounded once from the double: through a float, each of the first
     * four would land on a tie, of the _Float16 or of the __bf16, and go to
     * the even one. */
    static const struct { uint64_t in; uint16_t half, bf16; } from_double[] = {
        { 0x3e60000000000001, 0x0001, 0x3300 },     /* 2^-25 and a little */
        { 0x3ff0020000000001, 0x3c01, 0x3f80 },     /* 1 + 2^-11 and a little */
        { 0x3ff0100000000001, 0x3c04, 0x3f81 },     /* 1 + 2^-8 and a little */
        { 0x3790000000000001, 0x0000, 0x0001 },     /* 2^-134 and a little */
        { 0x3e60000000000000, 0x0000, 0x3300 },     /* 2^-25 itself */
        { 0x3790000000000000, 0x0000, 0x0000 },     /* 2^-134 itself */
        { 0x40effe0000000000, 0x7c00, 0x4780 },     /* 65520 */
        { 0x40effdffffffffff, 0x7bff, 0x4780 },
        { 0x47eff00000000000, 0x7c00, 0x7f80 },     /* (2 - 2^-8) * 2^127, the tie */
        { 0x47efefffffffffff, 0x7c00, 0x7f7f },
        { 0x7fefffffffffffff, 0x7c00, 0x7f80 },     /* DBL_MAX */
        { 0x0000000000000001, 0x0000, 0x0000 },     /* a double subnormal */
        { 0x8000000000000000, 0x8000, 0x8000 },
        { 0x7ff0000000000001, 0x7e00, 0x7fc0 },     /* NaNs */
        { 0x7ff7fc0000000000, 0x7fff, 0x7fff },
        { 0xfff4000000000000, 0xff00, 0xffe0 },
    };
    for (uint32_t i = 0; i < sizeof from_double / sizeof from_double[0]; i++) {
        double d = lc_double_from_bits(from_double[i].in);
        EXPECT("__truncdfhf2", from_double[i].in, half_bits(__truncdfhf2(d)), from_double[i].half);
        EXPECT("__truncdfbf2", from_double[i].in, bf16_bits(__truncdfbf2(d)), from_double[i].bf16);
    }

    EXPECT("__extendhfdf2", 0x7c01, lc_double_to_bits(__extendhfdf2(half_from(0x7c01))), 0x7ff8040000000000u);
    EXPECT("__extendhfdf2", 0x0001, lc_double_to_bits(__extendhfdf2(half_from(0x0001))), 0x3e70000000000000u);
    EXPECT("__trunchfbf2", 0x7c01, bf16_bits(__trunchfbf2(half_from(0x7c01))), 0x7fc0);
    EXPECT("__trunchfbf2", 0x7dff, bf16_bits(__trunchfbf2(half_from(0x7dff))), 0x7fff);
    EXPECT("__trunchfbf2", 0x3c01, bf16_bits(__trunchfbf2(half_from(0x3c01))), 0x3f80);   /* 1 + 2^-10 */
    EXPECT("__trunchfbf2", 0x3c05, bf16_bits(__trunchfbf2(half_from(0x3c05))), 0x3f81);
    TEST_ASSERT_EQ(mismatches, 0);
}

/* GCC converts an int to a _Float16 or a __bf16 through a double, exactly,
 * and then calls __truncdfhf2 or __truncdfbf2 on x86_64, so each int is
 * rounded once. */
static void test_integers(void) {
    static const struct { int32_t in; uint16_t half, bf16; } cases[] = {
        { 0, 0x0000, 0x0000 }, { -1, 0xbc00, 0xbf80 }, { 2048, 0x6800, 0x4500 },
        { 2049, 0x6800, 0x4500 }, { 2051, 0x6802, 0x4500 }, { 257, 0x5c04, 0x4380 },
        { 259, 0x5c0c, 0x4382 }, { 65504, 0x7bff, 0x4780 }, { 65519, 0x7bff, 0x4780 },
        { 65520, 0x7c00, 0x4780 }, { -70000, 0xfc00, 0xc789 },
        { 2147483647, 0x7c00, 0x4f00 },
    };
    for (uint32_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        volatile int32_t in = cases[i].in;
        EXPECT("(_Float16)i", (uint64_t)(int64_t)cases[i].in, half_bits((_Float16)in), cases[i].half);
        EXPECT("(__bf16)i", (uint64_t)(int64_t)cases[i].in, bf16_bits((__bf16)in), cases[i].bf16);
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

/* --- The floating-point environment --- */

/* The control word, MXCSR or FPCR, and the flags, which MXCSR holds and
 * FPSR on aarch64. Each test runs in a process of its own, so one that
 * changes them changes no other's. */
#if defined(__x86_64__)
static uint32_t fp_control(void) {
    uint32_t word;
    __asm__ volatile("stmxcsr %0" : "=m"(word));
    return word;
}
static void fp_set_control(uint32_t word) {
    __asm__ volatile("ldmxcsr %0" : : "m"(word));
}
static void fp_clear_flags(void) {
    fp_set_control(fp_control() & ~0x3fu);
}
static uint32_t fp_flags(void) {
    return fp_control() & 0x3fu;                    /* IE DE ZE OE UE PE */
}
#define FP_TOWARD_ZERO(word) ((word) | 0x6000u)     /* RC = 11 */
#else
static uint32_t fp_control(void) {
    uint64_t word;
    __asm__ volatile("mrs %0, fpcr" : "=r"(word));
    return (uint32_t)word;
}
static void fp_set_control(uint32_t word) {
    __asm__ volatile("msr fpcr, %0" : : "r"((uint64_t)word));
}
static void fp_clear_flags(void) {
    __asm__ volatile("msr fpsr, xzr");
}
static uint32_t fp_flags(void) {
    uint64_t status;
    __asm__ volatile("mrs %0, fpsr" : "=r"(status));
    return (uint32_t)status & 0x9fu;                /* IOC DZC OFC UFC IXC IDC */
}
#define FP_TOWARD_ZERO(word) ((word) | 0x00c00000u) /* RMode = 11 */
#endif

/* Each helper rounds to nearest even with the mode toward zero, and raises
 * no flag: none does arithmetic in floating point. Every input here is
 * inexact, and each result but the fourth is one that toward zero would
 * round down. */
static void test_ignores_the_rounding_mode(void) {
    volatile float f1 = lc_float_from_bits(0x3f801001), f2 = lc_float_from_bits(0x3f808001);
    volatile double d1 = lc_double_from_bits(0x3ff0020000000001);
    volatile uint16_t h = 0x3c05;
    uint32_t saved = fp_control();
    fp_set_control(FP_TOWARD_ZERO(saved));
    fp_clear_flags();
    uint16_t a = half_bits(__truncsfhf2(f1));
    uint16_t b = bf16_bits(__truncsfbf2(f2));
    uint16_t c = half_bits(__truncdfhf2(d1));
    uint16_t d = bf16_bits(__truncdfbf2(d1));
    uint16_t e = bf16_bits(__trunchfbf2(half_from(h)));
    uint32_t flags = fp_flags();
    fp_set_control(saved);
    TEST_ASSERT_EQ(a, 0x3c01);
    TEST_ASSERT_EQ(b, 0x3f81);
    TEST_ASSERT_EQ(c, 0x3c01);
    TEST_ASSERT_EQ(d, 0x3f80);
    TEST_ASSERT_EQ(e, 0x3f81);
    TEST_ASSERT_EQ(flags, 0u);
}

/* --- Popcount --- */

/* The bits set in the low `width` bits of w, one at a time; the empty asm
 * keeps GCC and clang from taking the loop for a popcount, which would be
 * a call of __popcountdi2. */
static int count_bits(uint64_t w, int width) {
    int n = 0;
    for (int i = 0; i < width; i++) {
        n += (int)((w >> i) & 1);
        __asm__("" : "+r"(n));
    }
    return n;
}

/* Every 16-bit pattern at each place in a 32-bit and a 64-bit word, and
 * the complement of each: the count is the pattern's, or the width less
 * it. */
static void test_popcount_every_16_bit_pattern(void) {
    for (uint32_t p = 0; p < 65536; p++) {
        int n = count_bits(p, 16);
        for (int place = 0; place <= 16; place++) {
            uint32_t w = p << place;
            EXPECT("__popcountsi2", w, (uint64_t)__popcountsi2(w), (uint64_t)n);
            EXPECT("__popcountsi2", ~w, (uint64_t)__popcountsi2(~w), (uint64_t)(32 - n));
        }
        for (int place = 0; place <= 48; place++) {
            uint64_t w = (uint64_t)p << place;
            EXPECT("__popcountdi2", w, (uint64_t)__popcountdi2(w), (uint64_t)n);
            EXPECT("__popcountdi2", ~w, (uint64_t)__popcountdi2(~w), (uint64_t)(64 - n));
        }
    }
    TEST_ASSERT_EQ(mismatches, 0);
}

/* 3 * 2^20 random words, each also through the builtins, which GCC makes
 * calls of __popcountdi2 on x86_64 and cnt on aarch64. */
static void test_popcount_random_words(void) {
    for (int i = 0; i < 3 << 20; i++) {
        uint64_t w = random_word();
        int low = count_bits(w, 32), n = low + count_bits(w >> 32, 32);
        EXPECT("__popcountdi2", w, (uint64_t)__popcountdi2(w), (uint64_t)n);
        EXPECT("__popcountsi2", (uint32_t)w, (uint64_t)__popcountsi2((uint32_t)w), (uint64_t)low);
        EXPECT("__builtin_popcountll", w, (uint64_t)__builtin_popcountll(w), (uint64_t)n);
        EXPECT("__builtin_popcountl", w, (uint64_t)__builtin_popcountl(w), (uint64_t)n);
        EXPECT("__builtin_popcount", (uint32_t)w, (uint64_t)__builtin_popcount((uint32_t)w), (uint64_t)low);
    }
    EXPECT("__popcountdi2", 0, (uint64_t)__popcountdi2(0), 0);
    EXPECT("__popcountdi2", UINT64_MAX, (uint64_t)__popcountdi2(UINT64_MAX), 64);
    EXPECT("__popcountsi2", UINT32_MAX, (uint64_t)__popcountsi2(UINT32_MAX), 32);
    TEST_ASSERT_EQ(mismatches, 0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    fill_tables();
    TEST_RUN(test_half_to_float_every_pattern);
    TEST_RUN(test_half_to_double_every_pattern);
    TEST_RUN(test_half_round_trip_every_pattern);
    TEST_RUN(test_bf16_to_float_every_pattern);
    TEST_RUN(test_bf16_round_trip_every_pattern);
    TEST_RUN(test_half_to_bf16_every_pattern);
    TEST_RUN(test_float_to_half);
    TEST_RUN(test_float_to_bf16);
    TEST_RUN(test_double_to_half);
    TEST_RUN(test_double_to_bf16);
    TEST_RUN(test_named_cases);
    TEST_RUN(test_integers);
    TEST_RUN(test_ignores_the_rounding_mode);
    TEST_RUN(test_popcount_every_16_bit_pattern);
    TEST_RUN(test_popcount_random_words);
    return test_main();
}
