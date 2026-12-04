/*
 * compiler_rt.c — the helpers GCC calls for _Float16, __bf16 and popcount.
 *
 * Where the target has no instruction for an operation, GCC compiles it to
 * a call of a helper that libgcc.a defines. lightc links no libgcc, so a
 * program that converts a _Float16 or a __bf16, or counts bits on a
 * baseline ISA, fails to link unless the library defines the helper. This
 * file defines those of the 16-bit floating types and of popcount, under
 * libgcc's names and with its signatures, as src/mem.c defines memcpy and
 * src/math_exact.c floorf. No lightc header declares them: a program
 * writes (float)h or __builtin_popcountll(x), and GCC calls them.
 *
 *   __extendhfsf2  _Float16 to float     __truncsfhf2  float to _Float16
 *   __extendhfdf2  _Float16 to double    __truncdfhf2  double to _Float16
 *   __extendbfsf2  __bf16 to float       __truncsfbf2  float to __bf16
 *   __trunchfbf2   _Float16 to __bf16    __truncdfbf2  double to __bf16
 *   __popcountsi2  bits set in 32        __popcountdi2 bits set in 64
 *
 * On x86_64, GCC 14 calls each of the eight conversions, and clang
 * __extendhfsf2, __truncsfhf2, __truncdfhf2, __truncsfbf2 and
 * __truncdfbf2; F16C makes the two between _Float16 and float
 * instructions. On aarch64, fcvt converts a _Float16 to and from a float
 * or a double, so GCC calls only the four that make or widen a __bf16,
 * and clang none. GCC converts an int to a _Float16 or a __bf16 through a
 * double, which holds it exactly, and so calls __truncdfhf2 or
 * __truncdfbf2. __builtin_popcount, popcountl and popcountll are calls of
 * __popcountdi2 on x86_64 without POPCNT, and on aarch64 under
 * -mgeneral-regs-only; __popcountsi2 is libgcc's name on 32-bit targets,
 * which GCC calls on neither arch.
 *
 * The signatures are libgcc's, and the types say where the values go: a
 * _Float16 or a __bf16 is passed and returned in the low 16 bits of xmm0
 * on x86_64, as GCC 12 and later pass a _Float16 and GCC 13 and clang 17
 * and later a __bf16, and in h0 on aarch64; a float or a double in xmm0,
 * or s0 and d0; and the popcounts take their word in edi or rdi, w0 or x0,
 * and give an int. So each takes and gives the floating types, and reads
 * and writes their bits through a union: a conversion between _Float16
 * and float written in C here would be a call of __extendhfsf2 on x86_64,
 * which in __extendhfsf2 would call itself. Everything is done on the
 * bits, in uint16_t, uint32_t and uint64_t, with no floating-point
 * operation and no builtin, and configure checks with every build, through
 * tools/math-objects.sh, that the object calls none of its own functions.
 * It includes no lightc header, so it refers to nothing at all: not even
 * the ABI tag of <lightc/version.h>.
 *
 * Each conversion gives what IEEE 754's convertFormat gives in the default
 * rounding mode, which is what F16C's vcvtps2ph and vcvtph2ps and AArch64's
 * fcvt and bfcvt give, with FPCR's default NaN and flush-to-zero off as
 * Linux starts a process:
 *
 *   - A narrowing rounds to nearest, ties to even, once, from the source's
 *     value: a double goes to a _Float16 or a __bf16 directly, not through
 *     a float, which would round twice. A value at or beyond the largest
 *     finite value plus half a unit of the result is an infinity.
 *     Subnormal results are rounded as the others, and a result too small
 *     for the smallest subnormal is a zero; none is flushed. Each zero
 *     keeps its sign, and so does every other value.
 *   - A widening is exact, the subnormals of a _Float16 too, which are
 *     normal in a float or a double, and those of a __bf16, which are
 *     subnormal in a float.
 *   - A NaN gives a quiet NaN of its sign, whose payload is the top bits of
 *     the source's: its fraction moved to the top of the result's,
 *     shifted left when widening and cut to the result's width when
 *     narrowing, and its quiet bit, the top bit of the fraction, set. So a
 *     quiet NaN converts to a wider format and back to the same bits, and
 *     a signalling one comes back quiet.
 *
 * The rounding mode and the floating-point flags are neither read nor
 * set: each conversion rounds to nearest whatever the mode, and raises no
 * flag, where libgcc's would honour the mode and raise inexact, overflow,
 * underflow and invalid.
 */

#include <stdint.h>

typedef union { _Float16 value; uint16_t bits; } half_word;
typedef union { __bf16 value; uint16_t bits; } bf16_word;
typedef union { float value; uint32_t bits; } float_word;
typedef union { double value; uint64_t bits; } double_word;

#define HALF_FRACTION  10
#define HALF_BIAS      15
#define HALF_INFINITY  0x7c00u
#define BF16_FRACTION  7
#define BF16_BIAS      127
#define BF16_INFINITY  0x7f80u
#define FLOAT_FRACTION 23
#define FLOAT_BIAS     127
#define FLOAT_INFINITY 0x7f800000u
#define DOUBLE_FRACTION 52
#define DOUBLE_BIAS     1023
#define DOUBLE_INFINITY 0x7ff0000000000000u

