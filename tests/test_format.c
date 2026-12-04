/*
 * test_format.c — tests for lightc format builder.
 */

#include "test.h"
#include <lightc/format.h>
#include <lightc/string.h>

/* ===== lc_format_start / lc_format_finish ===== */

static void test_format_lifecycle(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 0);
    TEST_ASSERT_EQ(buf[0], '\0');
    TEST_ASSERT(!lc_format_has_overflow(&fmt));
}

/* ===== lc_format_add_string ===== */

static void test_format_add_string(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_string(&fmt, "hello", 5);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 5);
    TEST_ASSERT_STR_EQ(buf, 5, "hello", 5);
}

static void test_format_add_text(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_text(&fmt, "world");
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 5);
    TEST_ASSERT_STR_EQ(buf, 5, "world", 5);
}

static void test_format_add_multiple_strings(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_string(&fmt, "hello", 5);
    lc_format_add_string(&fmt, " ", 1);
    lc_format_add_string(&fmt, "world", 5);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 11);
    TEST_ASSERT_STR_EQ(buf, 11, "hello world", 11);
}

/* ===== lc_format_add_char ===== */

static void test_format_add_char(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_char(&fmt, 'A');
    lc_format_add_char(&fmt, 'B');
    lc_format_add_char(&fmt, 'C');
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 3);
    TEST_ASSERT_STR_EQ(buf, 3, "ABC", 3);
}

/* ===== lc_format_add_signed ===== */

static void test_format_signed_positive(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_signed(&fmt, 42);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 2);
    TEST_ASSERT_STR_EQ(buf, 2, "42", 2);
}

static void test_format_signed_negative(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_signed(&fmt, -123);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 4);
    TEST_ASSERT_STR_EQ(buf, 4, "-123", 4);
}

static void test_format_signed_zero(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_signed(&fmt, 0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 1);
    TEST_ASSERT_STR_EQ(buf, 1, "0", 1);
}

static void test_format_signed_int64_min(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    /* INT64_MIN = -9223372036854775808 */
    lc_format_add_signed(&fmt, (int64_t)(-9223372036854775807LL - 1));
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 20);
    TEST_ASSERT_STR_EQ(buf, 20, "-9223372036854775808", 20);
}

/* ===== lc_format_add_unsigned ===== */

static void test_format_unsigned_zero(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_unsigned(&fmt, 0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 1);
    TEST_ASSERT_STR_EQ(buf, 1, "0", 1);
}

static void test_format_unsigned_max(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    /* UINT64_MAX = 18446744073709551615 */
    lc_format_add_unsigned(&fmt, 18446744073709551615ULL);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 20);
    TEST_ASSERT_STR_EQ(buf, 20, "18446744073709551615", 20);
}

static void test_format_unsigned_small(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_unsigned(&fmt, 255);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 3);
    TEST_ASSERT_STR_EQ(buf, 3, "255", 3);
}

/* ===== lc_format_add_hex ===== */

static void test_format_hex_zero(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_hex(&fmt, 0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0x0", 3);
}

static void test_format_hex_value(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_hex(&fmt, 0xDEAD);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0xdead", 6);
}

static void test_format_hex_255(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_hex(&fmt, 255);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0xff", 4);
}

/* ===== lc_format_add_bool ===== */

static void test_format_bool_true(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_bool(&fmt, true);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "true", 4);
}

static void test_format_bool_false(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_bool(&fmt, false);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "false", 5);
}

/* ===== lc_format_add_binary ===== */

