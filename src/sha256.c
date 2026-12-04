/*
 * sha256.c: SHA-256 as FIPS 180-4 gives it, and its digest in hex. No
 * system call, no allocation and no state: everything a hash keeps between
 * calls is in the caller's lc_sha256_context.
 *
 * The standard's words are 32 bits, and its message is read as words with
 * the most significant byte first (3.1, 5.2.1). Each word is loaded and
 * stored a byte at a time, so no address needs an alignment and no byte
 * is read through a pointer of another type; GCC and clang make each a
 * load and a byte swap.
 *
 * The functions, constants and steps below are those of the standard's
 * sections, named in their comments: the functions of 4.1.2, the constants
 * of 4.2.2, the padding of 5.1.1, the initial hash value of 5.3.3 and the
 * computation of 6.2.2.
 */

#include <lightc/digest.h>
#include <lightc/string.h>

/* --- 4.1.2: the functions, on 32-bit words --- */

/* ROTR^n(x), the circular right shift by n, 0 < n < 32. */
static inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

static inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (~x & z);
}

static inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

/* The standard's upper-case Sigma, 4.4 and 4.5. */
static inline uint32_t big_sigma0(uint32_t x) {
    return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22);
}

static inline uint32_t big_sigma1(uint32_t x) {
    return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25);
}

/* Its lower-case sigma, 4.6 and 4.7. */
static inline uint32_t small_sigma0(uint32_t x) {
    return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
}

static inline uint32_t small_sigma1(uint32_t x) {
    return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10);
}

/* --- 4.2.2 and 5.3.3: the constants --- */

/* K0 to K63: the first 32 bits of the fractional parts of the cube roots
 * of the first 64 primes, 2 to 311. */
static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

/* H(0): the first 32 bits of the fractional parts of the square roots of
 * the first 8 primes, 2 to 19. */
