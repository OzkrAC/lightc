#ifndef LIGHTC_FORMAT_H
#define LIGHTC_FORMAT_H

#include "types.h"

/*
 * Formatted text builder — type-safe alternative to printf.
 *
 * No format strings. No varargs. No mismatch bugs.
 * Just build formatted text into a buffer, then use it.
 *
 *   char buf[256];
 *   lc_format fmt = lc_format_start(buf, sizeof(buf));
 *   lc_format_add_text(&fmt, "request #");
 *   lc_format_add_unsigned(&fmt, 42);
 *   lc_format_add_text(&fmt, " took ");
 *   lc_format_add_unsigned_padded(&fmt, 7, 3, ' ');
 *   lc_format_add_text(&fmt, "ms\n");
 *   size_t len = lc_format_finish(&fmt);
 *   // buf = "request #42 took   7ms\n"
 */

typedef struct {
    char   *buffer;
    size_t  capacity;
    size_t  used;
    bool    overflow;
} lc_format;

/* --- Start / Finish --- */

/* Begin formatting into a buffer. */
[[gnu::const]]
lc_format lc_format_start(char *buffer, size_t capacity);

/* Null-terminate and return the length the text would have: after an
 * overflow, more than the buffer holds, as snprintf's return is. To write
 * or print the buffer, take lc_format_length's length, not this one, which
 * would read past the text. */
size_t lc_format_finish(lc_format *fmt);

/* Return the length of the text the buffer holds: at most its size less
 * the terminator's byte, and less than lc_format_finish's after an
 * overflow. It is the length to write or print. */
[[gnu::pure]]
size_t lc_format_length(const lc_format *fmt);

/* Did we run out of buffer space? */
[[gnu::pure]]
bool lc_format_has_overflow(const lc_format *fmt);

/* --- Add content --- */

/* Add a single character. */
[[gnu::hot]]
void lc_format_add_char(lc_format *fmt, char c);

/* Add a string with known length. */
[[gnu::hot, gnu::nonnull(1)]]
void lc_format_add_string(lc_format *fmt, const char *str, size_t length);

/* Add a null-terminated string (scans for length). */
[[gnu::nonnull(1)]]
void lc_format_add_text(lc_format *fmt, const char *str);

/* Add a newline. */
void lc_format_add_newline(lc_format *fmt);

/* Add N repetitions of a character. */
void lc_format_add_repeat(lc_format *fmt, char c, size_t count);

/* --- Numbers --- */

/* Add a signed decimal integer. */
[[gnu::hot]]
void lc_format_add_signed(lc_format *fmt, int64_t value);

/* Add an unsigned decimal integer. */
[[gnu::hot]]
void lc_format_add_unsigned(lc_format *fmt, uint64_t value);

/* Add an unsigned hex integer with 0x prefix. */
void lc_format_add_hex(lc_format *fmt, uint64_t value);

/* Add an unsigned hex integer with no prefix, lowercase. */
void lc_format_add_hex_raw(lc_format *fmt, uint64_t value);

/* Add an unsigned binary integer with 0b prefix. */
void lc_format_add_binary(lc_format *fmt, uint64_t value);

/* Add a single byte as two hex digits. */
void lc_format_add_byte_hex(lc_format *fmt, uint8_t value);

/* Add a pointer value (0x...). */
void lc_format_add_pointer(lc_format *fmt, const void *ptr);

/* Add a boolean as "true" or "false". */
void lc_format_add_bool(lc_format *fmt, bool value);

/* --- Padded / Aligned numbers --- */

/* Add unsigned integer, right-aligned in a field of `width` characters. */
void lc_format_add_unsigned_padded(lc_format *fmt, uint64_t value,
                                   uint32_t width, char pad);

/* Add signed integer, right-aligned in a field of `width` characters. With
 * pad '0' the sign goes before the zeros, as with printf's %06d: "-00042". */
void lc_format_add_signed_padded(lc_format *fmt, int64_t value,
                                 uint32_t width, char pad);

/* Add hex (no prefix), zero-padded to `width` digits. Useful for addresses. */
void lc_format_add_hex_padded(lc_format *fmt, uint64_t value, uint32_t width);

/* --- Padded / Aligned strings --- */

/* Add string left-aligned in a field of `width`, padded with `pad`. */
void lc_format_add_string_left(lc_format *fmt, const char *str, size_t length,
                               uint32_t width, char pad);