static void test_format_binary_zero(void) {
    char buf[128];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_binary(&fmt, 0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0b0", 3);
}

static void test_format_binary_value(void) {
    char buf[128];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_binary(&fmt, 0b1010);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0b1010", 6);
}

static void test_format_binary_255(void) {
    char buf[128];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_binary(&fmt, 255);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0b11111111", 10);
}

/* ===== Overflow handling ===== */

static void test_format_overflow_small_buffer(void) {
    char buf[4]; /* capacity=4, usable=3 (reserve 1 for null) */
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_string(&fmt, "hello", 5);
    size_t len = lc_format_finish(&fmt);
    /* Would have written 5 chars, but only 3 fit */
    TEST_ASSERT_EQ(len, 5);
    TEST_ASSERT(lc_format_has_overflow(&fmt));
    /* Buffer should be null-terminated at capacity */
    TEST_ASSERT_EQ(buf[3], '\0');
    /* First 3 chars should be correct */
    TEST_ASSERT_STR_EQ(buf, 3, "hel", 3);
}

/* lc_format_length: what the buffer holds. It equals finish's length while
 * the text fits, stops at the buffer's room after an overflow, where finish
 * gives the whole text's length, and is 0 for a buffer of no room. */
static void test_format_length(void) {
    char buf[16];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_text(&fmt, "short");
    TEST_ASSERT_EQ(lc_format_finish(&fmt), (size_t)5);
    TEST_ASSERT_EQ(lc_format_length(&fmt), (size_t)5);

    char small[8];
    fmt = lc_format_start(small, sizeof(small));
    lc_format_add_text(&fmt, "2026-03-15 21:30:00");
    TEST_ASSERT_EQ(lc_format_finish(&fmt), (size_t)19);
    TEST_ASSERT_EQ(lc_format_length(&fmt), (size_t)7);
    TEST_ASSERT_STR_EQ(small, lc_format_length(&fmt), "2026-03", 7);
    TEST_ASSERT_EQ(small[7], '\0');

    fmt = lc_format_start(small, 0);
    lc_format_add_text(&fmt, "x");
    TEST_ASSERT_EQ(lc_format_finish(&fmt), (size_t)1);
    TEST_ASSERT_EQ(lc_format_length(&fmt), (size_t)0);
}

static void test_format_overflow_exact_fit(void) {
    char buf[6]; /* capacity=6, usable=5 */
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_string(&fmt, "hello", 5);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 5);
    TEST_ASSERT(!lc_format_has_overflow(&fmt));
    TEST_ASSERT_STR_EQ(buf, 5, "hello", 5);
    TEST_ASSERT_EQ(buf[5], '\0');
}

static void test_format_overflow_one_byte_buffer(void) {
    char buf[1]; /* capacity=1, usable=0 */
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_char(&fmt, 'X');
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 1);
    TEST_ASSERT(lc_format_has_overflow(&fmt));
    TEST_ASSERT_EQ(buf[0], '\0');
}

/* ===== lc_format_add_newline ===== */

static void test_format_newline(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_text(&fmt, "line1");
    lc_format_add_newline(&fmt);
    lc_format_add_text(&fmt, "line2");
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 11);
    TEST_ASSERT_STR_EQ(buf, 11, "line1\nline2", 11);
}

/* ===== lc_format_add_repeat ===== */

static void test_format_repeat(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_repeat(&fmt, '=', 5);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(len, 5);
    TEST_ASSERT_STR_EQ(buf, 5, "=====", 5);
}

/* ===== lc_format_add_double ===== */

static void test_format_double_zero(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, 0.0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "0.000000", 8);
}

static void test_format_double_positive(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, 1.5);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "1.500000", 8);
}

static void test_format_double_negative(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, -3.14);
    size_t len = lc_format_finish(&fmt);
    /* -3.14 -> "-3.140000" */
    TEST_ASSERT_STR_EQ(buf, len, "-3.140000", 9);
}

static void test_format_double_nan(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, __builtin_nan(""));
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "nan", 3);
}

static void test_format_double_inf(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, __builtin_inf());
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "inf", 3);
}

static void test_format_double_neg_inf(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, -__builtin_inf());
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "-inf", 4);
}

static void test_format_double_precision(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double_precision(&fmt, 3.14159, 2);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "3.14", 4);
}

static void test_format_double_neg_zero(void) {
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof(buf));
    lc_format_add_double(&fmt, -0.0);
    size_t len = lc_format_finish(&fmt);
    TEST_ASSERT_STR_EQ(buf, len, "-0.000000", 9);
}

/* ===== main ===== */

/* A zero-capacity buffer has no room even for the terminator: finish must not
 * write (which would be one byte out of bounds), and content must overflow. */
static void test_format_zero_capacity(void) {
    char buf[4] = { 0x7F, 0x7F, 0x7F, 0x7F };
    lc_format fmt = lc_format_start(buf, 0);
    lc_format_add_text(&fmt, "hello");
    (void)lc_format_finish(&fmt);
    TEST_ASSERT_EQ(buf[0], (char)0x7F);           /* canary intact: nothing written */
    TEST_ASSERT(lc_format_has_overflow(&fmt));
}

