/*
 * test_parse.c: the numbers of <lightc/parse.h>, and lc_string_has_control
 * of <lightc/string.h>, the check of text that goes with them.
 *
 * Every call is made on a copy of its text at the end of a readable area
 * that a page with no access follows, so that the text's last byte is the
 * last byte that can be read, with no NUL after it: a function that read
 * one byte past its length, as one that looked for a NUL would, dies of
 * SIGSEGV, and its test fails. test_the_guard_page_cannot_be_read shows
 * that it would.
 *
 * Beside the cases written out, models check the functions on many texts:
 * every text of up to five bytes of a small alphabet, and numbers
 * generated about each limit. The models read the grammar of parse.h
 * another way than src/parse.c does, and work out values by comparing
 * decimal text, for the integers, in 128 bits, for the durations, and for
 * lc_parse_f64 and lc_parse_f32 by a binary search over the bits of the
 * format, comparing the text's value with each halfway point exactly in
 * big integers; they also get the halfway points themselves, written out.
 * The hard cases of tests/data/parse_float_cases.h are checked in every
 * rounding mode, and the powers of five that src/parse.c multiplies by
 * against 5^q.
 *
 * test_index runs each function under a seccomp filter that allows no
 * system call, with the program's data read-only and no thread pointer:
 * that they make none and touch no state is checked there.
 */

#include "test.h"
#include <lightc/math.h>
#include <lightc/parse.h>

#define PR_SET_DUMPABLE 4       /* <linux/prctl.h> */
#define RLIMIT_CORE     4       /* <asm-generic/resource.h>, both arches */

/* --- The guarded area --- */

#define READABLE_PAGES 2

static char  *guard;            /* the first byte of the page with no access */
static size_t room;             /* the bytes that can be read before it */

/* Maps the area: READABLE_PAGES pages, then one with no access. */
static bool map_guarded_area(void) {
    size_t page = lc_runtime_page_size();
    void *area = lc_kernel_map_memory(NULL, (READABLE_PAGES + 1) * page, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (area == MAP_FAILED) return false;
    guard = (char *)area + READABLE_PAGES * page;
    room = READABLE_PAGES * page;
    return lc_kernel_protect_memory(guard, page, PROT_NONE) == 0;
}

/* A copy of the `length` bytes at text that ends where the guard page
 * starts; NULL for NULL. */
static const char *at_guard(const char *text, size_t length) {
    if (text == NULL) return NULL;
    if (length > room) {
        _test_print_text("  a text longer than the guarded area\n");
        lc_kernel_exit(3);
    }
    char *copy = guard - length;
    lc_bytes_copy(copy, text, length);
    return copy;
}

/* --- Reporting --- */

/* The text in quotes, with each byte outside ' ' to '~', and each quote
 * and backslash, as \xNN. */
static void show(const char *text, size_t length) {
    if (text == NULL) {
        _test_print_text("NULL");
        return;
    }
    _test_print_text("\"");
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') {
            lc_print_char(TEST_FD, (char)c);
        } else {
            _test_print_text("\\x");
            lc_print_byte_hex(TEST_FD, c);
        }
    }
    _test_print_text("\"");
}

static void show_result(int32_t error, int64_t value) {
    if (error) {
        _test_print_text(lc_error_name(error));
    } else {
        _test_print_text("OK ");
        lc_print_signed(TEST_FD, value);
    }
}

/* The mismatches the models have found, of which only the first few are
 * printed. */
static size_t model_mismatches;
#define MISMATCHES_PRINTED 10

/* Is r what was expected? Prints the call when it is not. */
static bool same_result(const char *function, const char *text, size_t length, lc_result r,
                        int32_t error, int64_t value) {
    bool good = r.error == error && r.value == (error ? 0 : value);
    if (!good && model_mismatches < MISMATCHES_PRINTED) {
        _test_print_text("  ");
        _test_print_text(function);
        _test_print_text("(");
        show(text, length);
        _test_print_text("): expected ");
        show_result(error, value);
        _test_print_text(", got ");
        show_result(r.error, r.value);
        _test_print_text("\n");
    }
    return good;
}

/* --- Calls, each on its text at the guard --- */

static bool int64_gives(const char *text, size_t length, int64_t min, int64_t max,
                        int32_t error, int64_t value) {
    lc_result r = lc_parse_int64(at_guard(text, length), length, min, max);
    return same_result("lc_parse_int64", text, length, r, error, value);
}

static bool uint64_gives(const char *text, size_t length, uint64_t min, uint64_t max,
                         int32_t error, uint64_t value) {
    lc_result r = lc_parse_uint64(at_guard(text, length), length, min, max);
    return same_result("lc_parse_uint64", text, length, r, error, (int64_t)value);
}

static bool duration_gives(const char *text, size_t length, int64_t min, int64_t max,
                           int32_t error, int64_t value) {
    lc_result r = lc_parse_duration_ms(at_guard(text, length), length, min, max);
    return same_result("lc_parse_duration_ms", text, length, r, error, value);
}

static bool has_control(const char *text, size_t length) {
    return lc_string_has_control(at_guard(text, length), length);
}

/* A string literal and its length, without the NUL the literal adds. */
#define T(s) s, sizeof(s) - 1

#define INT64_OK(s, v)           TEST_ASSERT(int64_gives(T(s), INT64_MIN, INT64_MAX, 0, (v)))
#define INT64_FAILS(s, e)        TEST_ASSERT(int64_gives(T(s), INT64_MIN, INT64_MAX, (e), 0))
#define INT64_IN(s, lo, hi, v)   TEST_ASSERT(int64_gives(T(s), (lo), (hi), 0, (v)))
#define INT64_OUT(s, lo, hi)     TEST_ASSERT(int64_gives(T(s), (lo), (hi), LC_ERR_RANGE, 0))
#define UINT64_OK(s, v)          TEST_ASSERT(uint64_gives(T(s), 0, UINT64_MAX, 0, (v)))
#define UINT64_FAILS(s, e)       TEST_ASSERT(uint64_gives(T(s), 0, UINT64_MAX, (e), 0))
#define UINT64_IN(s, lo, hi, v)  TEST_ASSERT(uint64_gives(T(s), (lo), (hi), 0, (v)))
#define UINT64_OUT(s, lo, hi)    TEST_ASSERT(uint64_gives(T(s), (lo), (hi), LC_ERR_RANGE, 0))
#define DURATION_OK(s, v)        TEST_ASSERT(duration_gives(T(s), INT64_MIN, INT64_MAX, 0, (v)))
#define DURATION_FAILS(s, e)     TEST_ASSERT(duration_gives(T(s), INT64_MIN, INT64_MAX, (e), 0))

/* A text of `count` digits, the first `first` and the rest '0', with a
 * '-' in front when `minus`, and `tail` after them: for numbers longer
 * than any limit. */
static size_t long_number(char *out, bool minus, char first, size_t count, const char *tail) {
    size_t n = 0;
    if (minus) out[n++] = '-';
    out[n++] = first;
    for (size_t i = 1; i < count; i++) out[n++] = '0';
    for (size_t i = 0; tail[i]; i++) out[n++] = tail[i];
    return n;
}

/* ===== lc_parse_int64 ===== */

static void test_int64_reads_decimal(void) {
    INT64_OK("0", 0);
    INT64_OK("1", 1);
    INT64_OK("-1", -1);
    INT64_OK("7", 7);
    INT64_OK("42", 42);
    INT64_OK("-42", -42);
    INT64_OK("10", 10);
    INT64_OK("1000000", 1000000);
    INT64_OK("-1000000", -1000000);
    INT64_OK("123456789012345678", 123456789012345678);
    INT64_OK("4294967296", 4294967296);
}