/* Add string right-aligned in a field of `width`, padded with `pad`. */
void lc_format_add_string_right(lc_format *fmt, const char *str, size_t length,
                                uint32_t width, char pad);

/* --- Floating-point --- */

/* Add a double as printf's "%f" does: its whole digits, a point and six
 * digits after it. The digits are those of the double's exact binary value,
 * rounded to the nearest, a tie to the even digit, as glibc rounds them, so
 * 0.0078125 is "0.007812"; every finite double is printed whole, 1e300 with
 * its 301 digits. NaN is "nan" whatever its sign, the infinities are "inf"
 * and "-inf", and -0.0 is "-0.000000". */
void lc_format_add_double(lc_format *fmt, double value);

/* Add a double with `precision` digits after the point, as printf's "%.*f"
 * does: rounded as lc_format_add_double rounds, and with no point at
 * precision 0, so 2.5 is "2" and 3.5 is "4". A precision above 18 is 18. */
void lc_format_add_double_precision(lc_format *fmt, double value, uint32_t precision);

/* --- One call: LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE --- */

/*
 * Text and values formatted in one call, each by its type:
 *
 *   char text[64];
 *   LC_FORMAT(text, sizeof text, "pid ", pid, " exited with ", code);
 *   // text = "pid 1234 exited with 0"
 *
 *   LC_PRINT_LINE(STDERR, "Error: cannot remove the cgroup ", path,
 *                 " (errno ", -rc, ")");
 *
 * _Generic finds each argument's type, and the type how it is formatted:
 *
 *   char *, const char *   its text, up to its NUL, as lc_format_add_text
 *                          adds it; a string literal and a char array are
 *                          text, and NULL is "(null)"
 *   bool                   "true" or "false"
 *   char                   the character itself, as lc_format_add_char
 *                          adds it, not its number
 *   signed char, short, int, long, long long
 *                          decimal, with '-' when negative
 *   unsigned char, unsigned short, unsigned int, unsigned long,
 *   unsigned long long     decimal
 *   float, double          as printf's "%f", which lc_format_add_double
 *                          says: six digits after the point, rounded from
 *                          the exact value, so 0.1 is "0.100000"
 *   any other pointer      "0x" and its address in lowercase hex, as
 *                          lc_format_add_pointer adds it; NULL and
 *                          nullptr are "0x0"
 *
 * A typedef is its type: int32_t, int64_t and ssize_t are signed, size_t
 * and uint64_t unsigned, int8_t and uint8_t are signed char and unsigned
 * char, so numbers, and an enum is its integer. Three things are not what
 * they look like in C:
 *
 *   - A character constant such as 'x' is an int, so it formats as 120.
 *     Write "x", or a char: (char)'x'.
 *   - A comparison such as a == b is an int, so it formats as 1 or 0.
 *     (bool)(a == b) gives "true" or "false"; C23's true and false are
 *     bools already.
 *   - An unsigned char *, as a uint8_t * or C23's u8"..." is, is a
 *     pointer, not text, as such bytes need not end with a NUL.
 *
 * Any other type reaches the pointer's case. A struct, a union or a long
 * double does not compile there: GCC says "incompatible type for argument
 * 1 of 'lc_format_arg_pointer'", clang "passing 'struct point' to
 * parameter of incompatible type 'const volatile void *'", each with the
 * type. An __int128 is refused as an integer made a pointer, an error
 * with GCC 14 and clang and a warning with GCC 13 (-Wint-conversion). A
 * function pointer formats as its address, with a warning under
 * -Wpedantic, as ISO C makes none a void *.
 *
 * The macros take 1 to 32 arguments to format. 33 to 64 stop the compile
 * with "static assertion failed: LC_FORMAT, LC_FORMAT_ADD and
 * LC_PRINT_LINE format at most 32 arguments", and more do not compile
 * either, so no argument is ever dropped. Each argument is evaluated once,
 * in no set order, as a function's arguments are. A macro makes an array
 * of lc_format_arg on the caller's stack, 16 bytes for each argument and
 * one more, and passes it to one function: lc_format_args,
 * lc_format_add_args or lc_format_print_line.
 */