/* Finite doubles >= 2^64 must print their exact integer value, not "inf". */
static void test_format_large_double(void) {
    char buf[64];
    lc_format a = lc_format_start(buf, sizeof(buf));
    lc_format_add_double_precision(&a, 1e20, 0);
    size_t na = lc_format_finish(&a);
    TEST_ASSERT_STR_EQ(buf, na, "100000000000000000000", 21);

    lc_format b = lc_format_start(buf, sizeof(buf));
    lc_format_add_double_precision(&b, -1e20, 0);
    size_t nb = lc_format_finish(&b);
    TEST_ASSERT_STR_EQ(buf, nb, "-100000000000000000000", 22);
}

/* ===== The double's digits, rounded from its exact value ===== */

/* Does lc_format_add_double_precision give expected, of a string literal? */
#define EXPECT_DOUBLE(value, precision, expected)                           \
    do {                                                                    \
        char db_[512];                                                      \
        lc_format df_ = lc_format_start(db_, sizeof db_);                   \
        lc_format_add_double_precision(&df_, (value), (precision));         \
        (void)lc_format_finish(&df_);                                       \
        TEST_ASSERT_STR_EQ(db_, lc_format_length(&df_),                     \
                           expected, sizeof(expected) - 1);                 \
    } while (0)

/* Each expected text is glibc's printf("%.*f") of the same double. A tie
 * goes to the even digit, on the double's exact value: 0.0078125 is
 * exactly halfway at the seventh digit. 2.675 is a little below its
 * decimal, 2.67499999999999982236431605997495353221893310546875, so it
 * rounds down, and 0.9999995 a little above, so it carries into the whole
 * part. The rounding before 0.2.0-rc2 multiplied the fraction as a double
 * and added 0.5, which gave "0.007813" for the first. */
static void test_format_double_rounding(void) {
    EXPECT_DOUBLE(0.0078125, 6, "0.007812");
    EXPECT_DOUBLE(-0.0078125, 6, "-0.007812");
    EXPECT_DOUBLE(0.125, 2, "0.12");
    EXPECT_DOUBLE(0.375, 2, "0.38");
    EXPECT_DOUBLE(2.5, 0, "2");
    EXPECT_DOUBLE(3.5, 0, "4");
    EXPECT_DOUBLE(4503599627370495.5, 0, "4503599627370496");
    EXPECT_DOUBLE(5e-7, 6, "0.000000");
    EXPECT_DOUBLE(1.5e-6, 6, "0.000002");
    EXPECT_DOUBLE(0.9999995, 6, "1.000000");
    EXPECT_DOUBLE(2.675, 2, "2.67");
    EXPECT_DOUBLE(123456789.123456789, 6, "123456789.123457");
    EXPECT_DOUBLE(0.1, 18, "0.100000000000000006");
    EXPECT_DOUBLE(1e-300, 6, "0.000000");
    EXPECT_DOUBLE(0x1p-1074, 18, "0.000000000000000000");
    EXPECT_DOUBLE(1e20, 6, "100000000000000000000.000000");
}

/* ===== LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE ===== */

/* Does LC_FORMAT of the arguments after expected, a string literal, give
 * it whole: that text, a NUL after it, its length and no error? */
#define EXPECT_FORMAT(expected, ...)                                        \
    do {                                                                    \
        char fb_[512];                                                      \
        lc_result fr_ = LC_FORMAT(fb_, sizeof fb_, __VA_ARGS__);            \
        TEST_ASSERT_EQ(fr_.error, LC_OK);                                   \
        TEST_ASSERT_EQ(fr_.value, (int64_t)(sizeof(expected) - 1));         \
        TEST_ASSERT_STR_EQ(fb_, (size_t)fr_.value,                          \
                           expected, sizeof(expected) - 1);                 \
        TEST_ASSERT_EQ(fb_[sizeof(expected) - 1], '\0');                    \
    } while (0)