/* --- Widening --- */

/*
 * The magnitude of a _Float16, its bits but the sign, as the magnitude of
 * a wider format of `fraction` fraction bits and exponent bias `bias`,
 * whose infinity is `infinity`: a float or a double, whose exponents reach
 * far below a _Float16's. A subnormal _Float16 is shifted up until its
 * leading bit is the implicit one, at most ten places, and the exponent
 * goes down by as many. Inlined in each caller, at -O0 too, so the object
 * holds no call even to a function of its own.
 */
[[gnu::always_inline]]
static inline uint64_t widen_half(uint32_t magnitude, int fraction, int bias, uint64_t infinity) {
    int exponent = (int)(magnitude >> HALF_FRACTION);
    uint64_t significand = magnitude & 0x3ffu;
    if (exponent == 0x1f) {
        if (significand == 0) return infinity;
        return infinity | ((uint64_t)1 << (fraction - 1)) | (significand << (fraction - HALF_FRACTION));
    }
    if (exponent == 0) {
        if (significand == 0) return 0;
        exponent = 1;
        while (!(significand & 0x400u)) {
            significand <<= 1;
            exponent--;
        }
        significand &= 0x3ffu;
    }
    return ((uint64_t)(exponent - HALF_BIAS + bias) << fraction) | (significand << (fraction - HALF_FRACTION));
}

/* _Float16 to float. */
float __extendhfsf2(_Float16 a) {
    half_word in = { .value = a };
    float_word out;
    out.bits = ((uint32_t)(in.bits & 0x8000u) << 16) |
               (uint32_t)widen_half(in.bits & 0x7fffu, FLOAT_FRACTION, FLOAT_BIAS, FLOAT_INFINITY);
    return out.value;
}

/* _Float16 to double. */
double __extendhfdf2(_Float16 a) {
    half_word in = { .value = a };
    double_word out;
    out.bits = ((uint64_t)(in.bits & 0x8000u) << 48) |
               widen_half(in.bits & 0x7fffu, DOUBLE_FRACTION, DOUBLE_BIAS, DOUBLE_INFINITY);
    return out.value;
}

/*
 * __bf16 to float: a __bf16 is the top half of a float, so its bits move up
 * 16 places, its subnormals too, and a NaN gets its quiet bit.
 *
 * The parameter is a _Float16, which is passed where a __bf16 is, in the
 * low 16 bits of xmm0 or in h0, and whose bits arrive as they were. clang
 * at -O0 on x86_64 widens a __bf16 parameter to a float and narrows it
 * back before it can read its bits, with a call to __truncsfbf2, which a
 * _Float16 does not need.
 */
float __extendbfsf2(_Float16 a) {
    half_word in = { .value = a };
    float_word out;
    out.bits = (uint32_t)in.bits << 16;
    if ((out.bits & 0x7fffffffu) > FLOAT_INFINITY) out.bits |= 0x00400000u;
    return out.value;
}

/* --- Narrowing --- */

/*
 * The magnitude of a float or a double, `magnitude`, of `wide_fraction`
 * fraction bits, exponent bias `wide_bias` and infinity `wide_infinity`,
 * rounded to nearest, ties to even, to the magnitude of a narrower format
 * of `fraction` fraction bits, bias `bias` and infinity `infinity`, whose
 * exponents reach no lower than the wider one's.
 *
 * A NaN keeps the top `fraction` bits of its fraction, with the quiet bit
 * set. A value whose exponent fits the narrow format as a normal one is
 * rebiased in place, by subtracting the difference of the biases from the
 * exponent field, and its `shift` low bits are rounded away: adding half a
 * unit less one, plus the unit's last bit, carries into the unit exactly
 * when the dropped bits are above half or are half and the unit is odd. A
 * carry out of the fraction goes into the exponent, as the value does, so
 * the largest finite value rounds up to the infinity. One whose exponent is
 * too large for any finite value is the infinity.
 *
 * A smaller value is a subnormal of the narrow format, or zero: its
 * significand, with the implicit bit for a normal one, holds the value in
 * units of the wide format's last place at its exponent, and is shifted
 * right by as many places as that unit is below the narrow format's
 * smallest subnormal, then rounded as above. A shift wider than the
 * significand leaves a value below half the smallest subnormal, which is
 * zero. Inlined in each caller, as widen_half is.
 */
