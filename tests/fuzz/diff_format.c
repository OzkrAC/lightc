/*
 * diff_format — lc_format against glibc's snprintf, in the C locale.
 *
 * The input is a buffer size and a list of up to 64 operations. Each is a
 * conversion lc_format and printf both have, and the input chooses it, its
 * flags (a pad of zeros or spaces, left or right), its width, its
 * precision and its value:
 *
 *   lc_format_add_signed, _unsigned          %PRId64, %PRIu64
 *   lc_format_add_hex, _hex_raw              0x%PRIx64, %PRIx64
 *   lc_format_add_binary                     0b%b (glibc 2.35 and later)
 *   lc_format_add_byte_hex                   %02x
 *   lc_format_add_pointer                    %p
 *   lc_format_add_bool                       %s of "true" or "false"
 *   lc_format_add_unsigned_padded            %*PRIu64, %0*PRIu64
 *   lc_format_add_signed_padded              %*PRId64, %0*PRId64
 *   lc_format_add_hex_padded                 %0*PRIx64
 *   lc_format_add_string_left, _right        %-*.*s, %*.*s
 *   lc_format_add_string, _text              %.*s, %s
 *   lc_format_add_char, _newline             %c, \n
 *   lc_format_add_double                     %f
 *   lc_format_add_double_precision           %.*f, precision 0 to 39
 *
 * Three runs must give snprintf's text, the operations' texts one after
 * another:
 *
 *   1. lc_format into a buffer of exactly the text's size and its NUL: the
 *      same bytes and length, no overflow, and the NUL after them;
 *   2. lc_format into a buffer of the input's size, 0 to 1023 bytes: the
 *      first size - 1 bytes of the text and a NUL, as snprintf leaves them,
 *      lc_format_finish's return the whole length, as snprintf's is, and
 *      lc_format_length and lc_format_has_overflow what that says;
 *   3. LC_FORMAT's function, lc_format_args, into a buffer of that size,
 *      with the operations that have a kind of lc_format_arg: its .value
 *      and .error as <lightc/format.h> gives them.
 *
 * Every buffer is allocated at its exact size, so ASan stops a write past
 * it. On a difference the target prints the first operation whose text
 * differs, with lightc's text and glibc's, and aborts.
 *
 * The differences from glibc it allows, each marked in the code with its
 * name:
 *
 *   NAN-SIGN       deliberate: lightc prints every NaN as "nan", as
 *                  <lightc/format.h> says, and glibc a NaN whose sign bit
 *                  is set as "-nan". The oracle is given the NaN without
 *                  its sign.
 *   POINTER-NULL   deliberate: lightc prints a NULL pointer as "0x0", and
 *                  glibc's %p as "(nil)". The oracle is "0x0".
 *   STRING-NUL     deliberate: lightc copies a NUL byte of a string of
 *                  known length as any other byte, and printf's %.*s stops
 *                  at it. The target puts no NUL in a string: it gives 1
 *                  in its place.
 *   PAD-CHAR       deliberate: lightc pads with any character, printf with
 *                  spaces, or zeros for a number. The target pads numbers
 *                  with ' ' or '0' and strings with ' '.
 *   WIDTH          deliberate: lightc takes a uint32_t width, printf an
 *                  int. The target takes widths up to 1024.
 *   BINARY-GLIBC   glibc before 2.35 has no %b: the target compares
 *                  lc_format_add_binary only where snprintf prints it.
 *
 * Known defects of lightc it allows, by their ids, so the item that
 * fixes one deletes its allowance:
 *
 *   FMT-frac-digits  lc_format_add_double_precision prints at most 18
 *                    digits after the point, but for a negative zero,
 *                    which it prints whole; C.3 closes it. Until then the
 *                    oracle of a precision above 18 is snprintf's "%.18f"
 *                    when lightc's text is that, and snprintf's own text
 *                    otherwise, so a fix passes too.
 *
 * Input, read with tests/fuzz/fuzz.h: 2 bytes, the size of the buffers of
 * runs 2 and 3, modulo 1024; then operations until the input ends, each a
 * byte whose value modulo FORMAT_KINDS is its kind, then its arguments, as
 * take_op reads them. tests/fuzz/seeds.sh writes inputs of this form.
 */