/* What one argument of the macros is, in lc_format_arg's kind. */
typedef enum {
    LC_FORMAT_ARG_END = 0,       /* none: the end of an array of them */
    LC_FORMAT_ARG_TEXT = 1,      /* value: a const char *, or NULL */
    LC_FORMAT_ARG_SIGNED = 2,    /* value: an int64_t's bits */
    LC_FORMAT_ARG_UNSIGNED = 3,  /* value: a uint64_t */
    LC_FORMAT_ARG_BOOL = 4,      /* value: 1 for true, 0 for false */
    LC_FORMAT_ARG_CHAR = 5,      /* value: the char, as an unsigned char */
    LC_FORMAT_ARG_DOUBLE = 6,    /* value: a double's bits */
    LC_FORMAT_ARG_POINTER = 7    /* value: an address */
} lc_format_arg_kind;

/*
 * One argument of LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE: its kind and
 * its 64 bits. LC_FORMAT_ARG(x) makes the one of x, by x's type, and the
 * lc_format_arg_* functions below make one of each kind. The three
 * functions after them take an array of them that ends with one of kind
 * LC_FORMAT_ARG_END, so a program can build one itself, as for a list
 * whose length it learns as it runs. An argument of another kind adds
 * nothing.
 */
typedef struct {
    uint32_t kind;   /* an lc_format_arg_kind */
    uint64_t value;  /* the argument, as its kind says */
} lc_format_arg;

/* Make the argument that formats text, a string that ends with a NUL, or
 * NULL, which formats as "(null)". */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_text(const char *text) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_TEXT, .value = (uint64_t)(uintptr_t)text };
}

/* Make the argument that formats value in decimal, with '-' when it is
 * negative. */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_signed(int64_t value) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_SIGNED, .value = (uint64_t)value };
}

/* Make the argument that formats value in decimal. */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_unsigned(uint64_t value) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_UNSIGNED, .value = value };
}

/* Make the argument that formats value as "true" or "false". */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_bool(bool value) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_BOOL, .value = value ? 1u : 0u };
}

/* Make the argument that formats the character c itself. */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_char(char c) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_CHAR, .value = (unsigned char)c };
}

/* Make the argument that formats value as lc_format_add_double adds it,
 * with six digits after the point. */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_double(double value) {
    uint64_t bits;
    __builtin_memcpy(&bits, &value, sizeof bits);
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_DOUBLE, .value = bits };
}

/* Make the argument that formats an address in hex, after "0x". It takes
 * a pointer to any object, const or volatile too. */
[[gnu::const]]
static inline lc_format_arg lc_format_arg_pointer(const volatile void *pointer) {
    return (lc_format_arg){ .kind = LC_FORMAT_ARG_POINTER, .value = (uint64_t)(uintptr_t)pointer };
}

/* The argument of x, by its type: the table at the top of this part. */
#define LC_FORMAT_ARG(x)                                                      \
    _Generic((x),                                                             \
        char *:             lc_format_arg_text,                               \
        const char *:       lc_format_arg_text,                               \
        bool:               lc_format_arg_bool,                               \
        char:               lc_format_arg_char,                               \
        signed char:        lc_format_arg_signed,                             \
        short:              lc_format_arg_signed,                             \
        int:                lc_format_arg_signed,                             \
        long:               lc_format_arg_signed,                             \
        long long:          lc_format_arg_signed,                             \
        unsigned char:      lc_format_arg_unsigned,                           \
        unsigned short:     lc_format_arg_unsigned,                           \
        unsigned int:       lc_format_arg_unsigned,                           \
        unsigned long:      lc_format_arg_unsigned,                           \
        unsigned long long: lc_format_arg_unsigned,                           \
        float:              lc_format_arg_double,                             \
        double:             lc_format_arg_double,                             \
        default:            lc_format_arg_pointer)(x)

/*
 * Format each argument of args, an array that ends with one of kind
 * LC_FORMAT_ARG_END, into buffer, of size bytes, and end the text with a
 * NUL. LC_FORMAT calls it, and says what it gives.
 */
[[gnu::nonnull(3)]]
lc_result lc_format_args(char *buffer, size_t size, const lc_format_arg *args);

/* Add each argument of args, an array that ends with one of kind
 * LC_FORMAT_ARG_END, to fmt. LC_FORMAT_ADD calls it. */
[[gnu::nonnull(1, 2)]]
void lc_format_add_args(lc_format *fmt, const lc_format_arg *args);

/*
 * Write each argument of args, an array that ends with one of kind
 * LC_FORMAT_ARG_END, to fd as one line, with a newline, in one write.
 * LC_PRINT_LINE calls it, and says what it gives.
 */
[[gnu::nonnull(2)]]
lc_result lc_format_print_line(int32_t fd, const lc_format_arg *args);

