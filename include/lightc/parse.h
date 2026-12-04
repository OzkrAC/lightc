#ifndef LIGHTC_PARSE_H
#define LIGHTC_PARSE_H

#include "types.h"

/*
 * Numbers read from text: whole numbers in decimal, durations, and decimal
 * numbers with a fraction or an exponent, rounded to a double or a float.
 *
 * Text and length: each function takes the text and its length in bytes,
 * and reads text[0] to text[length - 1] and no byte past them, so the text
 * needs no NUL after it: a field in the middle of a line, a buffer read
 * from a file or an argument cut out of a longer one is parsed in place. A
 * NUL among those bytes is a byte like any other, which no number holds.
 * NULL text is no text, whatever the length, and gives LC_ERR_INVAL as the
 * empty text does.
 *
 * None of them makes a system call, keeps state or allocates, so a signal
 * handler and the child of a raw clone may call any of them, and two
 * threads may call them at once.
 *
 * The whole text is the number. Nothing may come before or after it: no
 * space, tab or newline, so a caller that reads a line drops its newline
 * first. Digits are ASCII '0' to '9', in decimal, and a whole number, or
 * the part of a number before its point, has no zero in front but in "0"
 * itself: "00", "007", "00.5" and "0x1f" are refused, so no text is read
 * as one number here and as another by a reader that takes a leading zero
 * for octal or "0x" for hexadecimal.
 *
 * Errors, in .error, with .value 0:
 *
 *   - LC_ERR_INVAL: the text is not of the form the function takes, or the
 *     bounds are the wrong way round (min above max), or the pointer the
 *     value goes to is NULL. The form is checked over the whole text
 *     before any value, so text that is not a number gives LC_ERR_INVAL
 *     however many digits it holds.
 *   - LC_ERR_RANGE: the text is of that form, but what it says is outside
 *     [min, max], or more than the result can hold. A value is never
 *     wrapped or clamped.
 */

/*
 * Read text as a whole number in decimal from min to max, with a '-' in
 * front if it is negative.
 *
 * It takes "-9223372036854775808" (INT64_MIN) to "9223372036854775807"
 * (INT64_MAX). It refuses with LC_ERR_INVAL the empty text, a '+', a
 * space anywhere, a zero in front ("01", "-01"), a '-' alone or twice,
 * and "-0": zero has no sign, and only "0" writes it. A number of that
 * form below min or above max gives LC_ERR_RANGE, and so does one past
 * INT64_MIN or INT64_MAX, however long. For a range of one value, min
 * equals max.
 *
 *   lc_result r = lc_parse_int64(text, length, -1000, 1000);
 *   if (r.error) return r;      // LC_ERR_INVAL or LC_ERR_RANGE
 *   int32_t score = (int32_t)r.value;
 */
[[nodiscard, gnu::pure]]
lc_result lc_parse_int64(const char *text, size_t length, int64_t min, int64_t max);

/*
 * Read text as a whole number in decimal from min to max, with no sign.
 *
 * As lc_parse_int64, but it takes "0" to "18446744073709551615"
 * (UINT64_MAX), and no sign at all: "-1" and "-0" give LC_ERR_INVAL, as
 * does "+1". .value holds the number's 64 bits, so read it as
 * (uint64_t)r.value: a number above INT64_MAX is negative as an int64_t.
 *
 *   lc_result r = lc_parse_uint64(text, length, 0, UINT32_MAX);
 *   if (r.error) return r;
 *   uint32_t uid = (uint32_t)r.value;
 */
[[nodiscard, gnu::pure]]
lc_result lc_parse_uint64(const char *text, size_t length, uint64_t min, uint64_t max);

/*
 * Read text as a duration, in milliseconds, from min_ms to max_ms.
 *
 * A duration is a number and its unit, with nothing between them:
 *
 *   "500ms"  milliseconds
 *   "2s"     seconds, 1000 ms
 *   "1m"     minutes, 60 s
 *   "1h"     hours, 60 m
 *   "1d"     days, 24 h
 *   "90"     a number with no unit is seconds, as sleep(1) reads it
 *
 * The number is a whole number as lc_parse_uint64 takes it, then, in any
 * unit but ms, a point and one to three digits if it has a part of the
 * unit: thousandths of it, so the duration is always a whole number of
 * milliseconds. "1.5m" is 90000 ms, "0.25s" 250 ms and "1.001s" 1001 ms.
 *
 * LC_ERR_INVAL, as for anything else not of that form: a sign ("-1s",
 * "+1s"; a duration is never negative), a space ("1 s"), another unit or
 * a capital ("1sec", "1us", "1M"), a point with no digit before or after
 * it ("1.", ".5s"), a fourth digit after it ("1.0001s"), a part of a
 * millisecond ("1.5ms"), a zero in front ("05s"), and more than one part
 * ("1m30s": write "90s" or "1.5m").
 *
 * LC_ERR_RANGE: a duration below min_ms or above max_ms, or one of more
 * than INT64_MAX ms, about 292 million years, which each unit reaches at
 * its own number: "2562047788015h" is 9223372036854000000 ms, and
 * "2562047788016h" is too many. min_ms may be below 0, which no duration
 * is.
 *
 *   lc_result r = lc_parse_duration_ms(text, length, 1, INT32_MAX);
 *   if (r.error) return r;
 *   int32_t timeout_ms = (int32_t)r.value;
 */