[[gnu::always_inline]]
static inline uint64_t narrow(uint64_t magnitude, int wide_fraction, int wide_bias, uint64_t wide_infinity,
                              int fraction, int bias, uint64_t infinity) {
    int shift = wide_fraction - fraction;
    uint64_t wide_mask = ((uint64_t)1 << wide_fraction) - 1;
    if (magnitude > wide_infinity)
        return infinity | ((uint64_t)1 << (fraction - 1)) | ((magnitude & wide_mask) >> shift);
    int wide_exponent = (int)(magnitude >> wide_fraction);
    int exponent = wide_exponent - wide_bias + bias;
    if (exponent >= (int)(infinity >> fraction)) return infinity;
    if (exponent >= 1) {
        uint64_t rebiased = magnitude - ((uint64_t)(wide_bias - bias) << wide_fraction);
        uint64_t round = ((uint64_t)1 << (shift - 1)) - 1 + ((rebiased >> shift) & 1);
        return (rebiased + round) >> shift;
    }
    uint64_t significand = magnitude & wide_mask;
    if (wide_exponent != 0) significand |= (uint64_t)1 << wide_fraction;
    else wide_exponent = 1;
    int places = shift + (wide_bias - bias + 1) - wide_exponent;
    if (places > wide_fraction + 1) return 0;
    uint64_t result = significand >> places;
    uint64_t rest = significand & (((uint64_t)1 << places) - 1);
    uint64_t half = (uint64_t)1 << (places - 1);
    if (rest > half || (rest == half && (result & 1))) result++;
    return result;
}

/* float to _Float16. */
_Float16 __truncsfhf2(float a) {
    float_word in = { .value = a };
    half_word out;
    out.bits = (uint16_t)(((in.bits >> 16) & 0x8000u) |
                          narrow(in.bits & 0x7fffffffu, FLOAT_FRACTION, FLOAT_BIAS, FLOAT_INFINITY,
                                 HALF_FRACTION, HALF_BIAS, HALF_INFINITY));
    return out.value;
}

/* double to _Float16, rounded once. */
_Float16 __truncdfhf2(double a) {
    double_word in = { .value = a };
    half_word out;
    out.bits = (uint16_t)(((in.bits >> 48) & 0x8000u) |
                          narrow(in.bits & 0x7fffffffffffffffu, DOUBLE_FRACTION, DOUBLE_BIAS, DOUBLE_INFINITY,
                                 HALF_FRACTION, HALF_BIAS, HALF_INFINITY));
    return out.value;
}

/* float to __bf16: the biases are the same, so every finite value but one
 * that rounds up past the largest takes the normal path's rounding of the
 * low 16 bits, the subnormals too. */
__bf16 __truncsfbf2(float a) {
    float_word in = { .value = a };
    bf16_word out;
    out.bits = (uint16_t)(((in.bits >> 16) & 0x8000u) |
                          narrow(in.bits & 0x7fffffffu, FLOAT_FRACTION, FLOAT_BIAS, FLOAT_INFINITY,
                                 BF16_FRACTION, BF16_BIAS, BF16_INFINITY));
    return out.value;
}

/* double to __bf16, rounded once. */
__bf16 __truncdfbf2(double a) {
    double_word in = { .value = a };
    bf16_word out;
    out.bits = (uint16_t)(((in.bits >> 48) & 0x8000u) |
                          narrow(in.bits & 0x7fffffffffffffffu, DOUBLE_FRACTION, DOUBLE_BIAS, DOUBLE_INFINITY,
                                 BF16_FRACTION, BF16_BIAS, BF16_INFINITY));
    return out.value;
}

/* _Float16 to __bf16: the _Float16 widened to a float, exactly, and that
 * rounded once to a __bf16, whose range holds every _Float16. A NaN keeps
 * the top 7 bits of its fraction. */
__bf16 __trunchfbf2(_Float16 a) {
    half_word in = { .value = a };
    bf16_word out;
    uint32_t magnitude = (uint32_t)widen_half(in.bits & 0x7fffu, FLOAT_FRACTION, FLOAT_BIAS, FLOAT_INFINITY);
    out.bits = (uint16_t)((in.bits & 0x8000u) |
                          narrow(magnitude, FLOAT_FRACTION, FLOAT_BIAS, FLOAT_INFINITY,
                                 BF16_FRACTION, BF16_BIAS, BF16_INFINITY));
    return out.value;
}

/* --- Counting bits --- */

/*
 * Each counts in parallel within the word: the bits of each pair are added
 * into the pair, the pairs of each nibble into the nibble, the nibbles of
 * each byte into the byte, and the multiplication adds every byte into the
 * top one. No loop that GCC would take for a popcount, and no
 * __builtin_popcount, which here would be a call of the function it is
 * in.
 */

/* The number of bits set in `a`. */
int __popcountsi2(uint32_t a) {
    a = a - ((a >> 1) & 0x55555555u);
    a = (a & 0x33333333u) + ((a >> 2) & 0x33333333u);
    a = (a + (a >> 4)) & 0x0f0f0f0fu;
    return (int)((a * 0x01010101u) >> 24);
}

/* The number of bits set in `a`. */
int __popcountdi2(uint64_t a) {
    a = a - ((a >> 1) & 0x5555555555555555u);
    a = (a & 0x3333333333333333u) + ((a >> 2) & 0x3333333333333333u);
    a = (a + (a >> 4)) & 0x0f0f0f0f0f0f0f0fu;
    return (int)((a * 0x0101010101010101u) >> 56);
}