/* Text: a literal, char arrays, char pointers, const or not, and NULL. */
static void test_format_macro_text(void) {
    char array[16] = "array";
    const char const_array[] = "const array";
    char *pointer = array;
    const char *const_pointer = const_array;
    const char *const fixed = "fixed";
    char *null_text = NULL;
    const char *null_const_text = NULL;
    EXPECT_FORMAT("literal", "literal");
    EXPECT_FORMAT("array const array", array, " ", const_array);
    EXPECT_FORMAT("array const array fixed", pointer, " ", const_pointer, " ", fixed);
    EXPECT_FORMAT("(null) (null)", null_text, " ", null_const_text);
    EXPECT_FORMAT("", "");
    EXPECT_FORMAT("a" "b", "a" "b");
}

/* bool: C23's true and false are bools, and so is a cast comparison. */
static void test_format_macro_bool(void) {
    bool yes = true, no = false;
    int a = 1, b = 2;
    EXPECT_FORMAT("true false", yes, " ", no);
    EXPECT_FORMAT("true false", true, " ", false);
    EXPECT_FORMAT("false true", (bool)(a == b), " ", (bool)(a < b));
    /* A comparison is an int in C. */
    EXPECT_FORMAT("0 1", a == b, " ", a < b);
}

/* char is the character; a character constant is an int. */
static void test_format_macro_char(void) {
    char c = 'x';
    const char d = 'y';
    EXPECT_FORMAT("x", c);
    EXPECT_FORMAT("[y]", "[", d, "]");
    EXPECT_FORMAT("z", (char)'z');
    EXPECT_FORMAT("120", 'x');
    EXPECT_FORMAT("\xe9", (char)0xe9);
}

/* Every signed type, at its least value, and the typedefs of them. */
static void test_format_macro_signed(void) {
    signed char sc = -128;
    short s = -32768;
    int i = -2147483647 - 1;
    long l = -9223372036854775807L - 1;
    long long ll = -9223372036854775807LL - 1;
    int8_t i8 = -1;
    int32_t i32 = 42;
    int64_t i64 = 9223372036854775807LL;
    lc_sysret sr = -LC_ERR_NOENT;
    EXPECT_FORMAT("-128 -32768 -2147483648", sc, " ", s, " ", i);
    EXPECT_FORMAT("-9223372036854775808 -9223372036854775808", l, " ", ll);
    EXPECT_FORMAT("-1 42 9223372036854775807 -2", i8, " ", i32, " ", i64, " ", sr);
    EXPECT_FORMAT("0 -7", 0, " ", -7);
}

/* Every unsigned type, at its greatest value, and the typedefs of them. */
static void test_format_macro_unsigned(void) {
    unsigned char uc = 255;
    unsigned short us = 65535;
    unsigned int ui = 4294967295u;
    unsigned long ul = 18446744073709551615UL;
    unsigned long long ull = 18446744073709551615ULL;
    uint8_t u8 = 7;
    size_t size = 4096;
    uint64_t u64 = 0;
    EXPECT_FORMAT("255 65535 4294967295", uc, " ", us, " ", ui);
    EXPECT_FORMAT("18446744073709551615 18446744073709551615", ul, " ", ull);
    EXPECT_FORMAT("7 4096 0", u8, " ", size, " ", u64);
}

/* An enum is its integer: a constant of one is an int, and a variable
 * of one is the integer type the compiler gave it. */
typedef enum { FORMAT_RED = -1, FORMAT_GREEN = 2 } format_colour;
typedef enum { FORMAT_UP = 3 } format_direction;

static void test_format_macro_enum(void) {
    format_colour colour = FORMAT_RED;
    format_direction direction = FORMAT_UP;
    EXPECT_FORMAT("-1 2 3", colour, " ", FORMAT_GREEN, " ", direction);
    EXPECT_FORMAT("2", LC_ERR_NOENT);
}

/* float and double as printf's "%f": six digits after the point. */
static void test_format_macro_double(void) {
    double d = 1.5;
    float f = 0.1f;
    EXPECT_FORMAT("1.500000 0.100000", d, " ", f);
    EXPECT_FORMAT("-3.140000", -3.14);
    EXPECT_FORMAT("0.007812", 0.0078125);
    EXPECT_FORMAT("-0.000000 nan inf -inf", -0.0, " ", __builtin_nan(""), " ",
                  __builtin_inf(), " ", -__builtin_inf());
    EXPECT_FORMAT("100000000000000000000.000000", 1e20);
}

