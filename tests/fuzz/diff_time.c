/*
 * diff_time — lightc's calendar conversions against glibc's.
 *
 * The input is a list of up to 256 operations, each one of:
 *
 *   FROM_UNIX  lc_time_from_unix of a time the input chooses, against
 *              gmtime_r: the year, month, day, hour, minute, second, day
 *              of the week and day of the year. Then lc_time_to_unix of
 *              what it gave, which must be the time again, and the four
 *              formatters, lc_time_format, _format_date, _format_time and
 *              _format_iso8601, into a buffer of a size the input chooses,
 *              against strftime's "%04Y-%m-%d %H:%M:%S" and the like: the
 *              first size - 1 bytes of the text and a NUL, and the text's
 *              whole length returned, as <lightc/time.h> says.
 *   TO_UNIX    lc_time_to_unix of a date and time whose fields are in the
 *              ranges lc_date_time gives them (month 1 to 12, day 1 to 31,
 *              hour 0 to 23, minute and second 0 to 59, and a second of 60
 *              too) and of any year, against timegm, which counts a day 31
 *              of a shorter month, or a second 60, on into the next as
 *              lightc's arithmetic does.
 *   WIDE       lc_time_to_unix of fields past those ranges, a month of 1
 *              to 12 and a day, hour, minute and second of either sign,
 *              against timegm, which normalizes them. The comments of
 *              lc_date_time give the ranges of what lc_time_from_unix
 *              fills in, and lc_time_to_unix's arithmetic is linear in the
 *              day, hour, minute and second, so past them the two agree
 *              as well, which a caller that adds hours to a date counts on.
 *
 * A time is compared only where both can give it: gmtime_r gives a year
 * that fits an int as tm_year, the year less 1900, and lightc's year is an
 * int32_t, so the times compared are those whose year is from
 * INT32_MIN + 1900 to INT32_MAX. Outside them lightc's year wraps, as
 * <lightc/time.h> allows, and the target only runs lc_time_from_unix there,
 * for ASan and UBSan.
 *
 * The differences from glibc it allows, each marked in the code with its
 * name:
 *
 *   YEAR-RANGE   deliberate: lc_date_time's year is an int32_t, as above.
 *   MONTH-RANGE  deliberate: lc_time_to_unix takes a month of 1 to 12;
 *                timegm normalizes any. The target gives 1 to 12.
 *
 * Defects of lightc it found and allows, by name, so the item that fixes
 * one deletes its allowance:
 *
 *   TIME-to-unix-overflow  lc_time_to_unix (src/time.c) computes
 *                hour * 3600 + minute * 60 + second in int, before it adds
 *                them to the days' seconds in int64_t, so fields far past
 *                their ranges overflow it, which is undefined behavior:
 *                an hour of 596524 or more, as UBSan reports. Until it is
 *                fixed, WIDE takes an hour below 2^18, a minute below 2^23
 *                and a second below 2^28 in magnitude, whose sum fits.
 *
 * Input, read with tests/fuzz/fuzz.h: operations until the input ends,
 * each a byte whose value modulo 3 is its kind, then its arguments, as
 * take_time and the cases of LLVMFuzzerTestOneInput read them.
 * tests/fuzz/seeds.sh writes inputs of this form.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <lightc/time.h>

#include "fuzz.h"

#define TARGET "diff_time"

/* The allowances of defects: the item that fixes one sets it to 0 and
 * then deletes it. */
#define ALLOW_TIME_TO_UNIX_OVERFLOW 1   /* TIME-to-unix-overflow */

#define MAX_OPS 256
#define MAX_BUFFER 40

enum kind { TIME_FROM_UNIX, TIME_TO_UNIX, TIME_WIDE, TIME_KINDS };

/* A time: 64 bits of the input shifted right by 0 to 63, so that times
 * near the epoch come as easily as times far from it. */
static int64_t take_time(fuzz_input *in) {
    unsigned shift = fuzz_take_u8(in) % 64;
    return (int64_t)fuzz_take_u64(in) >> shift;
}