#define _GNU_SOURCE
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lightc/format.h>

#include "fuzz.h"

#define TARGET "diff_format"

/* The allowances of known defects: the item that fixes one sets it to 0
 * and then deletes it. */
#define ALLOW_FMT_FRAC_DIGITS 1   /* FMT-frac-digits, closed by C.3 */

#define MAX_OPS 64
#define MAX_WIDTH 1024
#define MAX_PRECISION 39
#define MAX_STRING 64
/* An operation's text is at most a width of 1024, or 309 digits of a
 * double, a point and 39 more: 4096 bytes hold any. */
#define OP_TEXT_MAX 4096

enum kind {
    FORMAT_SIGNED,
    FORMAT_UNSIGNED,
    FORMAT_HEX,
    FORMAT_HEX_RAW,
    FORMAT_BINARY,
    FORMAT_BYTE_HEX,
    FORMAT_POINTER,
    FORMAT_BOOL,
    FORMAT_UNSIGNED_PADDED,
    FORMAT_SIGNED_PADDED,
    FORMAT_HEX_PADDED,
    FORMAT_STRING_LEFT,
    FORMAT_STRING_RIGHT,
    FORMAT_STRING,
    FORMAT_TEXT,
    FORMAT_CHAR,
    FORMAT_DOUBLE,
    FORMAT_DOUBLE_PRECISION,
    FORMAT_NEWLINE,
    FORMAT_KINDS
};

static const char *const kind_names[FORMAT_KINDS] = {
    "lc_format_add_signed", "lc_format_add_unsigned", "lc_format_add_hex",
    "lc_format_add_hex_raw", "lc_format_add_binary", "lc_format_add_byte_hex",
    "lc_format_add_pointer", "lc_format_add_bool",
    "lc_format_add_unsigned_padded", "lc_format_add_signed_padded",
    "lc_format_add_hex_padded", "lc_format_add_string_left",
    "lc_format_add_string_right", "lc_format_add_string",
    "lc_format_add_text", "lc_format_add_char", "lc_format_add_double",
    "lc_format_add_double_precision", "lc_format_add_newline",
};

typedef struct {
    enum kind kind;
    uint64_t value;          /* an integer's bits, a char, a bool */
    double number;           /* a double */
    uint32_t width;
    uint32_t precision;
    char pad;                /* ' ' or '0' */
    char text[MAX_STRING + 1];
    size_t length;
} op;

/* Whether this glibc's snprintf has %b (BINARY-GLIBC). */
static bool glibc_has_binary;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    char probe[8];
    /* A format held in a variable, so a compiler that does not know %b
     * has nothing to warn about. */
    const char *binary = "%" "b";
    glibc_has_binary = snprintf(probe, sizeof probe, binary, 5u) == 3 && strcmp(probe, "101") == 0;
    return 0;
}

/* An integer of 0 to 8 bytes of the input, as spec says: its low bits
 * modulo 9 are the count, so small values are as easy to reach as large
 * ones, and bit 4 makes it negative, the bytes sign-extended. */
static uint64_t take_integer(fuzz_input *in) {
    uint8_t spec = fuzz_take_u8(in);
    size_t bytes = (spec & 0x0f) % 9;
    uint64_t value = fuzz_take_bits(in, bytes);
    if ((spec & 0x10) && bytes < 8) value |= ~(uint64_t)0 << (8 * bytes);
    return value;
}

/* A double: its 64 bits, so every value, the subnormals, infinities and
 * NaNs with each payload among them; or an integer over a power of two,
 * an exact binary fraction, which makes the ties of rounding easy to
 * reach. */