/* Any other object pointer: "0x" and its address in hex. */
static void test_format_macro_pointer(void) {
    int value = 0;
    int *at = (int *)(uintptr_t)0xdeadbeef0;
    const void *cv = (const void *)(uintptr_t)0x1000;
    volatile int *vp = (volatile int *)(uintptr_t)0xabc;
    void *null_pointer = NULL;
    uint8_t *bytes = (uint8_t *)(uintptr_t)0x10;
    EXPECT_FORMAT("0xdeadbeef0 0x1000 0xabc", at, " ", cv, " ", vp);
    EXPECT_FORMAT("0x0 0x0 0x0", null_pointer, " ", NULL, " ", nullptr);
    /* unsigned char *, as uint8_t * is, is a pointer, not text. */
    EXPECT_FORMAT("0x10", bytes);

    char buf[32];
    lc_format fmt = lc_format_start(buf, sizeof buf);
    lc_format_add_pointer(&fmt, &value);
    (void)lc_format_finish(&fmt);
    char got[32];
    lc_result r = LC_FORMAT(got, sizeof got, &value);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_STR_EQ(got, (size_t)r.value, buf, lc_format_length(&fmt));
}

/* 16 arguments, then 32, the most the macros take, in one call. */
static void test_format_macro_many(void) {
    EXPECT_FORMAT("a1b2c3d4e5f6g7h8", "a", 1, "b", 2, "c", 3, "d", 4,
                  "e", 5, "f", 6, "g", 7, "h", 8);
    EXPECT_FORMAT("0123456789abcdef0123456789ABCDEF",
                  0, 1, 2, 3, 4, 5, 6, 7, 8, 9, "a", "b", "c", "d", "e", "f",
                  0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u,
                  (char)'A', (char)'B', (char)'C', (char)'D', (char)'E', (char)'F');
}

/* Each argument is evaluated once, in no set order. */
static void test_format_macro_once(void) {
    int a = 1, b = 2, c = 3;
    char buf[32];
    lc_result r = LC_FORMAT(buf, sizeof buf, a++, ",", b++, ",", c++);
    TEST_ASSERT_EQ(a, 2);
    TEST_ASSERT_EQ(b, 3);
    TEST_ASSERT_EQ(c, 4);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_STR_EQ(buf, (size_t)r.value, "1,2,3", 5);
}

/* A text that misses its buffer by one byte: "pid 1234" and its NUL need 9
 * bytes. In 9 it fits; in 8 it is cut to 7 bytes and a NUL, .value is 7
 * and .error LC_ERR_NAMETOOLONG; nothing past the 8 bytes is written. */
static void test_format_macro_cut_by_one(void) {
    char buf[12];
    lc_bytes_fill(buf, 0x7f, sizeof buf);
    lc_result r = LC_FORMAT(buf, 9, "pid ", 1234);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, (int64_t)8);
    TEST_ASSERT_STR_EQ(buf, 8, "pid 1234", 8);
    TEST_ASSERT_EQ(buf[8], '\0');
    TEST_ASSERT_EQ(buf[9], (char)0x7f);

    lc_bytes_fill(buf, 0x7f, sizeof buf);
    r = LC_FORMAT(buf, 8, "pid ", 1234);
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)7);
    TEST_ASSERT_STR_EQ(buf, 7, "pid 123", 7);
    TEST_ASSERT_EQ(buf[7], '\0');
    TEST_ASSERT_EQ(buf[8], (char)0x7f);

    /* The empty text needs one byte, for its NUL. */
    r = LC_FORMAT(buf, 1, "");
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT_EQ(buf[0], '\0');
    r = LC_FORMAT(buf, 1, "x");
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT_EQ(buf[0], '\0');
}

/* A size of 0 writes nothing, takes a NULL buffer, and is a cut. */
static void test_format_macro_size_zero(void) {
    char buf[4] = { 0x7f, 0x7f, 0x7f, 0x7f };
    lc_result r = LC_FORMAT(buf, 0, "x", 1);
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    TEST_ASSERT_EQ(buf[0], (char)0x7f);
    r = LC_FORMAT(NULL, 0, "");
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
}

/* LC_FORMAT_ADD appends to an lc_format, as in a loop, and the format's
 * overflow says when it ran out. */