static void print_date(const char *label, const lc_date_time *dt) {
    fprintf(stderr, "  %s: %" PRId32 "-%" PRId32 "-%" PRId32 " %" PRId32 ":%" PRId32 ":%" PRId32
            " day_of_week %" PRId32 " day_of_year %" PRId32 "\n", label,
            dt->year, dt->month, dt->day, dt->hour, dt->minute, dt->second,
            dt->day_of_week, dt->day_of_year);
}

/* glibc's broken-down time as an lc_date_time, when its year fits one
 * (YEAR-RANGE). */
static bool date_of_tm(const struct tm *tm, lc_date_time *dt) {
    int64_t year = (int64_t)tm->tm_year + 1900;
    if (year < INT32_MIN || year > INT32_MAX) return false;
    *dt = (lc_date_time){
        .year = (int32_t)year, .month = tm->tm_mon + 1, .day = tm->tm_mday,
        .hour = tm->tm_hour, .minute = tm->tm_min, .second = tm->tm_sec,
        .day_of_week = tm->tm_wday, .day_of_year = tm->tm_yday,
    };
    return true;
}

typedef size_t (*formatter)(const lc_date_time *, char *, size_t);

/* Check a formatter against strftime's text of the same date into a
 * buffer of size bytes, allocated at that size. */
static void check_format(const char *name, formatter format, const char *pattern,
                         const lc_date_time *dt, const struct tm *tm, size_t size) {
    char expected[128];
    size_t length = strftime(expected, sizeof expected, pattern, tm);
    if (length == 0) fuzz_fail(TARGET, "strftime gave nothing for %s", pattern);
    char *buffer = malloc(size > 0 ? size : 1);
    if (buffer == NULL) abort();
    /* The formatters take a buffer that is not NULL, of any size: a size
     * of 0 must write nothing, which a buffer of 1 byte, filled, shows. */
    buffer[0] = 'x';
    size_t got = format(dt, buffer, size);
    size_t kept = size > 0 ? (length < size - 1 ? length : size - 1) : 0;
    bool ok = got == length &&
              (size == 0 ? buffer[0] == 'x' : memcmp(buffer, expected, kept) == 0 && buffer[kept] == '\0');
    if (!ok) {
        fuzz_report(TARGET, "%s into %zu bytes differs from strftime's \"%s\"", name, size, pattern);
        print_date("date", dt);
        fprintf(stderr, "  lightc returned %zu, strftime's text is %zu bytes\n", got, length);
        fuzz_print_bytes("lightc", buffer, size > 0 ? strnlen(buffer, size) : 0);
        fuzz_print_bytes("glibc", expected, kept);
        fuzz_abort();
    }
    free(buffer);
}

static void from_unix(fuzz_input *in) {
    int64_t t = take_time(in);
    size_t size = (size_t)fuzz_take_upto(in, MAX_BUFFER);
    lc_date_time dt = lc_time_from_unix(t);

    time_t glibc_time = (time_t)t;
    struct tm tm;
    lc_date_time expected;
    if (gmtime_r(&glibc_time, &tm) == NULL || !date_of_tm(&tm, &expected)) return;   /* YEAR-RANGE */
    if (memcmp(&dt, &expected, sizeof dt) != 0) {
        fuzz_report(TARGET, "lc_time_from_unix(%" PRId64 ") differs from gmtime_r", t);
        print_date("lightc", &dt);
        print_date("glibc", &expected);
        fuzz_abort();
    }
    int64_t back = lc_time_to_unix(&dt);
    if (back != t)
        fuzz_fail(TARGET, "lc_time_to_unix(lc_time_from_unix(%" PRId64 ")) is %" PRId64, t, back);

    const char *year = dt.year < 0 ? "%05Y" : "%04Y";
    char pattern[64];
    snprintf(pattern, sizeof pattern, "%s-%%m-%%d %%H:%%M:%%S", year);
    check_format("lc_time_format", lc_time_format, pattern, &dt, &tm, size);
    snprintf(pattern, sizeof pattern, "%s-%%m-%%d", year);
    check_format("lc_time_format_date", lc_time_format_date, pattern, &dt, &tm, size);
    check_format("lc_time_format_time", lc_time_format_time, "%H:%M:%S", &dt, &tm, size);
    snprintf(pattern, sizeof pattern, "%s-%%m-%%dT%%H:%%M:%%SZ", year);
    check_format("lc_time_format_iso8601", lc_time_format_iso8601, pattern, &dt, &tm, size);
}

