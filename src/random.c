/*
 * Random bytes from getrandom: lc_random_bytes, which goes on after a short
 * read and calls again after EINTR, and lc_random_hex, which spreads the
 * bytes it draws into hex digits in place.
 */
#include <lightc/random.h>
#include <lightc/syscall.h>

lc_result lc_random_bytes(void *buf, size_t len) {
    uint8_t *at = buf;
    size_t left = len;
    while (left > 0) {
        lc_sysret wrote = lc_kernel_get_random(at, left, 0);
        if (wrote == -LC_ERR_INTR) continue;    /* a signal before any byte */
        if (wrote < 0) return lc_err((int32_t)-wrote);
        /* No kernel writes none of a request, or more than it asked for,
         * but a seccomp filter that answers with errno 0 makes the call
         * return 0, and a tracer can make it return anything: stop, rather
         * than call for ever or step past the end of buf. */
        if (wrote == 0 || (uint64_t)wrote > left) return lc_err(LC_ERR_IO);
        at += wrote;
        left -= (size_t)wrote;
    }
    return lc_ok(0);
}

/* The hex digit of the 4 bits n: '0' + n, and 39 more, up to 'a', when n is
 * above 9. (9 - n) wraps when n is, so its bits above the 8th are set then
 * and clear otherwise: the digit takes no branch and no table on n. */
static inline char hex_digit(uint32_t n) {
    return (char)('0' + n + (((9u - n) >> 8) & 39u));
}

lc_result lc_random_hex(char *buf, size_t size) {
    size_t bytes = size / 2 + size % 2;
    lc_result drawn = lc_random_bytes(buf, bytes);
    if (drawn.error != 0) return drawn;
    /* Byte i becomes digits 2i and 2i + 1. From the last byte down, the
     * digits written are at or above the byte read, and the bytes still to
     * read are all below them. */
    for (size_t i = bytes; i > 0; i--) {
        uint32_t byte = (uint8_t)buf[i - 1];
        size_t at = 2 * (i - 1);
        if (at + 1 < size) buf[at + 1] = hex_digit(byte & 15u);
        buf[at] = hex_digit(byte >> 4);
    }
    return lc_ok(0);
}