static double take_double(fuzz_input *in) {
    uint8_t spec = fuzz_take_u8(in);
    if (spec & 1) {
        int64_t whole = (int64_t)take_integer(in);
        return ldexp((double)whole, -(int)(spec >> 1) % 70);
    }
    uint64_t bits = fuzz_take_u64(in);
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static void take_string(fuzz_input *in, op *o) {
    size_t got;
    const uint8_t *bytes = fuzz_take_bytes(in, fuzz_take_upto(in, MAX_STRING), &got);
    for (size_t i = 0; i < got; i++) {
        /* STRING-NUL, deliberate: no NUL in a string. */
        o->text[i] = bytes[i] != 0 ? (char)bytes[i] : 1;
    }
    o->text[got] = '\0';
    o->length = got;
}

static void take_op(fuzz_input *in, op *o) {
    memset(o, 0, sizeof *o);
    o->kind = (enum kind)(fuzz_take_u8(in) % FORMAT_KINDS);
    /* PAD-CHAR and WIDTH, deliberate: a pad of ' ' or '0', a width to 1024. */
    switch (o->kind) {
    case FORMAT_UNSIGNED_PADDED:
    case FORMAT_SIGNED_PADDED:
        o->pad = fuzz_take_u8(in) & 1 ? '0' : ' ';
        o->width = (uint32_t)fuzz_take_upto(in, MAX_WIDTH);
        o->value = take_integer(in);
        break;
    case FORMAT_HEX_PADDED:
        o->width = (uint32_t)fuzz_take_upto(in, MAX_WIDTH);
        o->value = take_integer(in);
        break;
    case FORMAT_STRING_LEFT:
    case FORMAT_STRING_RIGHT:
        o->pad = ' ';
        o->width = (uint32_t)fuzz_take_upto(in, MAX_WIDTH);
        take_string(in, o);
        break;
    case FORMAT_STRING:
    case FORMAT_TEXT:
        take_string(in, o);
        break;
    case FORMAT_DOUBLE:
        o->number = take_double(in);
        break;
    case FORMAT_DOUBLE_PRECISION:
        o->precision = (uint32_t)fuzz_take_upto(in, MAX_PRECISION);
        o->number = take_double(in);
        break;
    case FORMAT_NEWLINE:
        break;
    default:
        o->value = take_integer(in);
        break;
    }
}

/* Add the operation to fmt, as lightc does it. */
static void lightc_add(lc_format *fmt, const op *o) {
    switch (o->kind) {
    case FORMAT_SIGNED: lc_format_add_signed(fmt, (int64_t)o->value); break;
    case FORMAT_UNSIGNED: lc_format_add_unsigned(fmt, o->value); break;
    case FORMAT_HEX: lc_format_add_hex(fmt, o->value); break;
    case FORMAT_HEX_RAW: lc_format_add_hex_raw(fmt, o->value); break;
    case FORMAT_BINARY: lc_format_add_binary(fmt, o->value); break;
    case FORMAT_BYTE_HEX: lc_format_add_byte_hex(fmt, (uint8_t)o->value); break;
    case FORMAT_POINTER: lc_format_add_pointer(fmt, (const void *)(uintptr_t)o->value); break;
    case FORMAT_BOOL: lc_format_add_bool(fmt, o->value & 1); break;
    case FORMAT_UNSIGNED_PADDED: lc_format_add_unsigned_padded(fmt, o->value, o->width, o->pad); break;
    case FORMAT_SIGNED_PADDED: lc_format_add_signed_padded(fmt, (int64_t)o->value, o->width, o->pad); break;
    case FORMAT_HEX_PADDED: lc_format_add_hex_padded(fmt, o->value, o->width); break;
    case FORMAT_STRING_LEFT: lc_format_add_string_left(fmt, o->text, o->length, o->width, o->pad); break;
    case FORMAT_STRING_RIGHT: lc_format_add_string_right(fmt, o->text, o->length, o->width, o->pad); break;
    case FORMAT_STRING: lc_format_add_string(fmt, o->text, o->length); break;
    case FORMAT_TEXT: lc_format_add_text(fmt, o->text); break;
    case FORMAT_CHAR: lc_format_add_char(fmt, (char)o->value); break;
    case FORMAT_DOUBLE: lc_format_add_double(fmt, o->number); break;
    case FORMAT_DOUBLE_PRECISION: lc_format_add_double_precision(fmt, o->number, o->precision); break;
    case FORMAT_NEWLINE: lc_format_add_newline(fmt); break;
    case FORMAT_KINDS: break;
    }
}

/* NAN-SIGN, deliberate: the oracle prints a NaN without its sign. */
static double unsigned_nan(double value) {
    return isnan(value) ? fabs(value) : value;
}

/* Write glibc's text of the operation to out, of OP_TEXT_MAX bytes, and
 * return its length, or -1 when the oracle has no text for it, as for %b
 * on a glibc without it. */
static int glibc_text(const op *o, char *out) {
    int n = -1;
    switch (o->kind) {
    case FORMAT_SIGNED: n = snprintf(out, OP_TEXT_MAX, "%" PRId64, (int64_t)o->value); break;
    case FORMAT_UNSIGNED: n = snprintf(out, OP_TEXT_MAX, "%" PRIu64, o->value); break;
    case FORMAT_HEX: n = snprintf(out, OP_TEXT_MAX, "0x%" PRIx64, o->value); break;
    case FORMAT_HEX_RAW: n = snprintf(out, OP_TEXT_MAX, "%" PRIx64, o->value); break;
    case FORMAT_BINARY: {
        /* BINARY-GLIBC: %b only where this glibc has it. */
        if (!glibc_has_binary) return -1;
        const char *binary = "0b%" "l" "b";
        n = snprintf(out, OP_TEXT_MAX, binary, (unsigned long)o->value);
        break;
    }
    case FORMAT_BYTE_HEX: n = snprintf(out, OP_TEXT_MAX, "%02x", (unsigned)(uint8_t)o->value); break;
    case FORMAT_POINTER:
        /* POINTER-NULL, deliberate: "0x0", where %p gives "(nil)". */
        if (o->value == 0) n = snprintf(out, OP_TEXT_MAX, "0x0");
        else n = snprintf(out, OP_TEXT_MAX, "%p", (void *)(uintptr_t)o->value);
        break;
    case FORMAT_BOOL: n = snprintf(out, OP_TEXT_MAX, "%s", o->value & 1 ? "true" : "false"); break;
    case FORMAT_UNSIGNED_PADDED:
        n = o->pad == '0' ? snprintf(out, OP_TEXT_MAX, "%0*" PRIu64, (int)o->width, o->value)
                          : snprintf(out, OP_TEXT_MAX, "%*" PRIu64, (int)o->width, o->value);
        break;
    case FORMAT_SIGNED_PADDED:
        n = o->pad == '0' ? snprintf(out, OP_TEXT_MAX, "%0*" PRId64, (int)o->width, (int64_t)o->value)
                          : snprintf(out, OP_TEXT_MAX, "%*" PRId64, (int)o->width, (int64_t)o->value);
        break;
    case FORMAT_HEX_PADDED: n = snprintf(out, OP_TEXT_MAX, "%0*" PRIx64, (int)o->width, o->value); break;
    case FORMAT_STRING_LEFT:
        n = snprintf(out, OP_TEXT_MAX, "%-*.*s", (int)o->width, (int)o->length, o->text);
        break;
    case FORMAT_STRING_RIGHT:
        n = snprintf(out, OP_TEXT_MAX, "%*.*s", (int)o->width, (int)o->length, o->text);
        break;
    case FORMAT_STRING: n = snprintf(out, OP_TEXT_MAX, "%.*s", (int)o->length, o->text); break;
    case FORMAT_TEXT: n = snprintf(out, OP_TEXT_MAX, "%s", o->text); break;
    case FORMAT_CHAR: n = snprintf(out, OP_TEXT_MAX, "%c", (char)o->value); break;
    case FORMAT_DOUBLE: n = snprintf(out, OP_TEXT_MAX, "%f", unsigned_nan(o->number)); break;
    case FORMAT_DOUBLE_PRECISION:
        n = snprintf(out, OP_TEXT_MAX, "%.*f", (int)o->precision, unsigned_nan(o->number));
#if ALLOW_FMT_FRAC_DIGITS
        /* FMT-frac-digits: lightc's text at a precision above 18 may be
         * that of 18 digits after the point. */
        if (o->precision > 18) {
            static char lightc[OP_TEXT_MAX], short_text[OP_TEXT_MAX];
            lc_format fmt = lc_format_start(lightc, sizeof lightc);
            lightc_add(&fmt, o);
            size_t lightc_length = lc_format_finish(&fmt);
            int short_length = snprintf(short_text, sizeof short_text, "%.18f", unsigned_nan(o->number));
            if (short_length >= 0 && lightc_length == (size_t)short_length &&
                memcmp(lightc, short_text, lightc_length) == 0) {
                memcpy(out, short_text, (size_t)short_length + 1);
                n = short_length;
            }
        }
#endif
        break;
    case FORMAT_NEWLINE: n = snprintf(out, OP_TEXT_MAX, "\n"); break;
    case FORMAT_KINDS: break;
    }
    if (n < 0 || n >= OP_TEXT_MAX) fuzz_fail(TARGET, "snprintf gave %d for %s", n, kind_names[o->kind]);
    return n;
}

/* The operation's lc_format_arg, when it has one with the same text. */
static bool lightc_arg(const op *o, lc_format_arg *arg) {
    switch (o->kind) {
    case FORMAT_SIGNED: *arg = lc_format_arg_signed((int64_t)o->value); return true;
    case FORMAT_UNSIGNED: *arg = lc_format_arg_unsigned(o->value); return true;
    case FORMAT_POINTER: *arg = lc_format_arg_pointer((const void *)(uintptr_t)o->value); return true;
    case FORMAT_BOOL: *arg = lc_format_arg_bool(o->value & 1); return true;
    case FORMAT_TEXT: *arg = lc_format_arg_text(o->text); return true;
    case FORMAT_CHAR: *arg = lc_format_arg_char((char)o->value); return true;
    case FORMAT_DOUBLE: *arg = lc_format_arg_double(o->number); return true;
    default: return false;
    }
}

static void print_op(size_t index, const op *o) {
    fprintf(stderr, "  operation %zu: %s", index, kind_names[o->kind]);
    switch (o->kind) {
    case FORMAT_DOUBLE:
    case FORMAT_DOUBLE_PRECISION: {
        uint64_t bits;
        memcpy(&bits, &o->number, sizeof bits);
        fprintf(stderr, " value %a (bits 0x%016" PRIx64 ")", o->number, bits);
        break;
    }
    case FORMAT_STRING_LEFT:
    case FORMAT_STRING_RIGHT:
    case FORMAT_STRING:
    case FORMAT_TEXT:
        fprintf(stderr, " length %zu", o->length);
        break;
    default:
        fprintf(stderr, " value 0x%" PRIx64 " (%" PRId64 ")", o->value, (int64_t)o->value);
        break;
    }
    fprintf(stderr, " width %" PRIu32 " precision %" PRIu32 " pad '%c'\n", o->width, o->precision, o->pad ? o->pad : '-');
}

/* Find the first operation whose text alone differs from glibc's, print
 * it and both texts, and abort; or, when each is the same alone, say so. */
[[noreturn]]
static void report_difference(const char *run, const op *ops, size_t count) {
    fuzz_report(TARGET, "%s: lc_format's text differs from snprintf's", run);
    static char ours[OP_TEXT_MAX + 1], theirs[OP_TEXT_MAX];
    for (size_t i = 0; i < count; i++) {
        int n = glibc_text(&ops[i], theirs);
        if (n < 0) continue;
        lc_format fmt = lc_format_start(ours, sizeof ours);
        lightc_add(&fmt, &ops[i]);
        size_t length = lc_format_finish(&fmt);
        if (length != (size_t)n || memcmp(ours, theirs, (size_t)n) != 0) {
            print_op(i, &ops[i]);
            fuzz_print_bytes("lightc", ours, lc_format_length(&fmt));
            fuzz_print_bytes("glibc", theirs, (size_t)n);
            fuzz_abort();
        }
    }
    fprintf(stderr, "  each operation alone gives glibc's text: the difference is in how they join\n");
    fuzz_abort();
}

/* Check a run into a buffer of size bytes against the expected text:
 * the first size - 1 bytes and a NUL, as snprintf leaves them. */
static void check_cut(const char *run, const char *buffer, size_t size,
                      const char *expected, size_t expected_length,
                      const op *ops, size_t count) {
    if (size == 0) return;
    size_t kept = expected_length < size - 1 ? expected_length : size - 1;
    if (memcmp(buffer, expected, kept) != 0) report_difference(run, ops, count);
    if (buffer[kept] != '\0') fuzz_fail(TARGET, "%s: no NUL after the %zu bytes kept", run, kept);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_input in = fuzz_input_of(data, size);
    size_t cut_size = (size_t)fuzz_take_upto(&in, 1023);

    static op ops[MAX_OPS];
    size_t count = 0;
    while (!fuzz_is_done(&in) && count < MAX_OPS) take_op(&in, &ops[count++]);

    /* glibc's text of every operation the oracle has, one after another. */
    static char expected[MAX_OPS * OP_TEXT_MAX];
    size_t expected_length = 0;
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        int n = glibc_text(&ops[i], expected + expected_length);
        if (n < 0) continue;
        expected_length += (size_t)n;
        ops[kept++] = ops[i];
    }
    count = kept;

    /* 1. A buffer of the text's size and its NUL. */
    size_t whole_size = expected_length + 1;
    char *whole = malloc(whole_size);
    if (whole == NULL) abort();
    lc_format fmt = lc_format_start(whole, whole_size);
    for (size_t i = 0; i < count; i++) lightc_add(&fmt, &ops[i]);
    size_t length = lc_format_finish(&fmt);
    if (length != expected_length || memcmp(whole, expected, expected_length) != 0)
        report_difference("a buffer of the text's size", ops, count);
    if (whole[expected_length] != '\0')
        fuzz_fail(TARGET, "a buffer of the text's size: no NUL after the text");
    if (lc_format_has_overflow(&fmt) || lc_format_length(&fmt) != expected_length)
        fuzz_fail(TARGET, "a buffer of the text's size: overflow %d, length %zu of %zu",
                  lc_format_has_overflow(&fmt), lc_format_length(&fmt), expected_length);
    free(whole);

    /* 2. A buffer of the input's size, which can cut the text. Its bytes
     * are malloc's, and a size of 0 is a block of 0 bytes, so any write
     * to it is past its end. */
    size_t room = cut_size > 0 ? cut_size - 1 : 0;
    char *cut = malloc(cut_size);
    if (cut == NULL && cut_size > 0) abort();
    fmt = lc_format_start(cut, cut_size);
    for (size_t i = 0; i < count; i++) lightc_add(&fmt, &ops[i]);
    length = lc_format_finish(&fmt);
    if (length != expected_length)
        fuzz_fail(TARGET, "a buffer of %zu bytes: lc_format_finish gave %zu, snprintf %zu",
                  cut_size, length, expected_length);
    check_cut("a buffer of the input's size", cut, cut_size, expected, expected_length, ops, count);
    bool over = expected_length > room;
    if (lc_format_has_overflow(&fmt) != over || lc_format_length(&fmt) != (over ? room : expected_length))
        fuzz_fail(TARGET, "a buffer of %zu bytes: overflow %d, length %zu, for a text of %zu",
                  cut_size, lc_format_has_overflow(&fmt), lc_format_length(&fmt), expected_length);

    /* 3. lc_format_args with the operations that have an argument kind. */
    static lc_format_arg args[MAX_OPS + 1];
    static op arg_ops[MAX_OPS];
    static char arg_expected[MAX_OPS * OP_TEXT_MAX];
    size_t arg_count = 0, arg_length = 0;
    for (size_t i = 0; i < count; i++) {
        if (!lightc_arg(&ops[i], &args[arg_count])) continue;
        arg_length += (size_t)glibc_text(&ops[i], arg_expected + arg_length);
        arg_ops[arg_count++] = ops[i];
    }
    args[arg_count] = (lc_format_arg){ .kind = LC_FORMAT_ARG_END, .value = 0 };
    memset(cut, 0x55, cut_size);
    lc_result r = lc_format_args(cut, cut_size, args);
    size_t want_value = arg_length < room ? arg_length : room;
    int32_t want_error = arg_length >= cut_size ? LC_ERR_NAMETOOLONG : LC_OK;
    if (r.value != (int64_t)want_value || r.error != want_error)
        fuzz_fail(TARGET, "lc_format_args into %zu bytes: value %" PRId64 " error %d, for a text of %zu",
                  cut_size, r.value, r.error, arg_length);
    check_cut("lc_format_args", cut, cut_size, arg_expected, arg_length, arg_ops, arg_count);
    free(cut);
    return 0;
}
