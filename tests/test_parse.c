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
 * Beside the cases written out, two models check the functions on many
 * texts: every text of up to five bytes of a small alphabet, and numbers
 * generated about each limit. The models read the grammar of parse.h
 * another way than src/parse.c does, and work out values by comparing
 * decimal text, for the integers, and in 128 bits, for the durations.
 *
 * test_index runs each function under a seccomp filter that allows no
 * system call, with the program's data read-only and no thread pointer:
 * that they make none and touch no state is checked there.
 */

#include "test.h"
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
    /* lightbox's: above 0, and at most 365 days. */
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

/* As lightbox's has_control_chars: tab and newline count, and so does a
 * NUL, which text with a length can hold. */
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

    TEST_RUN(test_has_control_every_byte);
    TEST_RUN(test_has_control_tab_newline_and_nul);

    TEST_RUN(test_each_stops_at_its_length);
    TEST_RUN(test_the_guard_page_cannot_be_read);
    return test_main();
}