/*
 * LC_FORMAT(buffer, size, ...): format the arguments into buffer, of size
 * bytes, and end the text with a NUL.
 *
 * It gives an lc_result. .value is the length of the text the buffer
 * holds, without the NUL: lc_format_length's, the length to write or
 * print, never more than size - 1. .error is LC_ERR_NAMETOOLONG when the
 * text and its NUL needed more than size bytes, and 0 when they fit. A
 * text that does not fit is cut after size - 1 bytes, with no mark, and
 * still ends with a NUL; the cut is by bytes, so it can split a UTF-8
 * character. A size of 0 writes nothing, and buffer may then be NULL; as
 * no NUL fits, the error is LC_ERR_NAMETOOLONG.
 *
 * The result need not be checked: the buffer holds a text that ends with
 * a NUL whatever happened, as snprintf's does. Check .error where a cut
 * text would be wrong, as a path or a key would be.
 */
#define LC_FORMAT(buffer, size, ...)                                          \
    lc_format_args((buffer), (size), LC_FORMAT_ARGS_(__VA_ARGS__))

/*
 * LC_FORMAT_ADD(fmt, ...): add the arguments to the lc_format fmt points
 * at, after what it holds, as the lc_format_add_* function of each type
 * would. It gives nothing: lc_format_has_overflow tells whether the
 * buffer ran out, and lc_format_finish and lc_format_length end the text
 * as ever. It is for a text built in steps, as in a loop, and for the fmt
 * of an lc_log_entry:
 *
 *   lc_format fmt = lc_format_start(text, sizeof text);
 *   for (size_t i = 0; i < count; i++)
 *       LC_FORMAT_ADD(&fmt, i ? ", " : "missing: ", names[i]);
 *   lc_format_finish(&fmt);
 */
#define LC_FORMAT_ADD(fmt, ...)                                               \
    lc_format_add_args((fmt), LC_FORMAT_ARGS_(__VA_ARGS__))

/*
 * LC_PRINT_LINE(fd, ...): write the arguments to fd as one line, with a
 * newline after them, in one write.
 *
 * The line is formatted in a buffer of LC_PRINT_LINE_MAX bytes on the
 * stack, its newline among them, and written with lc_kernel_write_all: one
 * write(2) of the whole line. A pipe takes a write of up to PIPE_BUF bytes,
 * 4096, whole, so the lines that processes or threads write to one pipe do
 * not mix. A second write follows only when the kernel takes part of the
 * line, as a terminal or socket may when a signal comes.
 *
 * A text longer than LC_PRINT_LINE_MAX - 1 bytes is cut and marked: the
 * line is its first LC_PRINT_LINE_MAX - 4 bytes, "..." and the newline,
 * LC_PRINT_LINE_MAX bytes in all.
 *
 * It gives an lc_result. .value is the number of bytes written, the
 * newline among them, less than the line when the fd stopped taking bytes,
 * as lc_kernel_write_all says. .error is the errno of a write that failed,
 * with .value 0, or else LC_ERR_NAMETOOLONG when the line was cut, and 0
 * when it was written whole. As with lc_print_line, it need not be checked.
 */
#define LC_PRINT_LINE(fd, ...)                                                \
    lc_format_print_line((fd), LC_FORMAT_ARGS_(__VA_ARGS__))

/* The bytes of LC_PRINT_LINE's line, its newline among them, and of the
 * buffer it takes on the stack. */
#define LC_PRINT_LINE_MAX 1024

/*
 * How the macros make their array: LC_FORMAT_ARGS_ is a compound literal
 * of the arguments' lc_format_arg and the end. LC_FORMAT_LIST_ picks the
 * LC_FORMAT_n_ of n arguments: the names after them move it into
 * LC_FORMAT_PICK_'s 65th parameter, or one LC_FORMAT_TOO_MANY_ when there
 * are 33 to 64. Each LC_FORMAT_n_ makes the first argument's lc_format_arg
 * and hands the rest to LC_FORMAT_(n-1)_.
 */
#define LC_FORMAT_ARGS_(...)                                                  \
    ((const lc_format_arg[]){ LC_FORMAT_LIST_(__VA_ARGS__),                   \
                              { .kind = LC_FORMAT_ARG_END, .value = 0 } })