static void test_int64_min_and_max_and_one_past_each(void) {
    INT64_OK("-9223372036854775808", INT64_MIN);
    INT64_OK("9223372036854775807", INT64_MAX);
    INT64_OK("-9223372036854775807", INT64_MIN + 1);
    INT64_OK("9223372036854775806", INT64_MAX - 1);
    INT64_FAILS("-9223372036854775809", LC_ERR_RANGE);
    INT64_FAILS("9223372036854775808", LC_ERR_RANGE);
    /* Past them as a uint64_t holds it, and past what one holds. */
    INT64_FAILS("18446744073709551615", LC_ERR_RANGE);
    INT64_FAILS("18446744073709551616", LC_ERR_RANGE);
    INT64_FAILS("-18446744073709551616", LC_ERR_RANGE);
    INT64_FAILS("99999999999999999999999999999999999999999", LC_ERR_RANGE);
    INT64_FAILS("-99999999999999999999999999999999999999999", LC_ERR_RANGE);
    /* However long: a number of 4000 digits, then one of them with a
     * byte after it, which is no number at all. */
    char text[4096];
    size_t n = long_number(text, false, '1', 4000, "");
    TEST_ASSERT(int64_gives(text, n, INT64_MIN, INT64_MAX, LC_ERR_RANGE, 0));
    n = long_number(text, true, '9', 4000, "");
    TEST_ASSERT(int64_gives(text, n, INT64_MIN, INT64_MAX, LC_ERR_RANGE, 0));
    n = long_number(text, false, '1', 4000, "x");
    TEST_ASSERT(int64_gives(text, n, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
}

static void test_int64_refuses_leading_zeros(void) {
    INT64_FAILS("00", LC_ERR_INVAL);
    INT64_FAILS("01", LC_ERR_INVAL);
    INT64_FAILS("007", LC_ERR_INVAL);
    INT64_FAILS("000", LC_ERR_INVAL);
    INT64_FAILS("0123456789", LC_ERR_INVAL);
    INT64_FAILS("-01", LC_ERR_INVAL);
    INT64_FAILS("-00", LC_ERR_INVAL);
    INT64_FAILS("-007", LC_ERR_INVAL);
    /* A zero in front is the form, so it is LC_ERR_INVAL however large. */
    INT64_FAILS("09223372036854775807", LC_ERR_INVAL);
    INT64_FAILS("099999999999999999999999", LC_ERR_INVAL);
    INT64_OK("0", 0);
    INT64_OK("100", 100);
    INT64_OK("-100", -100);
}

static void test_int64_refuses_empty_text(void) {
    INT64_FAILS("", LC_ERR_INVAL);
    TEST_ASSERT(int64_gives(NULL, 0, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(NULL, 5, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(NULL, 0, 0, 0, LC_ERR_INVAL, 0));
}

static void test_int64_refuses_plus(void) {
    INT64_FAILS("+1", LC_ERR_INVAL);
    INT64_FAILS("+0", LC_ERR_INVAL);
    INT64_FAILS("+", LC_ERR_INVAL);
    INT64_FAILS("+-1", LC_ERR_INVAL);
    INT64_FAILS("-+1", LC_ERR_INVAL);
    INT64_FAILS("+9223372036854775807", LC_ERR_INVAL);
}

/* Zero has no sign: only "0" writes it, whatever the range. */
static void test_int64_refuses_minus_zero(void) {
    INT64_FAILS("-0", LC_ERR_INVAL);
    TEST_ASSERT(int64_gives(T("-0"), 0, 0, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(T("-0"), -5, 5, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(T("-0"), 1, 5, LC_ERR_INVAL, 0));
    INT64_FAILS("-", LC_ERR_INVAL);
    INT64_FAILS("--1", LC_ERR_INVAL);
    INT64_FAILS("1-", LC_ERR_INVAL);
    INT64_FAILS("1-1", LC_ERR_INVAL);
}

static void test_int64_refuses_any_other_text(void) {
    INT64_FAILS(" 1", LC_ERR_INVAL);
    INT64_FAILS("1 ", LC_ERR_INVAL);
    INT64_FAILS("- 1", LC_ERR_INVAL);
    INT64_FAILS("\t1", LC_ERR_INVAL);
    INT64_FAILS("1\n", LC_ERR_INVAL);
    INT64_FAILS("1\0", LC_ERR_INVAL);
    INT64_FAILS("\0" "1", LC_ERR_INVAL);
    INT64_FAILS("1x", LC_ERR_INVAL);
    INT64_FAILS("x1", LC_ERR_INVAL);
    INT64_FAILS("1.0", LC_ERR_INVAL);
    INT64_FAILS("1.", LC_ERR_INVAL);
    INT64_FAILS("1e3", LC_ERR_INVAL);
    INT64_FAILS("0x10", LC_ERR_INVAL);
    INT64_FAILS("0b1", LC_ERR_INVAL);
    INT64_FAILS("1_000", LC_ERR_INVAL);
    INT64_FAILS("1,000", LC_ERR_INVAL);
    INT64_FAILS("1'000", LC_ERR_INVAL);
    INT64_FAILS("\xd9\xa1", LC_ERR_INVAL);         /* U+0661, an Arabic-Indic one */
    INT64_FAILS("\xef\xbc\x91", LC_ERR_INVAL);     /* U+FF11, a fullwidth one */
    INT64_FAILS("\xe2\x88\x92" "1", LC_ERR_INVAL); /* U+2212, a minus sign */
    INT64_FAILS("/", LC_ERR_INVAL);                /* '0' - 1 */
    INT64_FAILS(":", LC_ERR_INVAL);                /* '9' + 1 */
    /* The form before the value: no LC_ERR_RANGE for what is no number. */
    INT64_FAILS("99999999999999999999x", LC_ERR_INVAL);
    INT64_FAILS("-99999999999999999999 ", LC_ERR_INVAL);
}

static void test_int64_range(void) {
    INT64_IN("5", 1, 10, 5);
    INT64_IN("1", 1, 10, 1);
    INT64_IN("10", 1, 10, 10);
    INT64_OUT("0", 1, 10);
    INT64_OUT("11", 1, 10);
    INT64_OUT("-1", 1, 10);
    INT64_IN("-1000", -1000, 1000, -1000);
    INT64_OUT("-1001", -1000, 1000);
    INT64_OUT("1001", -1000, 1000);
    INT64_OUT("99999999999999999999", -1000, 1000);
    INT64_IN("-3", -5, -1, -3);
    INT64_OUT("0", -5, -1);
}

static void test_int64_range_of_one_value(void) {
    INT64_IN("7", 7, 7, 7);
    INT64_OUT("6", 7, 7);
    INT64_OUT("8", 7, 7);
    INT64_IN("0", 0, 0, 0);
    INT64_OUT("1", 0, 0);
    INT64_OUT("-1", 0, 0);
    INT64_IN("-9223372036854775808", INT64_MIN, INT64_MIN, INT64_MIN);
    INT64_OUT("-9223372036854775807", INT64_MIN, INT64_MIN);
    INT64_IN("9223372036854775807", INT64_MAX, INT64_MAX, INT64_MAX);
    INT64_OUT("9223372036854775806", INT64_MAX, INT64_MAX);
    INT64_OUT("9223372036854775808", INT64_MAX, INT64_MAX);
}

/* Bounds the wrong way round are the caller's mistake, whatever the text. */
static void test_int64_refuses_min_above_max(void) {
    TEST_ASSERT(int64_gives(T("5"), 10, 1, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(T("5"), INT64_MAX, INT64_MIN, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(T("x"), 1, 0, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives(T("99999999999999999999"), 1, 0, LC_ERR_INVAL, 0));
}

/* ===== lc_parse_uint64 ===== */

static void test_uint64_reads_decimal(void) {
    UINT64_OK("0", 0);
    UINT64_OK("1", 1);
    UINT64_OK("42", 42);
    UINT64_OK("4294967295", 4294967295u);
    UINT64_OK("9223372036854775807", (uint64_t)INT64_MAX);
    UINT64_OK("9223372036854775808", (uint64_t)INT64_MAX + 1);
}

static void test_uint64_max_and_one_past(void) {
    UINT64_OK("18446744073709551615", UINT64_MAX);
    UINT64_OK("18446744073709551614", UINT64_MAX - 1);
    UINT64_FAILS("18446744073709551616", LC_ERR_RANGE);
    UINT64_FAILS("18446744073709551620", LC_ERR_RANGE);
    UINT64_FAILS("99999999999999999999", LC_ERR_RANGE);
    UINT64_FAILS("100000000000000000000", LC_ERR_RANGE);
    char text[4096];
    size_t n = long_number(text, false, '1', 4000, "");
    TEST_ASSERT(uint64_gives(text, n, 0, UINT64_MAX, LC_ERR_RANGE, 0));
    n = long_number(text, false, '1', 4000, " ");
    TEST_ASSERT(uint64_gives(text, n, 0, UINT64_MAX, LC_ERR_INVAL, 0));
    /* The value's 64 bits: UINT64_MAX is -1 as an int64_t. */
    static const char most[] = "18446744073709551615";
    lc_result r = lc_parse_uint64(at_guard(T(most)), sizeof most - 1, 0, UINT64_MAX);
    TEST_ASSERT_EQ(r.error, 0);
    TEST_ASSERT_EQ((uint64_t)r.value, UINT64_MAX);
}

static void test_uint64_refuses_any_sign(void) {
    UINT64_FAILS("-1", LC_ERR_INVAL);
    UINT64_FAILS("-0", LC_ERR_INVAL);
    UINT64_FAILS("+1", LC_ERR_INVAL);
    UINT64_FAILS("+0", LC_ERR_INVAL);
    UINT64_FAILS("-", LC_ERR_INVAL);
    UINT64_FAILS("+", LC_ERR_INVAL);
    UINT64_FAILS("-18446744073709551616", LC_ERR_INVAL);
    TEST_ASSERT(uint64_gives(T("-0"), 0, 0, LC_ERR_INVAL, 0));
}

static void test_uint64_refuses_leading_zeros_and_empty_text(void) {
    UINT64_FAILS("00", LC_ERR_INVAL);
    UINT64_FAILS("01", LC_ERR_INVAL);
    UINT64_FAILS("0018446744073709551615", LC_ERR_INVAL);
    UINT64_FAILS("", LC_ERR_INVAL);
    TEST_ASSERT(uint64_gives(NULL, 0, 0, UINT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(uint64_gives(NULL, 3, 0, UINT64_MAX, LC_ERR_INVAL, 0));
    UINT64_FAILS(" 1", LC_ERR_INVAL);
    UINT64_FAILS("1 ", LC_ERR_INVAL);
    UINT64_FAILS("1\n", LC_ERR_INVAL);
    UINT64_FAILS("1\0", LC_ERR_INVAL);
    UINT64_FAILS("0x1", LC_ERR_INVAL);
}

static void test_uint64_range(void) {
    UINT64_IN("4294967295", 0, 4294967295u, 4294967295u);
    UINT64_OUT("4294967296", 0, 4294967295u);
    UINT64_OUT("0", 1, 65535);
    UINT64_IN("65535", 1, 65535, 65535);
    UINT64_OUT("65536", 1, 65535);
    UINT64_IN("9", 9, 9, 9);
    UINT64_OUT("8", 9, 9);
    UINT64_OUT("10", 9, 9);
    UINT64_IN("18446744073709551615", UINT64_MAX, UINT64_MAX, UINT64_MAX);
    UINT64_OUT("18446744073709551614", UINT64_MAX, UINT64_MAX);
    UINT64_IN("0", 0, 0, 0);
    UINT64_OUT("1", 0, 0);
    TEST_ASSERT(uint64_gives(T("5"), 10, 1, LC_ERR_INVAL, 0));
    TEST_ASSERT(uint64_gives(T("5"), UINT64_MAX, 0, LC_ERR_INVAL, 0));
}

/* ===== The integer model ===== */

/*
 * What lc_parse_int64 (or, with is_signed false, lc_parse_uint64) gives
 * for text, by parse.h's rules: the form first, then the magnitude, found
 * by comparing the digits as text with the limit's, then the range.
 */
static int32_t model_integer(const char *text, size_t length, bool is_signed,
                             int64_t smin, int64_t smax, uint64_t umin, uint64_t umax, uint64_t *bits) {
    *bits = 0;
    if (is_signed ? smin > smax : umin > umax) return LC_ERR_INVAL;
    if (text == NULL) return LC_ERR_INVAL;
    bool minus = is_signed && length > 0 && text[0] == '-';
    const char *digits = text + (minus ? 1 : 0);
    size_t count = length - (minus ? 1 : 0);
    if (count == 0) return LC_ERR_INVAL;
    for (size_t i = 0; i < count; i++)
        if (digits[i] < '0' || digits[i] > '9') return LC_ERR_INVAL;
    if (digits[0] == '0' && (count > 1 || minus)) return LC_ERR_INVAL;

    const char *limit = !is_signed ? "18446744073709551615"
                        : minus    ? "9223372036854775808"
                                   : "9223372036854775807";
    size_t limit_length = lc_string_length(limit);
    if (count > limit_length ||
        (count == limit_length && lc_bytes_compare(digits, limit, count) > 0))
        return LC_ERR_RANGE;
    uint64_t magnitude = 0;
    for (size_t i = 0; i < count; i++) magnitude = magnitude * 10 + (uint64_t)(digits[i] - '0');

    if (is_signed) {
        int64_t v = minus ? (int64_t)(0 - magnitude) : (int64_t)magnitude;
        if (v < smin || v > smax) return LC_ERR_RANGE;
        *bits = (uint64_t)v;
    } else {
        if (magnitude < umin || magnitude > umax) return LC_ERR_RANGE;
        *bits = magnitude;
    }
    return 0;
}

/* Both functions on text, with the given ranges, against the model. */
static void integer_against_model(const char *text, size_t length, int64_t smin, int64_t smax,
                                  uint64_t umin, uint64_t umax) {
    uint64_t bits;
    int32_t error = model_integer(text, length, true, smin, smax, 0, 0, &bits);
    if (!int64_gives(text, length, smin, smax, error, (int64_t)bits)) model_mismatches++;
    error = model_integer(text, length, false, 0, 0, umin, umax, &bits);
    if (!uint64_gives(text, length, umin, umax, error, bits)) model_mismatches++;
}

/* Calls f on each text of 0 to 5 bytes of `alphabet`: about a hundred
 * thousand for an alphabet of ten. */
static void each_short_text(const char *alphabet, size_t letters, void (*f)(const char *, size_t)) {
    char text[5];
    for (size_t length = 0; length <= sizeof text; length++) {
        size_t total = 1;
        for (size_t i = 0; i < length; i++) total *= letters;
        for (size_t k = 0; k < total; k++) {
            size_t rest = k;
            for (size_t i = 0; i < length; i++) {
                text[i] = alphabet[rest % letters];
                rest /= letters;
            }
            f(text, length);
        }
    }
}

static void integer_short_text(const char *text, size_t length) {
    integer_against_model(text, length, INT64_MIN, INT64_MAX, 0, UINT64_MAX);
    integer_against_model(text, length, -5, 5, 1, 100);
    integer_against_model(text, length, 10, 999, 0, 0);
}

static void test_integers_agree_with_the_model_on_short_texts(void) {
    static const char alphabet[] = { '0', '1', '5', '9', '-', '+', ' ', 'a', '.', '\0' };
    model_mismatches = 0;
    each_short_text(alphabet, sizeof alphabet, integer_short_text);
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* A small generator, for numbers about the limits. */
static uint64_t random_state = 0x9e3779b97f4a7c15u;

static uint64_t random_next(void) {
    random_state ^= random_state >> 12;
    random_state ^= random_state << 25;
    random_state ^= random_state >> 27;
    return random_state * 0x2545f4914f6cdd1du;
}

/* The decimal digits of value, with a '-' in front when minus. */
static size_t decimal(char *out, bool minus, uint64_t value) {
    char digits[20];
    size_t n = 0, k = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    if (minus) out[k++] = '-';
    while (n) out[k++] = digits[--n];
    return k;
}

static void test_integers_agree_with_the_model_about_the_limits(void) {
    model_mismatches = 0;
    char text[64];
    /* Every number within 1000 of each limit, of INT64_MIN's and
     * INT64_MAX's magnitude and UINT64_MAX, with each sign. */
    static const uint64_t limits[] = { (uint64_t)INT64_MAX, (uint64_t)INT64_MAX + 1, UINT64_MAX };
    for (size_t l = 0; l < sizeof limits / sizeof limits[0]; l++) {
        for (uint64_t d = 0; d <= 2000; d++) {
            uint64_t v = limits[l] - 1000 + d;
            if (l == 2 && d > 1000) break;      /* past UINT64_MAX it wraps */
            for (int minus = 0; minus <= 1; minus++) {
                size_t n = decimal(text, minus, v);
                integer_against_model(text, n, INT64_MIN, INT64_MAX, 0, UINT64_MAX);
                integer_against_model(text, n, INT64_MIN + 1, INT64_MAX - 1, 1, UINT64_MAX - 1);
            }
        }
    }
    /* One more digit than each limit has, and the limits' digits with one
     * changed: past them, or not, by text alone. */
    static const char *const near[] = { "9223372036854775807", "9223372036854775808", "18446744073709551615" };
    for (size_t l = 0; l < 3; l++) {
        size_t n = lc_string_length(near[l]);
        for (size_t at = 0; at < n; at++) {
            for (char c = '0'; c <= '9'; c++) {
                for (int minus = 0; minus <= 1; minus++) {
                    size_t k = 0;
                    if (minus) text[k++] = '-';
                    lc_bytes_copy(text + k, near[l], n);
                    text[k + at] = c;
                    integer_against_model(text, k + n, INT64_MIN, INT64_MAX, 0, UINT64_MAX);
                    text[k + n] = c;
                    integer_against_model(text, k + n + 1, INT64_MIN, INT64_MAX, 0, UINT64_MAX);
                }
            }
        }
    }
    /* Random values of every size, each in a range of itself alone, and
     * in ranges that end just before it or start just after it. */
    for (int i = 0; i < 20000; i++) {
        uint64_t v = random_next() >> (random_next() % 64);
        bool minus = random_next() & 1;
        size_t n = decimal(text, minus, v);
        int64_t s = minus ? (int64_t)(0 - v) : (int64_t)v;
        integer_against_model(text, n, s, s, v, v);
        if (s > INT64_MIN) integer_against_model(text, n, INT64_MIN, s - 1, 0, v ? v - 1 : 0);
        if (s < INT64_MAX) integer_against_model(text, n, s + 1, INT64_MAX, v + 1, UINT64_MAX);
    }
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* ===== lc_parse_duration_ms ===== */

static void test_duration_units(void) {
    DURATION_OK("500ms", 500);
    DURATION_OK("2s", 2000);
    DURATION_OK("1m", 60000);
    DURATION_OK("1h", 3600000);
    DURATION_OK("1d", 86400000);
    DURATION_OK("0ms", 0);
    DURATION_OK("0s", 0);
    DURATION_OK("0m", 0);
    DURATION_OK("0h", 0);
    DURATION_OK("0d", 0);
    DURATION_OK("1ms", 1);
    DURATION_OK("90m", 5400000);
    DURATION_OK("365d", 31536000000);
}

/* A number with no unit is seconds. */
static void test_duration_bare_number_is_seconds(void) {
    DURATION_OK("90", 90000);
    DURATION_OK("1", 1000);
    DURATION_OK("0", 0);
    DURATION_OK("1.5", 1500);
    DURATION_OK("0.001", 1);
}

/* One to three digits after a point, as thousandths of the unit, in any
 * unit but ms. */
static void test_duration_fractions(void) {
    DURATION_OK("1.5s", 1500);
    DURATION_OK("1.5m", 90000);
    DURATION_OK("1.5h", 5400000);
    DURATION_OK("1.5d", 129600000);
    DURATION_OK("0.25s", 250);
    DURATION_OK("0.001s", 1);
    DURATION_OK("1.001s", 1001);
    DURATION_OK("1.050s", 1050);
    DURATION_OK("1.000s", 1000);
    DURATION_OK("0.0s", 0);
    DURATION_OK("0.001m", 60);
    DURATION_OK("0.001h", 3600);
    DURATION_OK("0.001d", 86400);
    DURATION_OK("2.999m", 179940);
    DURATION_FAILS("1.5ms", LC_ERR_INVAL);
    DURATION_FAILS("0.5ms", LC_ERR_INVAL);
    DURATION_FAILS("1.0ms", LC_ERR_INVAL);
    DURATION_FAILS("1.0001s", LC_ERR_INVAL);
    DURATION_FAILS("1.0000", LC_ERR_INVAL);
    DURATION_FAILS("1.", LC_ERR_INVAL);
    DURATION_FAILS("1.s", LC_ERR_INVAL);
    DURATION_FAILS(".5s", LC_ERR_INVAL);
    DURATION_FAILS(".5", LC_ERR_INVAL);
    DURATION_FAILS("1..5s", LC_ERR_INVAL);
    DURATION_FAILS("1.5.5s", LC_ERR_INVAL);
    DURATION_FAILS("1,5s", LC_ERR_INVAL);
    DURATION_FAILS("00.5s", LC_ERR_INVAL);
}

/* A duration has no sign: none is negative. */
static void test_duration_refuses_a_sign(void) {
    DURATION_FAILS("-1s", LC_ERR_INVAL);
    DURATION_FAILS("-1", LC_ERR_INVAL);
    DURATION_FAILS("-0s", LC_ERR_INVAL);
    DURATION_FAILS("-0", LC_ERR_INVAL);
    DURATION_FAILS("+1s", LC_ERR_INVAL);
    DURATION_FAILS("-1.5m", LC_ERR_INVAL);
    TEST_ASSERT(duration_gives(T("-1s"), -100000, 100000, LC_ERR_INVAL, 0));
}

static void test_duration_refuses_any_other_text(void) {
    DURATION_FAILS("", LC_ERR_INVAL);
    TEST_ASSERT(duration_gives(NULL, 0, 0, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(duration_gives(NULL, 2, 0, INT64_MAX, LC_ERR_INVAL, 0));
    DURATION_FAILS("s", LC_ERR_INVAL);
    DURATION_FAILS("ms", LC_ERR_INVAL);
    DURATION_FAILS("1 s", LC_ERR_INVAL);
    DURATION_FAILS(" 1s", LC_ERR_INVAL);
    DURATION_FAILS("1s ", LC_ERR_INVAL);
    DURATION_FAILS("1s\n", LC_ERR_INVAL);
    DURATION_FAILS("1\0s", LC_ERR_INVAL);
    DURATION_FAILS("1s\0", LC_ERR_INVAL);
    DURATION_FAILS("1sec", LC_ERR_INVAL);
    DURATION_FAILS("1min", LC_ERR_INVAL);
    DURATION_FAILS("1us", LC_ERR_INVAL);
    DURATION_FAILS("1ns", LC_ERR_INVAL);
    DURATION_FAILS("1w", LC_ERR_INVAL);
    DURATION_FAILS("1y", LC_ERR_INVAL);
    DURATION_FAILS("1S", LC_ERR_INVAL);
    DURATION_FAILS("1M", LC_ERR_INVAL);
    DURATION_FAILS("1H", LC_ERR_INVAL);
    DURATION_FAILS("1MS", LC_ERR_INVAL);
    DURATION_FAILS("1sm", LC_ERR_INVAL);
    DURATION_FAILS("1mss", LC_ERR_INVAL);
    DURATION_FAILS("1ss", LC_ERR_INVAL);
    DURATION_FAILS("m1", LC_ERR_INVAL);
    DURATION_FAILS("1m30s", LC_ERR_INVAL);
    DURATION_FAILS("1h1m", LC_ERR_INVAL);
    DURATION_FAILS("1s1", LC_ERR_INVAL);
    DURATION_FAILS("05s", LC_ERR_INVAL);
    DURATION_FAILS("00s", LC_ERR_INVAL);
    DURATION_FAILS("00", LC_ERR_INVAL);
    DURATION_FAILS("1e3ms", LC_ERR_INVAL);
    DURATION_FAILS("0x10s", LC_ERR_INVAL);
    /* The form before the value. */
    DURATION_FAILS("99999999999999999999999x", LC_ERR_INVAL);
    DURATION_FAILS("99999999999999999999999.5ms", LC_ERR_INVAL);
    DURATION_FAILS("99999999999999999999999.5555s", LC_ERR_INVAL);
}

/* The most each unit takes, and one more: of a whole number, and of the
 * thousandths after it. */
static void test_duration_overflows_in_its_unit(void) {
    DURATION_OK("9223372036854775807ms", INT64_MAX);
    DURATION_FAILS("9223372036854775808ms", LC_ERR_RANGE);
    DURATION_OK("9223372036854775s", 9223372036854775000);
    DURATION_FAILS("9223372036854776s", LC_ERR_RANGE);
    DURATION_OK("9223372036854775.807s", INT64_MAX);
    DURATION_FAILS("9223372036854775.808s", LC_ERR_RANGE);
    DURATION_OK("9223372036854775", 9223372036854775000);
    DURATION_FAILS("9223372036854776", LC_ERR_RANGE);
    DURATION_OK("9223372036854775.807", INT64_MAX);
    DURATION_FAILS("9223372036854775.808", LC_ERR_RANGE);
    DURATION_OK("153722867280912m", 9223372036854720000);
    DURATION_FAILS("153722867280913m", LC_ERR_RANGE);
    DURATION_OK("153722867280912.930m", 9223372036854775800);
    DURATION_FAILS("153722867280912.931m", LC_ERR_RANGE);
    DURATION_OK("2562047788015h", 9223372036854000000);
    DURATION_FAILS("2562047788016h", LC_ERR_RANGE);
    DURATION_OK("2562047788015.215h", 9223372036854774000);
    DURATION_FAILS("2562047788015.216h", LC_ERR_RANGE);
    DURATION_OK("106751991167d", 9223372036828800000);
    DURATION_FAILS("106751991168d", LC_ERR_RANGE);
    DURATION_OK("106751991167.3d", 9223372036854720000);
    DURATION_FAILS("106751991167.301d", LC_ERR_RANGE);
    /* Past what a uint64_t holds before the unit, too, and with the
     * thousandths alone: these would wrap to 0, 44, 3584 and 61184 ms. */
    DURATION_FAILS("18446744073709551.616s", LC_ERR_RANGE);
    DURATION_FAILS("307445734561825.861m", LC_ERR_RANGE);
    DURATION_FAILS("5124095576030.432h", LC_ERR_RANGE);
    DURATION_FAILS("213503982334.602d", LC_ERR_RANGE);
    DURATION_FAILS("18446744073709551616ms", LC_ERR_RANGE);
    DURATION_FAILS("18446744073709551615ms", LC_ERR_RANGE);
    DURATION_FAILS("18446744073709551616", LC_ERR_RANGE);
    DURATION_FAILS("99999999999999999999999999d", LC_ERR_RANGE);
    DURATION_FAILS("99999999999999999999999999.999d", LC_ERR_RANGE);
}

static void test_duration_range(void) {
    /* A caller's range: above 0, and at most 365 days. */
    int64_t year = (int64_t)365 * 86400 * 1000;
    TEST_ASSERT(duration_gives(T("1ms"), 1, year, 0, 1));
    TEST_ASSERT(duration_gives(T("0"), 1, year, LC_ERR_RANGE, 0));
    TEST_ASSERT(duration_gives(T("0.000s"), 1, year, LC_ERR_RANGE, 0));
    TEST_ASSERT(duration_gives(T("365d"), 1, year, 0, year));
    TEST_ASSERT(duration_gives(T("8760h"), 1, year, 0, year));
    TEST_ASSERT(duration_gives(T("365.001d"), 1, year, LC_ERR_RANGE, 0));
    TEST_ASSERT(duration_gives(T("31536000001ms"), 1, year, LC_ERR_RANGE, 0));
    /* A range of one value. */
    TEST_ASSERT(duration_gives(T("1s"), 1000, 1000, 0, 1000));
    TEST_ASSERT(duration_gives(T("1000ms"), 1000, 1000, 0, 1000));
    TEST_ASSERT(duration_gives(T("999ms"), 1000, 1000, LC_ERR_RANGE, 0));
    TEST_ASSERT(duration_gives(T("1001ms"), 1000, 1000, LC_ERR_RANGE, 0));
    /* A min below 0 is no error: no duration is below it. */
    TEST_ASSERT(duration_gives(T("0"), -1, 0, 0, 0));
    TEST_ASSERT(duration_gives(T("1ms"), INT64_MIN, 0, LC_ERR_RANGE, 0));
    /* Bounds the wrong way round. */
    TEST_ASSERT(duration_gives(T("1s"), 2000, 1000, LC_ERR_INVAL, 0));
    TEST_ASSERT(duration_gives(T("x"), 0, -1, LC_ERR_INVAL, 0));
}

/* ===== The duration model ===== */

__extension__ typedef unsigned __int128 u128;

/*
 * What lc_parse_duration_ms gives for text, by parse.h's rules, read from
 * the end: the unit is the letters at the end, the number before them is
 * split at its point, and the value is worked out in 128 bits.
 */
static int32_t model_duration(const char *text, size_t length, int64_t min, int64_t max, int64_t *ms) {
    *ms = 0;
    if (min > max || text == NULL) return LC_ERR_INVAL;
    size_t number = length;
    while (number > 0 && text[number - 1] >= 'a' && text[number - 1] <= 'z') number--;
    const char *unit = text + number;
    size_t unit_length = length - number;
    uint64_t unit_ms;
    if (unit_length == 0 || (unit_length == 1 && unit[0] == 's')) unit_ms = 1000;
    else if (unit_length == 2 && unit[0] == 'm' && unit[1] == 's') unit_ms = 1;
    else if (unit_length == 1 && unit[0] == 'm') unit_ms = 60000;
    else if (unit_length == 1 && unit[0] == 'h') unit_ms = 3600000;
    else if (unit_length == 1 && unit[0] == 'd') unit_ms = 86400000;
    else return LC_ERR_INVAL;

    size_t points = 0, point = number;
    for (size_t i = 0; i < number; i++)
        if (text[i] == '.') {
            points++;
            point = i;
        }
    if (points > 1) return LC_ERR_INVAL;
    for (size_t i = 0; i < number; i++)
        if (i != point && (text[i] < '0' || text[i] > '9')) return LC_ERR_INVAL;
    size_t whole_digits = point, fraction_digits = points ? number - point - 1 : 0;
    if (whole_digits == 0 || (text[0] == '0' && whole_digits > 1)) return LC_ERR_INVAL;
    if (points && (fraction_digits < 1 || fraction_digits > 3 || unit_ms == 1)) return LC_ERR_INVAL;

    if (whole_digits > 30) return LC_ERR_RANGE;      /* 10^29 ms is past INT64_MAX */
    u128 whole = 0, thousandths = 0;
    for (size_t i = 0; i < whole_digits; i++) whole = whole * 10 + (u128)(text[i] - '0');
    for (size_t i = 0; i < 3; i++)
        thousandths = thousandths * 10 + (i < fraction_digits ? (u128)(text[point + 1 + i] - '0') : 0);
    /* No 128-bit division: lightc links no libgcc for one. A fraction is
     * in a unit of whole seconds, and ms has none. */
    u128 total = whole * unit_ms + thousandths * (unit_ms / 1000);
    if (total > (u128)INT64_MAX) return LC_ERR_RANGE;
    if ((int64_t)total < min || (int64_t)total > max) return LC_ERR_RANGE;
    *ms = (int64_t)total;
    return 0;
}

static void duration_against_model(const char *text, size_t length, int64_t min, int64_t max) {
    int64_t ms;
    int32_t error = model_duration(text, length, min, max, &ms);
    if (!duration_gives(text, length, min, max, error, ms)) model_mismatches++;
}

static void duration_short_text(const char *text, size_t length) {
    duration_against_model(text, length, INT64_MIN, INT64_MAX);
    duration_against_model(text, length, 1, 60000);
}

static void test_durations_agree_with_the_model_on_short_texts(void) {
    static const char alphabet[] = { '0', '1', '9', '.', 'm', 's', 'h', 'd', '-', ' ' };
    model_mismatches = 0;
    each_short_text(alphabet, sizeof alphabet, duration_short_text);
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

static void test_durations_agree_with_the_model_about_the_limits(void) {
    static const char *const units[] = { "", "ms", "s", "m", "h", "d" };
    static const uint64_t unit_ms[] = { 1000, 1, 1000, 60000, 3600000, 86400000 };
    static const char *const fractions[] = { "", ".0", ".5", ".05", ".999", ".001", ".000", ".1234", "." };
    model_mismatches = 0;
    char text[64];
    for (size_t u = 0; u < sizeof units / sizeof units[0]; u++) {
        /* About the most the unit takes, and about where its product
         * passes what a uint64_t holds. */
        uint64_t edges[2] = { (uint64_t)INT64_MAX / unit_ms[u], UINT64_MAX / unit_ms[u] };
        for (size_t e = 0; e < 2; e++) {
            for (uint64_t d = 0; d <= 4; d++) {
                for (size_t f = 0; f < sizeof fractions / sizeof fractions[0]; f++) {
                    size_t n = decimal(text, false, edges[e] - 2 + d);
                    for (size_t i = 0; fractions[f][i]; i++) text[n++] = fractions[f][i];
                    for (size_t i = 0; units[u][i]; i++) text[n++] = units[u][i];
                    duration_against_model(text, n, INT64_MIN, INT64_MAX);
                    duration_against_model(text, n, 0, INT64_MAX - 1);
                }
                /* Every fraction of three digits. */
                for (int t = 0; t < 1000; t++) {
                    size_t n = decimal(text, false, edges[e] - 2 + d);
                    text[n++] = '.';
                    text[n++] = (char)('0' + t / 100);
                    text[n++] = (char)('0' + t / 10 % 10);
                    text[n++] = (char)('0' + t % 10);
                    for (size_t i = 0; units[u][i]; i++) text[n++] = units[u][i];
                    duration_against_model(text, n, INT64_MIN, INT64_MAX);
                }
            }
        }
        /* Random numbers of every size, with every fraction, in this unit. */
        for (int i = 0; i < 3000; i++) {
            uint64_t whole = random_next() >> (random_next() % 64);
            size_t n = decimal(text, false, whole);
            const char *fraction = fractions[random_next() % (sizeof fractions / sizeof fractions[0])];
            for (size_t k = 0; fraction[k]; k++) text[n++] = fraction[k];
            if (random_next() & 1) {
                /* A fraction of random digits, of 1 to 3 of them. */
                size_t digits = 1 + random_next() % 3;
                n = decimal(text, false, whole);
                text[n++] = '.';
                for (size_t k = 0; k < digits; k++) text[n++] = (char)('0' + random_next() % 10);
            }
            for (size_t k = 0; units[u][k]; k++) text[n++] = units[u][k];
            int64_t a = (int64_t)(random_next() >> 1), b = (int64_t)(random_next() >> 1);
            duration_against_model(text, n, INT64_MIN, INT64_MAX);
            duration_against_model(text, n, a < b ? a : b, a < b ? b : a);
        }
    }
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* ===== lc_string_has_control ===== */

/* Each byte alone, and at the start, middle and end of other text. */
static void test_has_control_every_byte(void) {
    size_t wrong = 0;
    for (int b = 0; b < 256; b++) {
        bool control = b < 0x20 || b == 0x7f;
        char text[5] = { 'a', 'b', 'c', 'd', 'e' };
        char one = (char)b;
        if (has_control(&one, 1) != control) wrong++;
        for (size_t at = 0; at < sizeof text; at++) {
            text[at] = (char)b;
            if (has_control(text, sizeof text) != control) wrong++;
            text[at] = 'a';
        }
        if (wrong) {
            _test_print_text("  lc_string_has_control is wrong for byte 0x");
            lc_print_byte_hex(TEST_FD, (uint8_t)b);
            _test_print_text("\n");
            break;
        }
    }
    TEST_ASSERT_EQ(wrong, (size_t)0);
}

/* Tab and newline count as control characters, and so does a NUL, which
 * text with a length can hold. */
static void test_has_control_tab_newline_and_nul(void) {
    TEST_ASSERT(has_control(T("\t")));
    TEST_ASSERT(has_control(T("\n")));
    TEST_ASSERT(has_control(T("\r")));
    TEST_ASSERT(has_control(T("\0")));
    TEST_ASSERT(has_control(T("name\0hidden")));
    TEST_ASSERT(has_control(T("a\tb")));
    TEST_ASSERT(has_control(T("line\n")));
    TEST_ASSERT(has_control(T("\x1b[31mred")));
    TEST_ASSERT(has_control(T("\x7f")));
    TEST_ASSERT(has_control(T("del\x7f")));
    TEST_ASSERT(!has_control(T("web-1")));
    TEST_ASSERT(!has_control(T(" !\"#~")));
    TEST_ASSERT(!has_control(T("h\xc3\xa9llo")));      /* UTF-8 */
    TEST_ASSERT(!has_control(T("\x80\x9f\xc2\x85\xff")));
    TEST_ASSERT(!has_control(T("")));
    TEST_ASSERT(!has_control(NULL, 0));
    TEST_ASSERT(!has_control(NULL, 8));
}

/* ===== lc_parse_f64 and lc_parse_f32 ===== */

/* The magnitude's bits of a double or a float, and infinity's. */
#define F64_MAGNITUDE UINT64_C(0x7fffffffffffffff)
#define F64_INFINITY  UINT64_C(0x7ff0000000000000)
#define F32_MAGNITUDE UINT64_C(0x7fffffff)
#define F32_INFINITY  UINT64_C(0x7f800000)

/* Each call writes the value, or 0 on an error, over this. */
#define NOT_WRITTEN 1.5

/* The error, or OK, and the value's bits. */
static void show_float_result(int32_t error, uint64_t bits) {
    _test_print_text(error ? lc_error_name(error) : "OK");
    _test_print_text(" ");
    lc_print_hex(TEST_FD, bits);
}

/* Is lc_parse_f64's result for text, when is_double, or else
 * lc_parse_f32's, `error` with .value 0 and a value of the bits `bits`,
 * or 0 on an error? Prints the call when it is not. */
static bool float_gives(bool is_double, const char *text, size_t length, int32_t error, uint64_t bits) {
    const char *copy = at_guard(text, length);
    lc_result r;
    uint64_t got;
    if (is_double) {
        double value = NOT_WRITTEN;
        r = lc_parse_f64(copy, length, &value);
        got = lc_double_to_bits(value);
    } else {
        float value = (float)NOT_WRITTEN;
        r = lc_parse_f32(copy, length, &value);
        got = lc_float_to_bits(value);
    }
    if (error) bits = 0;
    bool good = r.error == error && r.value == 0 && got == bits;
    if (!good && model_mismatches < MISMATCHES_PRINTED) {
        _test_print_text(is_double ? "  lc_parse_f64(" : "  lc_parse_f32(");
        show(text, length);
        _test_print_text("): expected ");
        show_float_result(error, bits);
        _test_print_text(", got ");
        show_float_result(r.error, got);
        if (r.value != 0) _test_print_text(" with .value not 0");
        _test_print_text("\n");
    }
    return good;
}

#define F64_OK(s, b)     TEST_ASSERT(float_gives(true, T(s), 0, (b)))
#define F64_FAILS(s, e)  TEST_ASSERT(float_gives(true, T(s), (e), 0))
#define F32_OK(s, b)     TEST_ASSERT(float_gives(false, T(s), 0, (b)))
#define F32_FAILS(s, e)  TEST_ASSERT(float_gives(false, T(s), (e), 0))
#define FLOATS_FAIL(s, e) \
    do {                  \
        F64_FAILS(s, e);  \
        F32_FAILS(s, e);  \
    } while (0)

/* --- The hard cases of tests/data/parse_float_cases.h --- */

typedef struct {
    bool        is_double;
    const char *text;
    size_t      length;
    uint64_t    bits;           /* infinity's for LC_ERR_RANGE */
} float_case;

#define F64(text, bits) { true, text, sizeof(text) - 1, bits },
#define F32(text, bits) { false, text, sizeof(text) - 1, bits },
static const float_case float_cases[] = {
#include "data/parse_float_cases.h"
};
#undef F64
#undef F32
#define FLOAT_CASE_COUNT (sizeof float_cases / sizeof float_cases[0])

/* Does a case give its bits, or LC_ERR_RANGE for infinity's? */
static bool float_case_holds(const float_case *c) {
    uint64_t magnitude = c->bits & (c->is_double ? F64_MAGNITUDE : F32_MAGNITUDE);
    bool infinite = magnitude == (c->is_double ? F64_INFINITY : F32_INFINITY);
    return float_gives(c->is_double, c->text, c->length, infinite ? LC_ERR_RANGE : 0, c->bits);
}

/* The cases of one format that do not hold, after a count that there are
 * some. */
static size_t float_cases_wrong(bool is_double) {
    size_t wrong = 0, count = 0;
    model_mismatches = 0;
    for (size_t i = 0; i < FLOAT_CASE_COUNT; i++) {
        if (float_cases[i].is_double != is_double) continue;
        count++;
        if (!float_case_holds(&float_cases[i])) {
            wrong++;
            model_mismatches++;
        }
    }
    TEST_ASSERT(count >= 40);
    return wrong;
}

static void test_f64_hard_cases(void) {
    TEST_ASSERT_EQ(float_cases_wrong(true), (size_t)0);
}

static void test_f32_hard_cases(void) {
    TEST_ASSERT_EQ(float_cases_wrong(false), (size_t)0);
}

/* --- The form --- */

/* JSON's numbers, each part of it. */
static void test_floats_read_json_numbers(void) {
    F64_OK("0", 0);
    F64_OK("-0", UINT64_C(0x8000000000000000));
    F64_OK("42", UINT64_C(0x4045000000000000));
    F64_OK("-42", UINT64_C(0xc045000000000000));
    F64_OK("0.5", UINT64_C(0x3fe0000000000000));
    F64_OK("-0.5", UINT64_C(0xbfe0000000000000));
    F64_OK("10.25", UINT64_C(0x4024800000000000));
    F64_OK("0.000001", UINT64_C(0x3eb0c6f7a0b5ed8d));
    F64_OK("1e5", UINT64_C(0x40f86a0000000000));
    F64_OK("1E5", UINT64_C(0x40f86a0000000000));
    F64_OK("1e+5", UINT64_C(0x40f86a0000000000));
    F64_OK("1e05", UINT64_C(0x40f86a0000000000));
    F64_OK("1e+0005", UINT64_C(0x40f86a0000000000));
    F64_OK("1e-5", UINT64_C(0x3ee4f8b588e368f1));
    F64_OK("1.0e-05", UINT64_C(0x3ee4f8b588e368f1));
    F64_OK("0e0", 0);
    F64_OK("0.0e-0", 0);
    F64_OK("123.456e-2", UINT64_C(0x3ff3c0c1fc8f3238));
    F64_OK("1.000", UINT64_C(0x3ff0000000000000));
    F64_OK("100", UINT64_C(0x4059000000000000));
    F32_OK("0", 0);
    F32_OK("-0", 0x80000000u);
    F32_OK("0.5", 0x3f000000u);
    F32_OK("1e5", 0x47c35000u);
    F32_OK("1E+05", 0x47c35000u);
    F32_OK("-1.5e-7", 0xb4210fb0u);
}

/* No '+' in front, and no point without a digit on each side. */
static void test_floats_refuse_a_plus_and_a_bare_point(void) {
    FLOATS_FAIL("+1", LC_ERR_INVAL);
    FLOATS_FAIL("+0", LC_ERR_INVAL);
    FLOATS_FAIL("+0.5", LC_ERR_INVAL);
    FLOATS_FAIL("+", LC_ERR_INVAL);
    FLOATS_FAIL("-", LC_ERR_INVAL);
    FLOATS_FAIL(".5", LC_ERR_INVAL);
    FLOATS_FAIL("-.5", LC_ERR_INVAL);
    FLOATS_FAIL("+.5", LC_ERR_INVAL);
    FLOATS_FAIL("5.", LC_ERR_INVAL);
    FLOATS_FAIL("-5.", LC_ERR_INVAL);
    FLOATS_FAIL(".", LC_ERR_INVAL);
    FLOATS_FAIL("-.", LC_ERR_INVAL);
    FLOATS_FAIL("5.e5", LC_ERR_INVAL);
    FLOATS_FAIL(".5e5", LC_ERR_INVAL);
    FLOATS_FAIL(".e5", LC_ERR_INVAL);
    FLOATS_FAIL("-e5", LC_ERR_INVAL);
    FLOATS_FAIL("1..5", LC_ERR_INVAL);
    FLOATS_FAIL("1.2.3", LC_ERR_INVAL);
}

/* No zero in front of the whole part, but in "0" itself; the exponent
 * may have some. */
static void test_floats_refuse_leading_zeros(void) {
    FLOATS_FAIL("00", LC_ERR_INVAL);
    FLOATS_FAIL("01", LC_ERR_INVAL);
    FLOATS_FAIL("-01", LC_ERR_INVAL);
    FLOATS_FAIL("-00", LC_ERR_INVAL);
    FLOATS_FAIL("00.5", LC_ERR_INVAL);
    FLOATS_FAIL("-00.5", LC_ERR_INVAL);
    FLOATS_FAIL("0123.4", LC_ERR_INVAL);
    FLOATS_FAIL("00e5", LC_ERR_INVAL);
    FLOATS_FAIL("01e5", LC_ERR_INVAL);
    FLOATS_FAIL("09007199254740993", LC_ERR_INVAL);
    F64_OK("0.05", UINT64_C(0x3fa999999999999a));
    F64_OK("-0.05", UINT64_C(0xbfa999999999999a));
    F64_OK("0e5", 0);
    F64_OK("1e007", UINT64_C(0x416312d000000000));
    F64_OK("1e-007", UINT64_C(0x3e7ad7f29abcaf48));
    F32_OK("0.05", 0x3d4ccccdu);
}

static void test_floats_refuse_a_bad_exponent(void) {
    FLOATS_FAIL("1e", LC_ERR_INVAL);
    FLOATS_FAIL("1E", LC_ERR_INVAL);
    FLOATS_FAIL("1e+", LC_ERR_INVAL);
    FLOATS_FAIL("1e-", LC_ERR_INVAL);
    FLOATS_FAIL("1.5e", LC_ERR_INVAL);
    FLOATS_FAIL("e5", LC_ERR_INVAL);
    FLOATS_FAIL("E5", LC_ERR_INVAL);
    FLOATS_FAIL("1e+-5", LC_ERR_INVAL);
    FLOATS_FAIL("1e-+5", LC_ERR_INVAL);
    FLOATS_FAIL("1e--5", LC_ERR_INVAL);
    FLOATS_FAIL("1e++5", LC_ERR_INVAL);
    FLOATS_FAIL("1ee5", LC_ERR_INVAL);
    FLOATS_FAIL("1eE5", LC_ERR_INVAL);
    FLOATS_FAIL("1e5e5", LC_ERR_INVAL);
    FLOATS_FAIL("1e5.5", LC_ERR_INVAL);
    FLOATS_FAIL("1e.5", LC_ERR_INVAL);
    FLOATS_FAIL("1e5.", LC_ERR_INVAL);
    FLOATS_FAIL("1d5", LC_ERR_INVAL);
    FLOATS_FAIL("1p5", LC_ERR_INVAL);
}

/* No infinity, NaN, hexadecimal or suffix: a value read is finite. */
static void test_floats_refuse_inf_nan_hex_and_suffixes(void) {
    FLOATS_FAIL("inf", LC_ERR_INVAL);
    FLOATS_FAIL("-inf", LC_ERR_INVAL);
    FLOATS_FAIL("+inf", LC_ERR_INVAL);
    FLOATS_FAIL("Inf", LC_ERR_INVAL);
    FLOATS_FAIL("INF", LC_ERR_INVAL);
    FLOATS_FAIL("infinity", LC_ERR_INVAL);
    FLOATS_FAIL("Infinity", LC_ERR_INVAL);
    FLOATS_FAIL("-Infinity", LC_ERR_INVAL);
    FLOATS_FAIL("nan", LC_ERR_INVAL);
    FLOATS_FAIL("NaN", LC_ERR_INVAL);
    FLOATS_FAIL("-nan", LC_ERR_INVAL);
    FLOATS_FAIL("NAN", LC_ERR_INVAL);
    FLOATS_FAIL("nan(0x1)", LC_ERR_INVAL);
    FLOATS_FAIL("0x1p3", LC_ERR_INVAL);
    FLOATS_FAIL("0x1.8p1", LC_ERR_INVAL);
    FLOATS_FAIL("0x10", LC_ERR_INVAL);
    FLOATS_FAIL("0X10", LC_ERR_INVAL);
    FLOATS_FAIL("-0x1p-2", LC_ERR_INVAL);
    FLOATS_FAIL("0b101", LC_ERR_INVAL);
    FLOATS_FAIL("1.5f", LC_ERR_INVAL);
    FLOATS_FAIL("1.5F", LC_ERR_INVAL);
    FLOATS_FAIL("1f", LC_ERR_INVAL);
    FLOATS_FAIL("1.5d", LC_ERR_INVAL);
    FLOATS_FAIL("1.5L", LC_ERR_INVAL);
    FLOATS_FAIL("1.5%", LC_ERR_INVAL);
}

static void test_floats_refuse_any_other_text(void) {
    FLOATS_FAIL("", LC_ERR_INVAL);
    FLOATS_FAIL(" 1", LC_ERR_INVAL);
    FLOATS_FAIL("1 ", LC_ERR_INVAL);
    FLOATS_FAIL("1.5 ", LC_ERR_INVAL);
    FLOATS_FAIL("- 1", LC_ERR_INVAL);
    FLOATS_FAIL("1 .5", LC_ERR_INVAL);
    FLOATS_FAIL("1. 5", LC_ERR_INVAL);
    FLOATS_FAIL("1 e5", LC_ERR_INVAL);
    FLOATS_FAIL("1e 5", LC_ERR_INVAL);
    FLOATS_FAIL("\t1.5", LC_ERR_INVAL);
    FLOATS_FAIL("1.5\n", LC_ERR_INVAL);
    FLOATS_FAIL("1.5\r\n", LC_ERR_INVAL);
    FLOATS_FAIL("1\0", LC_ERR_INVAL);
    FLOATS_FAIL("1.5\0", LC_ERR_INVAL);
    FLOATS_FAIL("\0" "1", LC_ERR_INVAL);
    FLOATS_FAIL("1_000.5", LC_ERR_INVAL);
    FLOATS_FAIL("1,5", LC_ERR_INVAL);
    FLOATS_FAIL("1,000.5", LC_ERR_INVAL);
    FLOATS_FAIL("1'000.5", LC_ERR_INVAL);
    FLOATS_FAIL("--1", LC_ERR_INVAL);
    FLOATS_FAIL("-+1", LC_ERR_INVAL);
    FLOATS_FAIL("1-", LC_ERR_INVAL);
    FLOATS_FAIL("1.5-", LC_ERR_INVAL);
    FLOATS_FAIL("1e5-", LC_ERR_INVAL);
    FLOATS_FAIL("x", LC_ERR_INVAL);
    FLOATS_FAIL("1x", LC_ERR_INVAL);
    FLOATS_FAIL("1.5x", LC_ERR_INVAL);
    FLOATS_FAIL("/", LC_ERR_INVAL);                /* '0' - 1 */
    FLOATS_FAIL(":", LC_ERR_INVAL);                /* '9' + 1 */
    FLOATS_FAIL("1.:", LC_ERR_INVAL);
    FLOATS_FAIL("1e:", LC_ERR_INVAL);
    FLOATS_FAIL("\xd9\xa1", LC_ERR_INVAL);         /* U+0661, an Arabic-Indic one */
    FLOATS_FAIL("\xef\xbc\x91.5", LC_ERR_INVAL);   /* U+FF11, a fullwidth one */
    FLOATS_FAIL("\xe2\x88\x92" "1.5", LC_ERR_INVAL); /* U+2212, a minus sign */
    FLOATS_FAIL("1\xc2\xb7" "5", LC_ERR_INVAL);    /* U+00B7, a middle dot */
}

/* NULL text, and NULL for the value, which the call cannot write. */
static void test_floats_refuse_null(void) {
    double d = NOT_WRITTEN;
    float f = (float)NOT_WRITTEN;
    TEST_ASSERT(float_gives(true, NULL, 0, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(true, NULL, 3, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(false, NULL, 0, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(false, NULL, 3, LC_ERR_INVAL, 0));
    lc_result r = lc_parse_f64(at_guard(T("1.5")), 3, NULL);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(r.value, (int64_t)0);
    r = lc_parse_f32(at_guard(T("1.5")), 3, NULL);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    r = lc_parse_f64(NULL, 0, NULL);
    TEST_ASSERT_EQ(r.error, LC_ERR_INVAL);
    /* And each error writes 0, as float_gives checks for every one. */
    TEST_ASSERT_EQ(lc_parse_f64(at_guard(T("x")), 1, &d).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_double_to_bits(d), (uint64_t)0);
    TEST_ASSERT_EQ(lc_parse_f32(at_guard(T("1e39")), 4, &f).error, LC_ERR_RANGE);
    TEST_ASSERT_EQ(lc_float_to_bits(f), (uint32_t)0);
}

/* The form of the whole text first: what is no number gives LC_ERR_INVAL
 * however large or small its digits say it is. */
static void test_floats_check_the_form_before_the_value(void) {
    FLOATS_FAIL("1e999x", LC_ERR_INVAL);
    FLOATS_FAIL("-1e999 ", LC_ERR_INVAL);
    FLOATS_FAIL("1e99999999999999999999999.", LC_ERR_INVAL);
    FLOATS_FAIL("1e-999x", LC_ERR_INVAL);
    FLOATS_FAIL("99999999999999999999999999999999999999999e999+", LC_ERR_INVAL);
    char text[4096];
    size_t n = long_number(text, false, '9', 4000, "x");
    TEST_ASSERT(float_gives(true, text, n, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(false, text, n, LC_ERR_INVAL, 0));
    n = long_number(text, false, '9', 4000, "");
    TEST_ASSERT(float_gives(true, text, n, LC_ERR_RANGE, 0));
    TEST_ASSERT(float_gives(false, text, n, LC_ERR_RANGE, 0));
}

/* -0 reads as -0, unlike the integers' "-0": a double has a zero of each
 * sign. So does a negative number too small for the format. */
static void test_floats_keep_the_sign_of_zero(void) {
    F64_OK("-0", UINT64_C(0x8000000000000000));
    F64_OK("-0.0", UINT64_C(0x8000000000000000));
    F64_OK("-0.000", UINT64_C(0x8000000000000000));
    F64_OK("-0e5", UINT64_C(0x8000000000000000));
    F64_OK("-0e-99999999999999999999", UINT64_C(0x8000000000000000));
    F64_OK("-1e-400", UINT64_C(0x8000000000000000));
    F64_OK("-1e-99999999999999999999", UINT64_C(0x8000000000000000));
    F64_OK("0", 0);
    F64_OK("0.0", 0);
    F64_OK("1e-400", 0);
    F32_OK("-0", 0x80000000u);
    F32_OK("-0.0e0", 0x80000000u);
    F32_OK("-1e-46", 0x80000000u);
    F32_OK("1e-46", 0);
}

/* LC_ERR_RANGE for a value that rounds to infinity, and for nothing
 * smaller: a value too small rounds to a subnormal or to 0, with no error. */
static void test_floats_overflow_is_an_error_and_underflow_is_not(void) {
    FLOATS_FAIL("1e400", LC_ERR_RANGE);
    FLOATS_FAIL("-1e400", LC_ERR_RANGE);
    F64_FAILS("1e309", LC_ERR_RANGE);
    F64_FAILS("-1.7976931348623159e308", LC_ERR_RANGE);
    F64_OK("1.7976931348623157e308", UINT64_C(0x7fefffffffffffff));
    F64_OK("-1.7976931348623158e308", UINT64_C(0xffefffffffffffff));
    F64_OK("1e308", UINT64_C(0x7fe1ccf385ebc8a0));
    F32_FAILS("1e39", LC_ERR_RANGE);
    F32_FAILS("3.4028236e38", LC_ERR_RANGE);
    F32_FAILS("-3.4028236e38", LC_ERR_RANGE);
    F32_FAILS("1e308", LC_ERR_RANGE);
    F32_OK("3.4028235e38", 0x7f7fffffu);
    F64_OK("1e-310", UINT64_C(0x000012688b70e62b));
    F64_OK("4.9406564584124654e-324", 1);
    F64_OK("2.4703282292062328e-324", 1);
    F64_OK("2.4703282292062327e-324", 0);
    F64_OK("1e-324", 0);
    F32_OK("1e-40", 0x000116c2u);
    F32_OK("1.401298464324817e-45", 1);
    F32_OK("7.006492321624086e-46", 1);
    F32_OK("7.006492321624085e-46", 0);
    /* Far out of range both ways, past what an exponent of 64 bits holds,
     * and brought back by the digits. */
    FLOATS_FAIL("1e99999999999999999999999999999999", LC_ERR_RANGE);
    F64_OK("1e-99999999999999999999999999999999", 0);
    F64_OK("0e99999999999999999999999999999999", 0);
    F32_OK("0e99999999999999999999999999999999", 0);
    char text[1024];
    size_t n = 0;
    text[n++] = '0';
    text[n++] = '.';
    for (int i = 0; i < 700; i++) text[n++] = '0';
    lc_bytes_copy(text + n, "15e701", 6);
    n += 6;
    TEST_ASSERT(float_gives(true, text, n, 0, UINT64_C(0x3ff8000000000000)));   /* 1.5 */
    TEST_ASSERT(float_gives(false, text, n, 0, 0x3fc00000u));
    n = long_number(text, false, '2', 700, "e-699");
    TEST_ASSERT(float_gives(true, text, n, 0, UINT64_C(0x4000000000000000)));   /* 2 */
    TEST_ASSERT(float_gives(false, text, n, 0, 0x40000000u));
}

/* Each reads its length and no further. */
static void test_floats_stop_at_their_length(void) {
    TEST_ASSERT(float_gives(true, "1.5x", 3, 0, UINT64_C(0x3ff8000000000000)));
    TEST_ASSERT(float_gives(true, "0.25", 3, 0, UINT64_C(0x3fc999999999999a)));
    TEST_ASSERT(float_gives(true, "1e10", 3, 0, UINT64_C(0x4024000000000000)));
    TEST_ASSERT(float_gives(true, "1e5", 2, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(true, "1.5", 2, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(true, "-1", 1, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(true, "7", 0, LC_ERR_INVAL, 0));
    TEST_ASSERT(float_gives(true, "1e400", 4, 0, UINT64_C(0x483d6329f1c35ca5)));   /* 1e40 */
    TEST_ASSERT(float_gives(false, "1e400", 4, LC_ERR_RANGE, 0));
    TEST_ASSERT(float_gives(false, "3.25\n", 4, 0, 0x40500000u));
}

/* --- The rounding mode --- */

/* The FP environment's rounding mode, as each arch keeps it: MXCSR's RC
 * field on x86_64, FPCR's RMode on aarch64. No lightc header sets it yet. */
enum { ROUND_NEAREST, ROUND_UP, ROUND_DOWN, ROUND_TO_ZERO };

static void set_rounding(int mode) {
#if defined(__x86_64__)
    static const uint32_t rc[] = { 0, 2, 1, 3 };
    uint32_t csr;
    __asm__ volatile("stmxcsr %0" : "=m"(csr));
    csr = (csr & ~(UINT32_C(3) << 13)) | (rc[mode] << 13);
    __asm__ volatile("ldmxcsr %0" : : "m"(csr));
#elif defined(__aarch64__)
    static const uint64_t rmode[] = { 0, 1, 2, 3 };
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr = (fpcr & ~(UINT64_C(3) << 22)) | (rmode[mode] << 22);
    __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
}

/* 1 + 2^-60 and -(1 + 2^-60), as the mode rounds them: so that the test
 * knows the mode is in force. */
static void sum_in_mode(uint64_t *up, uint64_t *down) {
    volatile double one = 1.0, tiny = 0x1p-60;
    *up = lc_double_to_bits(one + tiny);
    *down = lc_double_to_bits(-one - tiny);
}

/* Every hard case, in each rounding mode: the result is to nearest,
 * whatever the mode. */
static void test_floats_round_to_nearest_in_every_mode(void) {
    static const char *const names[] = { "to nearest", "up", "down", "toward zero" };
    static const uint64_t up[] = { UINT64_C(0x3ff0000000000000), UINT64_C(0x3ff0000000000001),
                                   UINT64_C(0x3ff0000000000000), UINT64_C(0x3ff0000000000000) };
    static const uint64_t down[] = { UINT64_C(0xbff0000000000000), UINT64_C(0xbff0000000000000),
                                     UINT64_C(0xbff0000000000001), UINT64_C(0xbff0000000000000) };
    for (int mode = ROUND_UP; mode <= ROUND_TO_ZERO; mode++) {
        set_rounding(mode);
        uint64_t u, d;
        sum_in_mode(&u, &d);
        TEST_ASSERT_EQ(u, up[mode]);
        TEST_ASSERT_EQ(d, down[mode]);
        size_t wrong = float_cases_wrong(true) + float_cases_wrong(false);
        if (wrong) {
            _test_print_text("  in the mode that rounds ");
            _test_print_text(names[mode]);
            _test_print_text("\n");
        }
        TEST_ASSERT_EQ(wrong, (size_t)0);
    }
    set_rounding(ROUND_NEAREST);
}

/* --- The float model --- */

/*
 * The model reads the form with a table of states, and finds the value
 * by a binary search over the bits of the format: the bits b it gives are
 * the least whose halfway point to b + 1 is above the text's value, or on
 * it with b even, compared exactly in big integers built from powers of
 * ten, where src/parse.c rounds from Eisel-Lemire's product and compares
 * with powers of five only in its slow path. It tries the function's bits
 * first, which two comparisons confirm when they are that least b, so
 * that the search runs only when they are not: under qemu-user, a search
 * of 64 steps for each text took the debug build past the limit of 10 s.
 */

#define MODEL_WORDS 128

typedef struct {
    size_t   used;
    uint64_t word[MODEL_WORDS];
} model_big;

static void model_set(model_big *a, uint64_t v) {
    a->used = v != 0;
    a->word[0] = v;
}

static void model_multiply_add(model_big *a, uint64_t m, uint64_t add) {
    uint64_t carry = add;
    for (size_t i = 0; i < a->used; i++) {
        u128 p = (u128)a->word[i] * m + carry;
        a->word[i] = (uint64_t)p;
        carry = (uint64_t)(p >> 64);
    }
    if (carry != 0) {
        if (a->used == MODEL_WORDS) {
            _test_print_text("  the model's big integer is too small\n");
            lc_kernel_exit(3);
        }
        a->word[a->used++] = carry;
    }
}

static void model_multiply_power_of_ten(model_big *a, uint64_t n) {
    for (; n >= 19; n -= 19) model_multiply_add(a, UINT64_C(10000000000000000000), 0);
    uint64_t rest = 1;
    for (; n > 0; n--) rest *= 10;
    model_multiply_add(a, rest, 0);
}

static void model_shift_left(model_big *a, size_t n) {
    if (a->used == 0) return;
    size_t words = n / 64, bits = n % 64;
    if (a->used + words + 1 > MODEL_WORDS) {
        _test_print_text("  the model's big integer is too small\n");
        lc_kernel_exit(3);
    }
    a->word[a->used + words] = 0;
    for (size_t i = a->used; i-- > 0;) {
        a->word[i + words + 1] |= bits ? a->word[i] >> (64 - bits) : 0;
        a->word[i + words] = a->word[i] << bits;
    }
    for (size_t i = 0; i < words; i++) a->word[i] = 0;
    a->used += words + 1;
    while (a->used > 0 && a->word[a->used - 1] == 0) a->used--;
}

/* a = b, the words in use only. */
static void model_copy(model_big *a, const model_big *b) {
    a->used = b->used;
    for (size_t i = 0; i < b->used; i++) a->word[i] = b->word[i];
}

static int model_compare(const model_big *a, const model_big *b) {
    if (a->used != b->used) return a->used < b->used ? -1 : 1;
    for (size_t i = a->used; i-- > 0;)
        if (a->word[i] != b->word[i]) return a->word[i] < b->word[i] ? -1 : 1;
    return 0;
}

/* The states of the form, and the next on each byte. */
enum { AT_START, AFTER_MINUS, AFTER_ZERO, IN_WHOLE, AFTER_POINT, IN_FRACTION, AFTER_E, AFTER_E_SIGN,
       IN_EXPONENT, NOT_A_NUMBER };

static int model_next(int state, char c) {
    bool digit = c >= '0' && c <= '9', e = c == 'e' || c == 'E', sign = c == '+' || c == '-';
    switch (state) {
    case AT_START:     return c == '-' ? AFTER_MINUS : c == '0' ? AFTER_ZERO : digit ? IN_WHOLE : NOT_A_NUMBER;
    case AFTER_MINUS:  return c == '0' ? AFTER_ZERO : digit ? IN_WHOLE : NOT_A_NUMBER;
    case AFTER_ZERO:   return c == '.' ? AFTER_POINT : e ? AFTER_E : NOT_A_NUMBER;
    case IN_WHOLE:     return digit ? IN_WHOLE : c == '.' ? AFTER_POINT : e ? AFTER_E : NOT_A_NUMBER;
    case AFTER_POINT:  return digit ? IN_FRACTION : NOT_A_NUMBER;
    case IN_FRACTION:  return digit ? IN_FRACTION : e ? AFTER_E : NOT_A_NUMBER;
    case AFTER_E:      return sign ? AFTER_E_SIGN : digit ? IN_EXPONENT : NOT_A_NUMBER;
    case AFTER_E_SIGN: return digit ? IN_EXPONENT : NOT_A_NUMBER;
    case IN_EXPONENT:  return digit ? IN_EXPONENT : NOT_A_NUMBER;
    default:           return NOT_A_NUMBER;
    }
}

/* A format as the model sees it. */
typedef struct {
    int      fraction_bits;   /* 52, 23 */
    int      least_exponent;  /* of the last bit of a subnormal: -1074, -149 */
    uint64_t infinity;        /* the bits of +infinity */
    uint64_t sign;            /* the sign bit */
} model_format;

static const model_format model_double = { 52, -1074, UINT64_C(0x7ff0000000000000), UINT64_C(1) << 63 };
static const model_format model_float = { 23, -149, UINT64_C(0x7f800000), UINT64_C(1) << 31 };

/* The halfway point above the value of bits b: (2m + 1) * 2^e2. */
static void model_halfway(const model_format *f, uint64_t b, uint64_t *odd, int64_t *e2) {
    uint64_t field = b >> f->fraction_bits, m = b & ((UINT64_C(1) << f->fraction_bits) - 1);
    int64_t e = f->least_exponent;
    if (field != 0) {
        m |= UINT64_C(1) << f->fraction_bits;
        e += (int64_t)field - 1;
    }
    *odd = 2 * m + 1;
    *e2 = e - 1;
}

/* What the text's value D * 10^k is to the halfway point above bits b:
 * -1, 0 or 1. a10 is D * 10^max(k, 0), p10 10^max(-k, 0). */
static int model_against_halfway(const model_format *f, const model_big *a10, const model_big *p10, uint64_t b) {
    uint64_t odd;
    int64_t e2;
    model_halfway(f, b, &odd, &e2);
    static model_big a, h;
    model_copy(&a, a10);
    model_copy(&h, p10);
    model_multiply_add(&h, odd, 0);
    if (e2 < 0) model_shift_left(&a, (size_t)-e2);
    else model_shift_left(&h, (size_t)e2);
    return model_compare(&a, &h);
}

/* Does the value round to bits b or below: is it below the halfway point
 * above b, or on it with b even? */
static bool model_rounds_to_or_below(const model_format *f, const model_big *a10, const model_big *p10,
                                     uint64_t b) {
    int order = model_against_halfway(f, a10, p10, b);
    return order < 0 || (order == 0 && (b & 1) == 0);
}

/*
 * What lc_parse_f64 (with model_double) or lc_parse_f32 gives for text, by
 * parse.h's rules: the error, and the bits, 0 on an error. `hint` is the
 * magnitude the function gave, which the model tries first: when it is
 * the least that the value rounds to or below, two comparisons show it,
 * where the search over every value takes 64.
 */
static int32_t model_float_parse(const model_format *f, const char *text, size_t length, uint64_t hint,
                                 uint64_t *bits) {
    *bits = 0;
    if (text == NULL) return LC_ERR_INVAL;
    int state = AT_START;
    for (size_t i = 0; i < length; i++) state = model_next(state, text[i]);
    if (state != AFTER_ZERO && state != IN_WHOLE && state != IN_FRACTION && state != IN_EXPONENT)
        return LC_ERR_INVAL;

    /* D, its digits from the first that is not 0, and k. */
    static model_big d, p;
    model_set(&d, 0);
    bool negative = text[0] == '-', in_fraction = false, seen = false;
    int64_t k = 0, exponent = 0, digits = 0;
    size_t i = negative;
    for (; i < length && text[i] != 'e' && text[i] != 'E'; i++) {
        if (text[i] == '.') {
            in_fraction = true;
            continue;
        }
        if (in_fraction) k--;
        seen |= text[i] != '0';
        if (seen) {
            model_multiply_add(&d, 10, (uint64_t)(text[i] - '0'));
            digits++;
        }
    }
    if (i < length) {
        bool minus = text[++i] == '-';
        if (text[i] == '-' || text[i] == '+') i++;
        for (; i < length; i++)
            if (exponent < INT64_C(1000000000000000)) exponent = exponent * 10 + (text[i] - '0');
        k += minus ? -exponent : exponent;
    }
    uint64_t sign = negative ? f->sign : 0;
    if (d.used == 0) {
        *bits = sign;
        return 0;
    }
    /* Far out, either way, for both formats: 10^400 and 10^-400. */
    if (digits - 1 + k > 400) return LC_ERR_RANGE;
    if (digits - 1 + k < -400) {
        *bits = sign;
        return 0;
    }
    model_set(&p, 1);
    if (k >= 0) model_multiply_power_of_ten(&d, (uint64_t)k);
    else model_multiply_power_of_ten(&p, (uint64_t)-k);

    /* The least b from 0 to infinity's - 1 that the value rounds to or
     * below; past the largest finite value, LC_ERR_RANGE. */
    uint64_t low = 0, high = f->infinity - 1;
    if (!model_rounds_to_or_below(f, &d, &p, high)) return LC_ERR_RANGE;
    if (hint < high && model_rounds_to_or_below(f, &d, &p, hint) &&
        (hint == 0 || !model_rounds_to_or_below(f, &d, &p, hint - 1)))
        low = high = hint;
    while (low < high) {
        uint64_t middle = low + (high - low) / 2;
        if (model_rounds_to_or_below(f, &d, &p, middle)) high = middle;
        else low = middle + 1;
    }
    *bits = sign | low;
    return 0;
}

/* The magnitude lc_parse_f64, or lc_parse_f32, gives for text: the model's
 * hint. */
static uint64_t float_hint(bool is_double, const char *text, size_t length) {
    const char *copy = at_guard(text, length);
    if (is_double) {
        double value;
        (void)lc_parse_f64(copy, length, &value).error;
        return lc_double_to_bits(value) & F64_MAGNITUDE;
    }
    float value;
    (void)lc_parse_f32(copy, length, &value).error;
    return lc_float_to_bits(value) & F32_MAGNITUDE;
}

/* Both functions on text, against the model. */
static void floats_against_model(const char *text, size_t length) {
    uint64_t bits;
    int32_t error = model_float_parse(&model_double, text, length, float_hint(true, text, length), &bits);
    if (!float_gives(true, text, length, error, bits)) model_mismatches++;
    error = model_float_parse(&model_float, text, length, float_hint(false, text, length), &bits);
    if (!float_gives(false, text, length, error, bits)) model_mismatches++;
}

static void test_floats_agree_with_the_model_on_short_texts(void) {
    static const char alphabet[] = { '0', '1', '5', '9', '-', '+', '.', 'e', 'E', ' ' };
    model_mismatches = 0;
    each_short_text(alphabet, sizeof alphabet, floats_against_model);
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* --- Texts of the halfway points between two values --- */

/* A number in base 10^9, for writing a halfway point out in decimal. */
typedef struct {
    size_t   used;
    uint32_t limb[160];         /* 1440 digits, the least significant first */
} decimal_number;

static void decimal_set(decimal_number *n, uint64_t v) {
    n->used = 0;
    for (; v != 0; v /= 1000000000) n->limb[n->used++] = (uint32_t)(v % 1000000000);
}

/* n = n * m, for m < 2^32. */
static void decimal_multiply(decimal_number *n, uint64_t m) {
    uint64_t carry = 0;
    for (size_t i = 0; i < n->used; i++) {
        uint64_t p = n->limb[i] * m + carry;
        n->limb[i] = (uint32_t)(p % 1000000000);
        carry = p / 1000000000;
    }
    for (; carry != 0; carry /= 1000000000) n->limb[n->used++] = (uint32_t)(carry % 1000000000);
}

/* The digits of n, with no zero in front. */
static size_t decimal_text(const decimal_number *n, char *out) {
    size_t k = 0;
    for (size_t i = n->used; i-- > 0;) {
        char digits[9];
        uint32_t v = n->limb[i];
        for (int j = 8; j >= 0; j--) {
            digits[j] = (char)('0' + v % 10);
            v /= 10;
        }
        for (int j = 0; j < 9; j++)
            if (k > 0 || digits[j] != '0') out[k++] = digits[j];
    }
    return k;
}

static size_t append_signed(char *out, int64_t v) {
    size_t k = 0;
    if (v < 0) out[k++] = '-';
    return k + decimal(out + k, false, (uint64_t)(v < 0 ? -v : v));
}

/*
 * The text of the halfway point above bits b, exactly, as "<digits>e<n>";
 * or, with how 1, just above it, a 1 put `zeros` places after its last
 * digit; with how -1, just below it, its last digits taken down by one.
 */
static size_t halfway_text(const model_format *f, uint64_t b, int how, size_t zeros, char *out) {
    uint64_t odd;
    int64_t e2;
    model_halfway(f, b, &odd, &e2);
    static decimal_number n;
    decimal_set(&n, odd);
    /* (2m + 1) * 2^e2: times 5^-e2 and 10^e2 when e2 < 0. */
    int64_t e10 = 0;
    for (int64_t left = e2 < 0 ? -e2 : e2; left > 0; left -= 13) {
        int64_t step = left < 13 ? left : 13;
        uint64_t m = 1;
        for (int64_t j = 0; j < step; j++) m *= e2 < 0 ? 5 : 2;
        decimal_multiply(&n, m);
    }
    if (e2 < 0) e10 = e2;
    size_t k = decimal_text(&n, out);
    if (how > 0) {
        for (size_t j = 0; j < zeros; j++) out[k++] = '0';
        out[k++] = '1';
        e10 -= (int64_t)zeros + 1;
    } else if (how < 0) {
        size_t j = k;
        while (out[--j] == '0') out[j] = '9';
        out[j]--;
        for (size_t z = 0; z < zeros; z++) out[k++] = '9';
        e10 -= (int64_t)zeros;
        if (out[0] == '0') {            /* "1000" - 1 is "0999" */
            lc_bytes_move(out, out + 1, k - 1);
            k--;
        }
    }
    out[k++] = 'e';
    return k + append_signed(out + k, e10);
}

/* A text of random digits about the limits of both formats: one to 40 of
 * them, a point among them or none, and an exponent that puts them near
 * where values become subnormal, zero or infinite, or near 1. */
static size_t random_text(char *out) {
    static const int64_t centers[] = { -324, -308, -45, -38, 0, 38, 308 };
    size_t k = 0, digits = 1 + random_next() % 40;
    if (random_next() & 1) out[k++] = '-';
    size_t point = random_next() % (digits + 1);
    size_t start = k;
    for (size_t i = 0; i < digits; i++) {
        if (i == point && i > 0) out[k++] = '.';
        out[k++] = (char)('0' + random_next() % 10);
    }
    if (out[start] == '0' && digits > 1 && out[start + 1] != '.') out[start] = '1';
    int64_t center = centers[random_next() % (sizeof centers / sizeof centers[0])];
    int64_t exponent = center - (int64_t)(point > 0 ? point : digits) + (int64_t)(random_next() % 7) - 3;
    out[k++] = random_next() & 1 ? 'e' : 'E';
    return k + append_signed(out + k, exponent);
}

static void test_floats_agree_with_the_model_about_the_limits(void) {
    model_mismatches = 0;
    static char text[2048];
    for (int i = 0; i < 20000; i++) {
        size_t n = random_text(text);
        floats_against_model(text, n);
    }
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* The halfway points between random neighbours, exactly and a little
 * either side, which src/parse.c decides in its slow path when they have
 * more than 19 digits. */
static void test_floats_agree_with_the_model_on_halfway_points(void) {
    model_mismatches = 0;
    static char text[2048];
    for (int i = 0; i < 1000; i++) {
        bool is_double = i & 1;
        const model_format *f = is_double ? &model_double : &model_float;
        uint64_t b = random_next() % (f->infinity - 1);
        if (i % 8 < 2) b = random_next() % 4;                          /* about the smallest subnormal */
        else if (i % 8 < 4) b = (UINT64_C(1) << f->fraction_bits) + random_next() % 3 - 1;   /* about the smallest normal */
        int how = (int)(random_next() % 3) - 1;
        size_t zeros = random_next() % 40;
        size_t n = halfway_text(f, b, how, zeros, text);
        uint64_t bits;
        int32_t error = model_float_parse(f, text, n, float_hint(is_double, text, n), &bits);
        if (!float_gives(is_double, text, n, error, bits)) model_mismatches++;
        /* The model agrees it is a halfway point: below it, b; on it, the
         * even one; above it, b + 1. */
        uint64_t want = how < 0 ? b : how > 0 ? b + 1 : (b & 1) ? b + 1 : b;
        if (error == 0 && bits != want) model_mismatches++;
    }
    TEST_ASSERT_EQ(model_mismatches, (size_t)0);
}

/* --- Eisel-Lemire's powers of five --- */

/* The table of src/parse.c, which no header declares: 5^q for q from -342
 * to 308, each 128 bits, its high word first. */
extern const uint64_t lc_parse_powers_of_five[651][2];

static size_t model_bit_length(const model_big *a) {
    if (a->used == 0) return 0;
    return (a->used - 1) * 64 + (size_t)(64 - __builtin_clzll(a->word[a->used - 1]));
}

/* The 64 bits of a from bit `low` up. */
static uint64_t model_bits_at(const model_big *a, size_t low) {
    size_t w = low / 64, s = low % 64;
    uint64_t lo = w < a->used ? a->word[w] : 0, hi = w + 1 < a->used ? a->word[w + 1] : 0;
    return s ? (lo >> s) | (hi << (64 - s)) : lo;
}

/* out = a * b. */
static void model_multiply(model_big *out, const model_big *a, const model_big *b) {
    if (a->used + b->used > MODEL_WORDS) {
        _test_print_text("  the model's big integer is too small\n");
        lc_kernel_exit(3);
    }
    for (size_t i = 0; i < a->used + b->used; i++) out->word[i] = 0;
    for (size_t i = 0; i < a->used; i++) {
        uint64_t carry = 0;
        for (size_t j = 0; j < b->used; j++) {
            u128 p = (u128)a->word[i] * b->word[j] + out->word[i + j] + carry;
            out->word[i + j] = (uint64_t)p;
            carry = (uint64_t)(p >> 64);
        }
        out->word[i + b->used] = carry;
    }
    out->used = a->used + b->used;
    while (out->used > 0 && out->word[out->used - 1] == 0) out->used--;
}

/* a = a + 1 and a = a - 1, for a > 0. */
static void model_add_one(model_big *a) {
    size_t i = 0;
    for (; i < a->used && ++a->word[i] == 0; i++) {}
    if (i == a->used) a->word[a->used++] = 1;
}

static void model_subtract_one(model_big *a) {
    for (size_t i = 0; i < a->used && a->word[i]-- == 0; i++) {}
    while (a->used > 0 && a->word[a->used - 1] == 0) a->used--;
}

/* 2^n. */
static void model_power_of_two(model_big *a, size_t n) {
    model_set(a, 1);
    model_shift_left(a, n);
}

/*
 * For q >= 0 the entry is the first 128 bits of 5^q, truncated. For q < 0
 * it is c = floor(2^b / 5^-q) + 1, cut to its first 128 bits by t of them:
 * T = floor(c / 2^t), which holds when (T * 2^t - 1) * 5^-q <= 2^b <
 * ((T + 1) * 2^t - 1) * 5^-q, with z the bits of 5^-q: b = z + 127 and t =
 * 0 for q >= -27, and below, b = 2z + 128 and t = z + 1.
 */
static void test_powers_of_five_are_eisel_lemires(void) {
    static model_big power, entry, x, product, two_b;
    size_t wrong = 0;
    model_set(&power, 1);
    for (int q = 0; q <= 308; q++) {
        const uint64_t *e = lc_parse_powers_of_five[q + 342];
        size_t length = model_bit_length(&power);
        x = power;
        if (length < 128) model_shift_left(&x, 128 - length);
        size_t low = length < 128 ? 0 : length - 128;
        if (model_bits_at(&x, low + 64) != e[0] || model_bits_at(&x, low) != e[1]) wrong++;
        model_multiply_add(&power, 5, 0);
    }
    model_set(&power, 1);
    for (int n = 1; n <= 342; n++) {
        model_multiply_add(&power, 5, 0);
        const uint64_t *e = lc_parse_powers_of_five[342 - n];
        size_t z = model_bit_length(&power);
        size_t b = n <= 27 ? z + 127 : 2 * z + 128, t = n <= 27 ? 0 : z + 1;
        if ((e[0] >> 63) == 0) wrong++;
        entry.used = 2;
        entry.word[0] = e[1];
        entry.word[1] = e[0];
        model_power_of_two(&two_b, b);
        /* (T * 2^t - 1) * 5^n <= 2^b */
        x = entry;
        model_shift_left(&x, t);
        model_subtract_one(&x);
        model_multiply(&product, &x, &power);
        if (model_compare(&product, &two_b) > 0) wrong++;
        /* ((T + 1) * 2^t - 1) * 5^n > 2^b */
        x = entry;
        model_add_one(&x);
        model_shift_left(&x, t);
        model_subtract_one(&x);
        model_multiply(&product, &x, &power);
        if (model_compare(&product, &two_b) <= 0) wrong++;
    }
    TEST_ASSERT_EQ(wrong, (size_t)0);
}

/* ===== Text and length ===== */

/* Each reads its length and no further: what comes after is no part of
 * the text, a NUL or not. */
static void test_each_stops_at_its_length(void) {
    TEST_ASSERT(int64_gives("123x", 3, INT64_MIN, INT64_MAX, 0, 123));
    TEST_ASSERT(int64_gives("123", 2, INT64_MIN, INT64_MAX, 0, 12));
    TEST_ASSERT(int64_gives("-9223372036854775808", 19, INT64_MIN, INT64_MAX, 0, -922337203685477580));
    TEST_ASSERT(int64_gives("-1", 1, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(int64_gives("7", 0, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(uint64_gives("184467440737095516150", 20, 0, UINT64_MAX, 0, UINT64_MAX));
    TEST_ASSERT(uint64_gives("42\n", 2, 0, UINT64_MAX, 0, 42));
    TEST_ASSERT(duration_gives("2sx", 2, INT64_MIN, INT64_MAX, 0, 2000));
    TEST_ASSERT(duration_gives("1ms", 2, INT64_MIN, INT64_MAX, 0, 60000));
    TEST_ASSERT(duration_gives("1.5s", 3, INT64_MIN, INT64_MAX, 0, 1500));
    TEST_ASSERT(duration_gives("1.5s", 2, INT64_MIN, INT64_MAX, LC_ERR_INVAL, 0));
    TEST_ASSERT(!has_control("abc\n", 3));
    TEST_ASSERT(!has_control("a\0", 1));
    TEST_ASSERT(has_control("a\0", 2));
}

/* The guard of every call above: a read of its first byte kills. */
static void test_the_guard_page_cannot_be_read(void) {
    /* The death leaves no core: not dumpable, for the kernel whatever
     * RLIMIT_CORE and kernel.core_pattern say, and an RLIMIT_CORE of 0, for
     * qemu-user, which writes a core of its own for the guest and heeds
     * only that. */
    uint64_t none[2] = { 0, 0 };    /* struct rlimit */
    (void)lc_syscall4(SYS_prlimit64, 0, RLIMIT_CORE, (int64_t)none, 0);
    (void)lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    TEST_EXPECT_SIGNAL(LC_SIGSEGV);
    volatile char c = *(volatile const char *)guard;
    (void)c;
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    if (!map_guarded_area()) {
        _test_print_text("cannot map the guarded area\n");
        return 1;
    }

    TEST_RUN(test_int64_reads_decimal);
    TEST_RUN(test_int64_min_and_max_and_one_past_each);
    TEST_RUN(test_int64_refuses_leading_zeros);
    TEST_RUN(test_int64_refuses_empty_text);
    TEST_RUN(test_int64_refuses_plus);
    TEST_RUN(test_int64_refuses_minus_zero);
    TEST_RUN(test_int64_refuses_any_other_text);
    TEST_RUN(test_int64_range);
    TEST_RUN(test_int64_range_of_one_value);
    TEST_RUN(test_int64_refuses_min_above_max);

    TEST_RUN(test_uint64_reads_decimal);
    TEST_RUN(test_uint64_max_and_one_past);
    TEST_RUN(test_uint64_refuses_any_sign);
    TEST_RUN(test_uint64_refuses_leading_zeros_and_empty_text);
    TEST_RUN(test_uint64_range);

    TEST_RUN(test_integers_agree_with_the_model_on_short_texts);
    TEST_RUN(test_integers_agree_with_the_model_about_the_limits);

    TEST_RUN(test_duration_units);
    TEST_RUN(test_duration_bare_number_is_seconds);
    TEST_RUN(test_duration_fractions);
    TEST_RUN(test_duration_refuses_a_sign);
    TEST_RUN(test_duration_refuses_any_other_text);
    TEST_RUN(test_duration_overflows_in_its_unit);
    TEST_RUN(test_duration_range);
    TEST_RUN(test_durations_agree_with_the_model_on_short_texts);
    TEST_RUN(test_durations_agree_with_the_model_about_the_limits);

    TEST_RUN(test_f64_hard_cases);
    TEST_RUN(test_f32_hard_cases);
    TEST_RUN(test_floats_read_json_numbers);
    TEST_RUN(test_floats_refuse_a_plus_and_a_bare_point);
    TEST_RUN(test_floats_refuse_leading_zeros);
    TEST_RUN(test_floats_refuse_a_bad_exponent);
    TEST_RUN(test_floats_refuse_inf_nan_hex_and_suffixes);
    TEST_RUN(test_floats_refuse_any_other_text);
    TEST_RUN(test_floats_refuse_null);
    TEST_RUN(test_floats_check_the_form_before_the_value);
    TEST_RUN(test_floats_keep_the_sign_of_zero);
    TEST_RUN(test_floats_overflow_is_an_error_and_underflow_is_not);
    TEST_RUN(test_floats_stop_at_their_length);
    TEST_RUN(test_floats_round_to_nearest_in_every_mode);
    TEST_RUN(test_floats_agree_with_the_model_on_short_texts);
    TEST_RUN(test_floats_agree_with_the_model_about_the_limits);
    TEST_RUN(test_floats_agree_with_the_model_on_halfway_points);
    TEST_RUN(test_powers_of_five_are_eisel_lemires);

    TEST_RUN(test_has_control_every_byte);
    TEST_RUN(test_has_control_tab_newline_and_nul);

    TEST_RUN(test_each_stops_at_its_length);
    TEST_RUN(test_the_guard_page_cannot_be_read);
    return test_main();
}
