/*
 * assert.c — lc_panic_at, which lc_panic and a failed lc_assert of
 * <lightc/assert.h> call: print where, then end the process by SIGABRT
 * through src/signal.c's lc_signal_abort, the re-raise that the crash
 * trampoline of lc_on_crash ends with too.
 */

#include <lightc/assert.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include "signal_internal.h"   /* lc_signal_abort */

/* The standard error's fd. */
#define PANIC_FD 2

/* Write `value` in decimal into digits, which has room for 12 bytes;
 * returns how many it wrote. */
static size_t panic_decimal(int value, char *digits) {
    char reversed[12];
    size_t count = 0;
    uint32_t magnitude = value < 0 ? 0u - (uint32_t)value : (uint32_t)value;
    do {
        reversed[count++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    size_t at = 0;
    if (value < 0) digits[at++] = '-';
    while (count > 0) digits[at++] = reversed[--count];
    return at;
}

void lc_panic_at(const char *file, int line, const char *message) {
    char digits[12];
    size_t digit_count = panic_decimal(line, digits);
    const char *parts[] = { file != NULL ? file : "?", ":", digits, ": ",
                            message != NULL ? message : "panic", "\n" };
    size_t lengths[sizeof parts / sizeof parts[0]];
    size_t total = 0;
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        lengths[i] = parts[i] == digits ? digit_count : lc_string_length(parts[i]);
        total += lengths[i];
    }

    char text[512];
    if (total <= sizeof text) {
        size_t at = 0;
        for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
            lc_bytes_copy(text + at, parts[i], lengths[i]);
            at += lengths[i];
        }
        (void)lc_kernel_write_all(PANIC_FD, text, total);
    } else {
        for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++)
            (void)lc_kernel_write_all(PANIC_FD, parts[i], lengths[i]);
    }
    lc_signal_abort();
}