#define LC_FORMAT_LIST_(...)                                                  \
    LC_FORMAT_PICK_(__VA_ARGS__,                                              \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,           \
     LC_FORMAT_TOO_MANY_, LC_FORMAT_TOO_MANY_,                                \
     LC_FORMAT_32_, LC_FORMAT_31_, LC_FORMAT_30_, LC_FORMAT_29_,              \
     LC_FORMAT_28_, LC_FORMAT_27_, LC_FORMAT_26_, LC_FORMAT_25_,              \
     LC_FORMAT_24_, LC_FORMAT_23_, LC_FORMAT_22_, LC_FORMAT_21_,              \
     LC_FORMAT_20_, LC_FORMAT_19_, LC_FORMAT_18_, LC_FORMAT_17_,              \
     LC_FORMAT_16_, LC_FORMAT_15_, LC_FORMAT_14_, LC_FORMAT_13_,              \
     LC_FORMAT_12_, LC_FORMAT_11_, LC_FORMAT_10_, LC_FORMAT_9_,               \
     LC_FORMAT_8_, LC_FORMAT_7_, LC_FORMAT_6_, LC_FORMAT_5_, LC_FORMAT_4_,    \
     LC_FORMAT_3_, LC_FORMAT_2_, LC_FORMAT_1_, ~)(__VA_ARGS__)

#define LC_FORMAT_PICK_(a01, a02, a03, a04, a05, a06, a07, a08, a09, a10,     \
                        a11, a12, a13, a14, a15, a16, a17, a18, a19, a20,     \
                        a21, a22, a23, a24, a25, a26, a27, a28, a29, a30,     \
                        a31, a32, a33, a34, a35, a36, a37, a38, a39, a40,     \
                        a41, a42, a43, a44, a45, a46, a47, a48, a49, a50,     \
                        a51, a52, a53, a54, a55, a56, a57, a58, a59, a60,     \
                        a61, a62, a63, a64, name, ...) name

#define LC_FORMAT_TOO_MANY_(...)                                              \
    { .kind = sizeof(struct { _Static_assert(0, "LC_FORMAT, LC_FORMAT_ADD "  \
          "and LC_PRINT_LINE format at most 32 arguments"); int unused; }),   \
      .value = 0 }

#define LC_FORMAT_1_(x) LC_FORMAT_ARG(x)
#define LC_FORMAT_2_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_1_(__VA_ARGS__)
#define LC_FORMAT_3_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_2_(__VA_ARGS__)
#define LC_FORMAT_4_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_3_(__VA_ARGS__)
#define LC_FORMAT_5_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_4_(__VA_ARGS__)
#define LC_FORMAT_6_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_5_(__VA_ARGS__)
#define LC_FORMAT_7_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_6_(__VA_ARGS__)
#define LC_FORMAT_8_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_7_(__VA_ARGS__)
#define LC_FORMAT_9_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_8_(__VA_ARGS__)
#define LC_FORMAT_10_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_9_(__VA_ARGS__)
#define LC_FORMAT_11_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_10_(__VA_ARGS__)
#define LC_FORMAT_12_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_11_(__VA_ARGS__)
#define LC_FORMAT_13_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_12_(__VA_ARGS__)
#define LC_FORMAT_14_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_13_(__VA_ARGS__)
#define LC_FORMAT_15_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_14_(__VA_ARGS__)
#define LC_FORMAT_16_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_15_(__VA_ARGS__)
#define LC_FORMAT_17_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_16_(__VA_ARGS__)
#define LC_FORMAT_18_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_17_(__VA_ARGS__)
#define LC_FORMAT_19_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_18_(__VA_ARGS__)
#define LC_FORMAT_20_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_19_(__VA_ARGS__)
#define LC_FORMAT_21_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_20_(__VA_ARGS__)
#define LC_FORMAT_22_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_21_(__VA_ARGS__)
#define LC_FORMAT_23_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_22_(__VA_ARGS__)
#define LC_FORMAT_24_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_23_(__VA_ARGS__)
#define LC_FORMAT_25_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_24_(__VA_ARGS__)
#define LC_FORMAT_26_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_25_(__VA_ARGS__)
#define LC_FORMAT_27_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_26_(__VA_ARGS__)
#define LC_FORMAT_28_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_27_(__VA_ARGS__)
#define LC_FORMAT_29_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_28_(__VA_ARGS__)
#define LC_FORMAT_30_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_29_(__VA_ARGS__)
#define LC_FORMAT_31_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_30_(__VA_ARGS__)
#define LC_FORMAT_32_(x, ...) LC_FORMAT_ARG(x), LC_FORMAT_31_(__VA_ARGS__)

#endif /* LIGHTC_FORMAT_H */