static void test_format_macro_add(void) {
    const char *names[] = { "openat2", "pidfd", "io_uring" };
    char buf[64];
    lc_format fmt = lc_format_start(buf, sizeof buf);
    for (size_t i = 0; i < 3; i++)
        LC_FORMAT_ADD(&fmt, i ? ", " : "missing: ", names[i]);
    LC_FORMAT_ADD(&fmt, " (", 3, ")");
    size_t whole = lc_format_finish(&fmt);
    TEST_ASSERT_EQ(whole, (size_t)37);
    TEST_ASSERT_STR_EQ(buf, lc_format_length(&fmt), "missing: openat2, pidfd, io_uring (3)", 37);
    TEST_ASSERT(!lc_format_has_overflow(&fmt));

    char small[8];
    fmt = lc_format_start(small, sizeof small);
    LC_FORMAT_ADD(&fmt, "value=", 123);
    TEST_ASSERT(lc_format_has_overflow(&fmt));
    TEST_ASSERT_EQ(lc_format_finish(&fmt), (size_t)9);
    TEST_ASSERT_STR_EQ(small, lc_format_length(&fmt), "value=1", 7);
}

/* An array built by hand, with a kind the library does not know, which
 * adds nothing, and the constructors called by name. */
static void test_format_args_by_hand(void) {
    lc_format_arg args[] = {
        lc_format_arg_text("n="),
        lc_format_arg_signed(-5),
        { .kind = 999, .value = 1 },
        lc_format_arg_char(' '),
        lc_format_arg_unsigned(6),
        lc_format_arg_char(' '),
        lc_format_arg_bool(true),
        lc_format_arg_char(' '),
        lc_format_arg_double(0.25),
        lc_format_arg_char(' '),
        lc_format_arg_pointer((void *)(uintptr_t)0xff),
        { .kind = LC_FORMAT_ARG_END, .value = 0 },
        lc_format_arg_text("after the end"),
    };
    char buf[64];
    lc_result r = lc_format_args(buf, sizeof buf, args);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_STR_EQ(buf, (size_t)r.value, "n=-5 6 true 0.250000 0xff", 25);
}

/* Read what a write end gave, after closing it: up to size bytes. */
static size_t read_back(int32_t fds[2], char *buf, size_t size) {
    lc_kernel_close_file(fds[1]);
    lc_sysret n = lc_kernel_read_all(fds[0], buf, size);
    lc_kernel_close_file(fds[0]);
    return n < 0 ? 0 : (size_t)n;
}

/* LC_PRINT_LINE writes the text and a newline, in one write. */
static void test_print_line_macro(void) {
    int32_t fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(fds, O_CLOEXEC), 0);
    int32_t pid = 1234;
    lc_result r = LC_PRINT_LINE(fds[1], "pid ", pid, " exited with ", 0, ": ", true);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, (int64_t)29);
    char got[64];
    size_t n = read_back(fds, got, sizeof got);
    TEST_ASSERT_STR_EQ(got, n, "pid 1234 exited with 0: true\n", 29);
}

/* A text of LC_PRINT_LINE_MAX - 1 bytes is written whole, with its newline;
 * one byte more and the line is cut and marked: LC_PRINT_LINE_MAX - 4
 * bytes of it, "..." and the newline. */