[[nodiscard, gnu::pure]]
lc_result lc_parse_duration_ms(const char *text, size_t length, int64_t min_ms, int64_t max_ms);

/*
 * Read text as a decimal number, rounded to the nearest double.
 *
 * The form is JSON's number (RFC 8259): a '-' in front if it is negative;
 * the whole part, "0" or digits with no zero in front; then a point and
 * one or more digits, or none; then 'e' or 'E', a '+' or a '-' or
 * neither, and one or more digits, or none. So "0", "-0", "42", "0.5",
 * "3.14159", "-1.5e-7", "6.02214076e23", "1E+10" and "1e007" are numbers:
 * the exponent may have zeros in front, as printf's "%e" writes "1e+07".
 *
 * LC_ERR_INVAL, as for anything else not of that form: a '+' in front
 * ("+1"), a point with no digit before or after it (".5", "5.", "-.5"),
 * a zero in front of the whole part ("01", "00.5", "-01"), an 'e' with no
 * digit after it ("1e", "1e+"), a second point or a point in the exponent
 * ("1.2.3", "1e1.5"), a space anywhere, "inf", "infinity" and "nan" in
 * any case, hexadecimal ("0x1p3"), separators ("1_000", "1,5") and
 * suffixes ("1.5f"). So the value is never an infinity or a NaN: a
 * program that takes "inf" checks for it first.
 *
 * The number is rounded once, from the exact value of all its digits,
 * however many, to the nearest double, ties to even, as strtod rounds in
 * the default rounding mode: "0.1" is 0x3fb999999999999a, and
 * "9007199254740993", halfway between 2^53 and the double above it, is
 * 2^53, the even one of the two. It takes no floating-point arithmetic,
 * so the rounding mode of the floating-point environment does not change
 * it, and both arches give the same bits.
 *
 * LC_ERR_RANGE: a number that rounds to infinity, one of 2^1024 - 2^970,
 * about 1.7976931348623158e308, or more in magnitude, such as "1e309",
 * for which strtod gives HUGE_VAL and ERANGE. A number too small for a
 * double is no error, as each double near it is as close as doubles come
 * there: it rounds to the nearest subnormal, or, below half the smallest
 * one, 2^-1075, about 2.4703282292062327e-324, to a zero of its sign, so
 * "1e-400" gives 0 and "-1e-400" -0. "-0" and "-0.0" give -0 too.
 *
 * *value receives the double, or 0 on an error.
 *
 *   double temperature;
 *   lc_result r = lc_parse_f64(text, length, &temperature);
 *   if (r.error) return r;      // LC_ERR_INVAL or LC_ERR_RANGE
 *   if (!(temperature >= 0 && temperature <= 2)) return lc_err(LC_ERR_RANGE);
 */
[[nodiscard]]
lc_result lc_parse_f64(const char *text, size_t length, double *value);

/*
 * Read text as a decimal number, rounded to the nearest float.
 *
 * As lc_parse_f64, of the same form, but rounded once from the text's
 * exact value to a float: not to a double and then to a float, which
 * would round twice. "1.000000059604644775390625000000000001", just above
 * the halfway point between 1 and the float above it, is that float, as
 * strtof gives it, where (float)strtod(...) gives 1.
 *
 * LC_ERR_RANGE from 2^128 - 2^103, about 3.4028235677973366e38, in
 * magnitude, such as "1e39". Below half the smallest subnormal, 2^-150,
 * about 7.0064923216240854e-46, a number rounds to a zero of its sign,
 * with no error.
 *
 * *value receives the float, or 0 on an error.
 */
[[nodiscard]]
lc_result lc_parse_f32(const char *text, size_t length, float *value);

#endif /* LIGHTC_PARSE_H */