/* lc_time_to_unix of dt against timegm of the same fields. */
static void compare_to_unix(const char *kind, const lc_date_time *dt) {
    if ((int64_t)dt->year - 1900 < INT_MIN) return;   /* YEAR-RANGE */
    struct tm tm = {
        .tm_year = (int)((int64_t)dt->year - 1900), .tm_mon = dt->month - 1, .tm_mday = dt->day,
        .tm_hour = dt->hour, .tm_min = dt->minute, .tm_sec = dt->second,
    };
    errno = 0;
    time_t expected = timegm(&tm);
    if (expected == (time_t)-1 && errno != 0) return;   /* past glibc's range */
    int64_t got = lc_time_to_unix(dt);
    if (got != (int64_t)expected) {
        fuzz_report(TARGET, "%s: lc_time_to_unix gave %" PRId64 ", timegm %" PRId64, kind, got, (int64_t)expected);
        print_date("fields", dt);
        fuzz_abort();
    }
}

/* A number from -bound to bound. */
static int32_t take_signed(fuzz_input *in, int64_t bound) {
    return (int32_t)((int64_t)fuzz_take_upto(in, (uint64_t)(2 * bound)) - bound);
}

static void to_unix(fuzz_input *in) {
    /* MONTH-RANGE: a month of 1 to 12; the other fields in their ranges,
     * a day of 31 and a second of 60 among them. */
    lc_date_time dt = {
        .year = (int32_t)fuzz_take_u32(in),
        .month = 1 + (int32_t)fuzz_take_upto(in, 11),
        .day = 1 + (int32_t)fuzz_take_upto(in, 30),
        .hour = (int32_t)fuzz_take_upto(in, 23),
        .minute = (int32_t)fuzz_take_upto(in, 59),
        .second = (int32_t)fuzz_take_upto(in, 60),
    };
    compare_to_unix("TO_UNIX", &dt);
}

static void wide(fuzz_input *in) {
    lc_date_time dt = {
        .year = (int32_t)fuzz_take_u32(in),
        .month = 1 + (int32_t)fuzz_take_upto(in, 11),   /* MONTH-RANGE */
        .day = (int32_t)fuzz_take_u32(in),
    };
#if ALLOW_TIME_TO_UNIX_OVERFLOW
    /* TIME-to-unix-overflow: fields whose int32_t sum cannot overflow. */
    dt.hour = take_signed(in, (1 << 18) - 1);
    dt.minute = take_signed(in, (1 << 23) - 1);
    dt.second = take_signed(in, (1 << 28) - 1);
#else
    dt.hour = (int32_t)fuzz_take_u32(in);
    dt.minute = (int32_t)fuzz_take_u32(in);
    dt.second = (int32_t)fuzz_take_u32(in);
#endif
    compare_to_unix("WIDE", &dt);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_input in = fuzz_input_of(data, size);
    for (size_t i = 0; i < MAX_OPS && !fuzz_is_done(&in); i++) {
        switch ((enum kind)(fuzz_take_u8(&in) % TIME_KINDS)) {
        case TIME_FROM_UNIX: from_unix(&in); break;
        case TIME_TO_UNIX: to_unix(&in); break;
        case TIME_WIDE: wide(&in); break;
        case TIME_KINDS: break;
        }
    }
    return 0;
}
