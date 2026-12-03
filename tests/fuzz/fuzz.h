/*
 * fuzz.h — what the fuzz targets of tests/fuzz/ share: reading the input
 * libFuzzer gives as numbers and bytes, and stopping on a failure.
 *
 * The targets are the one place where lightc's sources run against the C
 * library: ./configure hosted builds them with clang, ASan, UBSan and
 * libFuzzer, and each compares a part of lightc with glibc or with a model
 * (see "The hosted lane" in configure, and ci/fuzz.sh for how to run them).
 * So, unlike the suites, they include glibc's headers. They do not include
 * <lightc/syscall.h> beside them, as both define O_RDONLY and the rest.
 *
 * Each target reads its input front to back with the fuzz_take_* functions,
 * which give 0, or no bytes, once the input is used up, so every input is
 * a valid one and a short input is a short run. When lightc and the oracle
 * differ, or an invariant breaks, the target calls fuzz_fail, which prints
 * one line that begins "FUZZ-FAIL: " and the target's name, then the
 * details, and aborts: libFuzzer then saves the input as a crash, and
 * ci/fuzz.sh reports that first line.
 */
#ifndef LIGHTC_FUZZ_H
#define LIGHTC_FUZZ_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What is left of an input. */
typedef struct {
    const uint8_t *data;
    size_t size;
} fuzz_input;

static inline fuzz_input fuzz_input_of(const uint8_t *data, size_t size) {
    return (fuzz_input){ .data = data, .size = size };
}

static inline bool fuzz_is_done(const fuzz_input *in) {
    return in->size == 0;
}

/* The next n bytes, little-endian, as a number; 0 for the bytes past the
 * end. */
static inline uint64_t fuzz_take_bits(fuzz_input *in, size_t n) {
    uint64_t value = 0;
    for (size_t i = 0; i < n && in->size > 0; i++) {
        value |= (uint64_t)in->data[0] << (8 * i);
        in->data++;
        in->size--;
    }
    return value;
}

static inline uint8_t fuzz_take_u8(fuzz_input *in) { return (uint8_t)fuzz_take_bits(in, 1); }
static inline uint16_t fuzz_take_u16(fuzz_input *in) { return (uint16_t)fuzz_take_bits(in, 2); }
static inline uint32_t fuzz_take_u32(fuzz_input *in) { return (uint32_t)fuzz_take_bits(in, 4); }
static inline uint64_t fuzz_take_u64(fuzz_input *in) { return fuzz_take_bits(in, 8); }

/* A number from 0 to max, from as many bytes as max needs. */
static inline uint64_t fuzz_take_upto(fuzz_input *in, uint64_t max) {
    size_t n = 1;
    while (n < 8 && (max >> (8 * n)) != 0) n++;
    uint64_t value = fuzz_take_bits(in, n);
    return max == UINT64_MAX ? value : value % (max + 1);
}

/* Up to n bytes, fewer at the end of the input: *got says how many. */
static inline const uint8_t *fuzz_take_bytes(fuzz_input *in, size_t n, size_t *got) {
    const uint8_t *bytes = in->data;
    *got = n < in->size ? n : in->size;
    in->data += *got;
    in->size -= *got;
    return bytes;
}

/* Print size bytes to stderr as a C string literal would hold them. */
static inline void fuzz_print_bytes(const char *label, const void *bytes, size_t size) {
    const unsigned char *b = bytes;
    fprintf(stderr, "  %s (%zu bytes): \"", label, size);
    for (size_t i = 0; i < size; i++) {
        if (b[i] == '"' || b[i] == '\\') fprintf(stderr, "\\%c", b[i]);
        else if (b[i] >= 0x20 && b[i] < 0x7f) fputc(b[i], stderr);
        else fprintf(stderr, "\\x%02x", b[i]);
    }
    fprintf(stderr, "\"\n");
}

/* Print the first line of a failure of the target named target. Its
 * details follow, as with fuzz_print_bytes, and then fuzz_abort. */
[[gnu::format(printf, 2, 3)]]
static inline void fuzz_report(const char *target, const char *format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "FUZZ-FAIL: %s: ", target);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
}

/* End the run after a failure, so that libFuzzer saves the input. */
[[noreturn]]
static inline void fuzz_abort(void) {
    fflush(stderr);
    abort();
}

/* Report a failure that its one line says all of, and abort. */
#define fuzz_fail(target, ...) (fuzz_report((target), __VA_ARGS__), fuzz_abort())

#endif /* LIGHTC_FUZZ_H */
