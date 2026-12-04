#ifndef LIGHTC_STRING_H
#define LIGHTC_STRING_H

#include "types.h"

/*
 * String functions — operate on text (null-terminated or with known length).
 * No hidden strlen calls. Caller provides length where possible.
 */

/* Count bytes until null terminator. The only function that scans. */
[[gnu::pure, gnu::nonnull(1)]]
size_t lc_string_length(const char *str);

/* Are these two strings identical? Both must be `length` bytes. */
[[gnu::pure, gnu::nonnull(1, 3)]]
bool lc_string_equal(const char *a, size_t a_length, const char *b, size_t b_length);

/* Lexicographic comparison. Returns <0, 0, or >0. */
[[gnu::pure, gnu::nonnull(1, 3)]]
int32_t lc_string_compare(const char *a, size_t a_length, const char *b, size_t b_length);

/* Does `str` start with `prefix`? */
[[gnu::pure, gnu::nonnull(1, 3)]]
bool lc_string_starts_with(const char *str, size_t str_length,
                           const char *prefix, size_t prefix_length);

/* Does `str` end with `suffix`? */
[[gnu::pure, gnu::nonnull(1, 3)]]
bool lc_string_ends_with(const char *str, size_t str_length,
                         const char *suffix, size_t suffix_length);

/* Find first occurrence of `byte` in `str`. Returns index, or -1 if not found. */
[[gnu::pure, gnu::nonnull(1)]]
int64_t lc_string_find_byte(const char *str, size_t length, char byte);

/* Find first occurrence of `needle` in `haystack`. Returns index, or -1 if not found. */
[[gnu::pure, gnu::nonnull(1, 3)]]
int64_t lc_string_find_substring(const char *haystack, size_t haystack_length,
                                 const char *needle, size_t needle_length);

/* Is `needle` present in `haystack`? */
[[gnu::pure, gnu::nonnull(1, 3)]]
bool lc_string_contains(const char *haystack, size_t haystack_length,
                        const char *needle, size_t needle_length);

/*
 * Tell whether text holds a control byte: one below 0x20, or 0x7f (DEL).
 *
 * It reads the `length` bytes at text and no byte past them, so the text
 * needs no NUL after it, and a NUL among them is a control byte: text that
 * a C string would cut short is caught. Tab, newline and carriage return
 * count, as every byte below 0x20 does, so text that passes is one line,
 * with no ESC (0x1b) to start a terminal's escape sequence: fit for a name,
 * or for a value kept in a file of lines. A byte from 0x80 up is no
 * control byte here, so UTF-8 text passes; the C1 controls, U+0080 to
 * U+009F, are not looked for. NULL text holds none. It makes no system
 * call and keeps no state.
 */
[[nodiscard, gnu::pure]]
bool lc_string_has_control(const char *text, size_t length);

/*
 * Copy the length bytes at src into dst, of size bytes, and end them with
 * a NUL, cut to size - 1 bytes when they do not fit.
 *
 * It reads the length bytes at src and no byte past them, so src needs no
 * NUL after it. A NUL among them is copied as any other byte, so dst read
 * as a C string ends there: give lc_string_length's length to copy a C
 * string, or check the text first with lc_string_has_control.
 *
 * It gives an lc_result whose .value is the number of bytes copied, the
 * length of the text dst holds without its NUL:
 *
 *   - When length < size, all of src is copied, .value is length and
 *     .error is 0.
 *   - When length >= size, as the text and its NUL need length + 1 bytes,
 *     dst holds the first size - 1 bytes of src and a NUL: what fitted.
 *     .error is LC_ERR_NAMETOOLONG and .value is size - 1, never length,
 *     so .value is always the length to write or print. The cut is by
 *     bytes, so it can split a UTF-8 character.
 *   - A size of 0 writes nothing, and dst may then be NULL. As not even
 *     the NUL fits, .error is LC_ERR_NAMETOOLONG, with .value 0.
 *
 * src may be NULL when length is 0. dst and src may overlap: the bytes are
 * moved as lc_bytes_move moves them, as if through a buffer of their own,
 * and the NUL is written after them. It makes no system call and keeps no
 * state.
 */
[[nodiscard]]
lc_result lc_string_copy(char *dst, size_t size, const char *src, size_t length);

/*
 * Byte functions — operate on raw memory.
 * Use compiler builtins so GCC can substitute optimized versions.
 */

/* Copy `count` bytes from `src` to `dst`. Must not overlap. */
static inline void *lc_bytes_copy(void *dst, const void *src, size_t count) {
    return __builtin_memcpy(dst, src, count);
}

/* Copy `count` bytes from `src` to `dst`, which may overlap. */
static inline void *lc_bytes_move(void *dst, const void *src, size_t count) {
    return __builtin_memmove(dst, src, count);
}

/* Fill `count` bytes of `dst` with `value`. */
static inline void *lc_bytes_fill(void *dst, uint8_t value, size_t count) {
    return __builtin_memset(dst, value, count);
}

/* Compare `count` raw bytes. Returns <0, 0, or >0. */
static inline int32_t lc_bytes_compare(const void *a, const void *b, size_t count) {
    return __builtin_memcmp(a, b, count);
}

#endif /* LIGHTC_STRING_H */
