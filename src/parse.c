/*
 * parse.c: numbers read from text. No system call, no state, no
 * allocation: each function reads text[0] to text[length - 1] and nothing
 * else, and checks the form of the whole text before it looks at a value.
 */

#include <lightc/parse.h>

/* A whole number read from text: its value, unless it overflowed. */
typedef struct {
    uint64_t value;     /* the number, when !overflow */
    bool     overflow;  /* more than UINT64_MAX */
} whole_number;

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/*
 * Reads the whole number at text[*at]: one or more digits, with no zero in
 * front of another digit. Moves *at past the digits, reading none past
 * length, and goes on past an overflow, so the caller still sees where the
 * digits end. False when there is no digit at *at, or a zero leads others.
 */
static bool read_whole(const char *text, size_t length, size_t *at, whole_number *n) {
    size_t start = *at, i = start;
    uint64_t value = 0;
    bool overflow = false;
    for (; i < length && is_digit(text[i]); i++) {
        uint64_t digit = (uint64_t)(text[i] - '0');
        if (__builtin_mul_overflow(value, (uint64_t)10, &value) ||
            __builtin_add_overflow(value, digit, &value))
            overflow = true;
    }
    if (i == start || (text[start] == '0' && i - start > 1)) return false;
    *at = i;
    n->value = value;
    n->overflow = overflow;
    return true;
}

lc_result lc_parse_uint64(const char *text, size_t length, uint64_t min, uint64_t max) {
    if (text == NULL || min > max) return lc_err(LC_ERR_INVAL);
    size_t at = 0;
    whole_number n;
    if (!read_whole(text, length, &at, &n) || at != length) return lc_err(LC_ERR_INVAL);
    if (n.overflow || n.value < min || n.value > max) return lc_err(LC_ERR_RANGE);
    return lc_ok((int64_t)n.value);
}

lc_result lc_parse_int64(const char *text, size_t length, int64_t min, int64_t max) {
    if (text == NULL || min > max) return lc_err(LC_ERR_INVAL);
    bool negative = length > 0 && text[0] == '-';
    size_t at = negative ? 1 : 0;
    whole_number n;
    if (!read_whole(text, length, &at, &n) || at != length) return lc_err(LC_ERR_INVAL);
    if (negative && n.value == 0 && !n.overflow) return lc_err(LC_ERR_INVAL);   /* "-0" */

    /* The magnitude of INT64_MIN is one more than INT64_MAX. */
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    if (n.overflow || n.value > limit) return lc_err(LC_ERR_RANGE);
    int64_t value = negative ? (int64_t)(0 - n.value) : (int64_t)n.value;
    if (value < min || value > max) return lc_err(LC_ERR_RANGE);
    return lc_ok(value);
}

/* The units of a duration, in milliseconds. */
#define MS_PER_SECOND ((uint64_t)1000)
#define MS_PER_MINUTE (60 * MS_PER_SECOND)
#define MS_PER_HOUR   (60 * MS_PER_MINUTE)
#define MS_PER_DAY    (24 * MS_PER_HOUR)

/* The unit that the `length` bytes at `unit` name, in ms, or 0 for none:
 * no unit at all is seconds. */
static uint64_t unit_ms(const char *unit, size_t length) {
    if (length == 0) return MS_PER_SECOND;
    if (length == 2) return unit[0] == 'm' && unit[1] == 's' ? 1 : 0;
    if (length != 1) return 0;
    switch (unit[0]) {
    case 's': return MS_PER_SECOND;
    case 'm': return MS_PER_MINUTE;
    case 'h': return MS_PER_HOUR;
    case 'd': return MS_PER_DAY;
    default:  return 0;
    }
}

lc_result lc_parse_duration_ms(const char *text, size_t length, int64_t min_ms, int64_t max_ms) {
    if (text == NULL || min_ms > max_ms) return lc_err(LC_ERR_INVAL);
    size_t at = 0;
    whole_number whole;
    if (!read_whole(text, length, &at, &whole)) return lc_err(LC_ERR_INVAL);

    /* A point and one to three digits: thousandths of the unit. */
    uint64_t thousandths = 0;
    bool has_fraction = at < length && text[at] == '.';
    if (has_fraction) {
        size_t first = ++at;
        for (; at < length && is_digit(text[at]); at++) {
            if (at - first == 3) return lc_err(LC_ERR_INVAL);
            thousandths = thousandths * 10 + (uint64_t)(text[at] - '0');
        }
        size_t digits = at - first;
        if (digits == 0) return lc_err(LC_ERR_INVAL);
        for (; digits < 3; digits++) thousandths *= 10;
    }

    uint64_t unit = unit_ms(text + at, length - at);
    if (unit == 0 || (has_fraction && unit == 1)) return lc_err(LC_ERR_INVAL);

    /* Every unit with a fraction is a whole number of seconds, so the
     * thousandths of it are a whole number of milliseconds. */
    uint64_t ms;
    if (whole.overflow || __builtin_mul_overflow(whole.value, unit, &ms) ||
        __builtin_add_overflow(ms, thousandths * (unit / 1000), &ms) || ms > (uint64_t)INT64_MAX)
        return lc_err(LC_ERR_RANGE);
    if ((int64_t)ms < min_ms || (int64_t)ms > max_ms) return lc_err(LC_ERR_RANGE);
    return lc_ok((int64_t)ms);
}