static void test_print_line_cut(void) {
    static char text[LC_PRINT_LINE_MAX + 1];
    static char got[2 * LC_PRINT_LINE_MAX];
    lc_bytes_fill(text, 'a', LC_PRINT_LINE_MAX - 1);
    text[LC_PRINT_LINE_MAX - 1] = '\0';

    int32_t fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(fds, O_CLOEXEC), 0);
    lc_result r = LC_PRINT_LINE(fds[1], text);
    TEST_ASSERT_EQ(r.error, LC_OK);
    TEST_ASSERT_EQ(r.value, (int64_t)LC_PRINT_LINE_MAX);
    size_t n = read_back(fds, got, sizeof got);
    TEST_ASSERT_EQ(n, (size_t)LC_PRINT_LINE_MAX);
    TEST_ASSERT_STR_EQ(got, LC_PRINT_LINE_MAX - 1, text, LC_PRINT_LINE_MAX - 1);
    TEST_ASSERT_EQ(got[LC_PRINT_LINE_MAX - 1], '\n');

    text[LC_PRINT_LINE_MAX - 1] = 'b';
    text[LC_PRINT_LINE_MAX] = '\0';
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(fds, O_CLOEXEC), 0);
    r = LC_PRINT_LINE(fds[1], text, " and more");
    TEST_ASSERT_EQ(r.error, LC_ERR_NAMETOOLONG);
    TEST_ASSERT_EQ(r.value, (int64_t)LC_PRINT_LINE_MAX);
    n = read_back(fds, got, sizeof got);
    TEST_ASSERT_EQ(n, (size_t)LC_PRINT_LINE_MAX);
    TEST_ASSERT_STR_EQ(got, LC_PRINT_LINE_MAX - 4, text, LC_PRINT_LINE_MAX - 4);
    TEST_ASSERT_STR_EQ(got + LC_PRINT_LINE_MAX - 4, 4, "...\n", 4);
}

/* A write that fails gives its errno, and .value 0. */
static void test_print_line_error(void) {
    lc_result r = LC_PRINT_LINE(-1, "nowhere");
    TEST_ASSERT_EQ(r.error, LC_ERR_BADF);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* lifecycle */
    TEST_RUN(test_format_lifecycle);

    /* add_string / add_text */
    TEST_RUN(test_format_add_string);
    TEST_RUN(test_format_add_text);
    TEST_RUN(test_format_add_multiple_strings);

    /* add_char */
    TEST_RUN(test_format_add_char);

    /* add_signed */
    TEST_RUN(test_format_signed_positive);
    TEST_RUN(test_format_signed_negative);
    TEST_RUN(test_format_signed_zero);
    TEST_RUN(test_format_signed_int64_min);

    /* add_unsigned */
    TEST_RUN(test_format_unsigned_zero);
    TEST_RUN(test_format_unsigned_max);
    TEST_RUN(test_format_unsigned_small);

    /* add_hex */
    TEST_RUN(test_format_hex_zero);
    TEST_RUN(test_format_hex_value);
    TEST_RUN(test_format_hex_255);

    /* add_bool */
    TEST_RUN(test_format_bool_true);
    TEST_RUN(test_format_bool_false);

    /* add_binary */
    TEST_RUN(test_format_binary_zero);
    TEST_RUN(test_format_binary_value);
    TEST_RUN(test_format_binary_255);

    /* overflow */
    TEST_RUN(test_format_overflow_small_buffer);
    TEST_RUN(test_format_overflow_exact_fit);
    TEST_RUN(test_format_overflow_one_byte_buffer);

    /* newline / repeat */
    TEST_RUN(test_format_newline);
    TEST_RUN(test_format_repeat);

    /* add_double */
    TEST_RUN(test_format_double_zero);
    TEST_RUN(test_format_double_positive);
    TEST_RUN(test_format_double_negative);
    TEST_RUN(test_format_double_nan);
    TEST_RUN(test_format_double_inf);
    TEST_RUN(test_format_double_neg_inf);
    TEST_RUN(test_format_double_precision);
    TEST_RUN(test_format_double_neg_zero);
    TEST_RUN(test_format_zero_capacity);
    TEST_RUN(test_format_length);
    TEST_RUN(test_format_large_double);
    TEST_RUN(test_format_double_rounding);

    /* LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE */
    TEST_RUN(test_format_macro_text);
    TEST_RUN(test_format_macro_bool);
    TEST_RUN(test_format_macro_char);
    TEST_RUN(test_format_macro_signed);
    TEST_RUN(test_format_macro_unsigned);
    TEST_RUN(test_format_macro_enum);
    TEST_RUN(test_format_macro_double);
    TEST_RUN(test_format_macro_pointer);
    TEST_RUN(test_format_macro_many);
    TEST_RUN(test_format_macro_once);
    TEST_RUN(test_format_macro_cut_by_one);
    TEST_RUN(test_format_macro_size_zero);
    TEST_RUN(test_format_macro_add);
    TEST_RUN(test_format_args_by_hand);
    TEST_RUN(test_print_line_macro);
    TEST_RUN(test_print_line_cut);
    TEST_RUN(test_print_line_error);

    return test_main();
}