static const uint32_t sha256_initial[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

/* --- Words in bytes, most significant first --- */

static inline uint32_t load_be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* --- 6.2.2: the hash computation --- */

/*
 * One round of step 3, t from 0 to 63, with W[t] as wt. The standard moves
 * each working variable down a place after the round: h = g, g = f, ...,
 * e = d + T1, ..., a = T1 + T2. Here the variables stay and their names
 * move instead: the round adds T1 to d, which is the next round's e, and
 * makes h T1 + T2, the next round's a, so the next round takes them as
 * ROUND(h, a, b, c, d, e, f, g, ...). After eight rounds every name is
 * back in its place.
 */
#define ROUND(a, b, c, d, e, f, g, h, t, wt)                                    \
    do {                                                                        \
        uint32_t t1 = (h) + big_sigma1(e) + ch((e), (f), (g))                   \
                    + sha256_k[t] + (wt);                                       \
        (d) += t1;                                                              \
        (h) = t1 + big_sigma0(a) + maj((a), (b), (c));                          \
    } while (0)

#define EIGHT_ROUNDS(t, word)                                                   \
    do {                                                                        \
        ROUND(a, b, c, d, e, f, g, h, (t) + 0, word((t) + 0));                  \
        ROUND(h, a, b, c, d, e, f, g, (t) + 1, word((t) + 1));                  \
        ROUND(g, h, a, b, c, d, e, f, (t) + 2, word((t) + 2));                  \
        ROUND(f, g, h, a, b, c, d, e, (t) + 3, word((t) + 3));                  \
        ROUND(e, f, g, h, a, b, c, d, (t) + 4, word((t) + 4));                  \
        ROUND(d, e, f, g, h, a, b, c, (t) + 5, word((t) + 5));                  \
        ROUND(c, d, e, f, g, h, a, b, (t) + 6, word((t) + 6));                  \
        ROUND(b, c, d, e, f, g, h, a, (t) + 7, word((t) + 7));                  \
    } while (0)

/*
 * Step 1, the message schedule, keeps only the last 16 words, as W[t]
 * needs none older than W[t - 16]: W[t] is w[t % 16]. The first 16 are
 * the block's words; each later one replaces W[t - 16] in w.
 */
#define LOADED(t) (w[t])
#define SCHEDULED(t)                                                            \
    (w[(t) % 16] += small_sigma1(w[((t) - 2) % 16]) + w[((t) - 7) % 16]         \
                  + small_sigma0(w[((t) - 15) % 16]))

/* Hash the blocks of 64 bytes at p, count of them, into the hash value
 * hash: for each, steps 1 to 4 of 6.2.2. */
static void sha256_blocks(uint32_t hash[8], const uint8_t *p, size_t count) {
    for (; count > 0; count--, p += 64) {
        uint32_t w[16];
        for (uint32_t t = 0; t < 16; t++)
            w[t] = load_be32(p + 4 * t);
        /* Step 2: the working variables. */
        uint32_t a = hash[0], b = hash[1], c = hash[2], d = hash[3];
        uint32_t e = hash[4], f = hash[5], g = hash[6], h = hash[7];
        /* Step 3: 64 rounds. */
        EIGHT_ROUNDS(0, LOADED);
        EIGHT_ROUNDS(8, LOADED);
        EIGHT_ROUNDS(16, SCHEDULED);
        EIGHT_ROUNDS(24, SCHEDULED);
        EIGHT_ROUNDS(32, SCHEDULED);
        EIGHT_ROUNDS(40, SCHEDULED);
        EIGHT_ROUNDS(48, SCHEDULED);
        EIGHT_ROUNDS(56, SCHEDULED);
        /* Step 4: the intermediate hash value. */
        hash[0] += a;
        hash[1] += b;
        hash[2] += c;
        hash[3] += d;
        hash[4] += e;
        hash[5] += f;
        hash[6] += g;
        hash[7] += h;
    }
}

/* --- The calls --- */

void lc_sha256_start(lc_sha256_context *context) {
    for (size_t i = 0; i < 8; i++)
        context->state[i] = sha256_initial[i];
    context->length = 0;
    lc_bytes_fill(context->block, 0, sizeof context->block);
}

void lc_sha256_add(lc_sha256_context *context, const void *data, size_t length) {
    if (length == 0) return;
    const uint8_t *p = data;
    /* The block in progress holds length % 64 bytes, whatever the context
     * held before, so no index below passes its end. */
    size_t used = (size_t)(context->length % 64);
    context->length += length;
    if (used > 0) {
        size_t take = 64 - used;
        if (take > length) take = length;
        lc_bytes_copy(context->block + used, p, take);
        p += take;
        length -= take;
        if (used + take < 64) return;
        sha256_blocks(context->state, context->block, 1);
    }
    size_t whole = length / 64;
    if (whole > 0) {
        sha256_blocks(context->state, p, whole);
        p += whole * 64;
        length -= whole * 64;
    }
    if (length > 0) lc_bytes_copy(context->block, p, length);
}

void lc_sha256_finish(lc_sha256_context *context, uint8_t digest[LC_SHA256_BYTES]) {
    /* 5.1.1: a 1 bit, then 0 bits to 448 modulo 512, then the length in
     * bits as 64 bits, most significant first. In bytes: 0x80, zeros to
     * 56 modulo 64, and the length times 8 in 8 bytes, which take a second
     * block when the first has no 9 bytes left. */
    uint64_t bits = context->length << 3;
    size_t used = (size_t)(context->length % 64);
    context->block[used++] = 0x80;
    if (used > 56) {
        lc_bytes_fill(context->block + used, 0, 64 - used);
        sha256_blocks(context->state, context->block, 1);
        used = 0;
    }
    lc_bytes_fill(context->block + used, 0, 56 - used);
    store_be32(context->block + 56, (uint32_t)(bits >> 32));
    store_be32(context->block + 60, (uint32_t)bits);
    sha256_blocks(context->state, context->block, 1);
    for (size_t i = 0; i < 8; i++)
        store_be32(digest + 4 * i, context->state[i]);
    lc_sha256_start(context);
}

void lc_sha256(const void *data, size_t length, uint8_t digest[LC_SHA256_BYTES]) {
    lc_sha256_context context;
    lc_sha256_start(&context);
    lc_sha256_add(&context, data, length);
    lc_sha256_finish(&context, digest);
}

void lc_sha256_hex(const uint8_t digest[LC_SHA256_BYTES], char hex[LC_SHA256_HEX + 1]) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < LC_SHA256_BYTES; i++) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 0x0f];
    }
    hex[LC_SHA256_HEX] = '\0';
}

bool lc_sha256_hex_valid(const char *text, size_t length) {
    if (text == NULL || length != LC_SHA256_HEX) return false;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
