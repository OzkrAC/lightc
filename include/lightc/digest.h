#ifndef LIGHTC_DIGEST_H
#define LIGHTC_DIGEST_H

#include "types.h"

/*
 * Digests of bytes: SHA-256, as FIPS 180-4 gives it, and CRC-32, as gzip
 * and zlib compute it.
 *
 * SHA-256 names content: the digest of the bytes of a file, a blob or a
 * layer, which a content-addressed store keeps it under and which a
 * reader checks it against. CRC-32 catches a corrupt or cut-short copy: it
 * is gzip's check of what it unpacks, and zip's and PNG's. It is no
 * defence against bytes changed on purpose, which SHA-256 is.
 *
 * Both take input in pieces of any length, at any alignment, and give the
 * digest of all the pieces in order: a file read in buffers of any size
 * hashes as it would whole. Each reads the bytes it is given and none
 * before or after them, loads them a byte at a time into its words, so
 * no address needs an alignment on either arch, and keeps nothing between
 * calls but what the caller's context or crc holds.
 *
 * None of these calls makes a system call, allocates, keeps state of its
 * own or fails, so they return plain values, not lc_result. A signal
 * handler and the child of a raw clone may call any of them, and threads
 * may call them at once, each with a context of its own. SHA-256 and
 * CRC-32 are in separate objects of liblightc.a, so a program that calls
 * one links none of the other's code or tables.
 *
 * They are portable C. SHA-NI and the Armv8 SHA-2 and CRC32 instructions
 * are not used.
 */

/* The size of a SHA-256 digest, in bytes. */
#define LC_SHA256_BYTES 32

/* The length of a SHA-256 digest written in hex, in digits, without the
 * NUL that lc_sha256_hex writes after them. */
#define LC_SHA256_HEX 64

/*
 * A SHA-256 hash in progress: lc_sha256_start begins one, lc_sha256_add
 * adds bytes to it and lc_sha256_finish gives its digest.
 *
 * It is a plain struct, 104 bytes, on the caller's stack or anywhere else,
 * with nothing to free. The fields are lightc's: a program only passes a
 * pointer to one. state holds the hash value of the blocks hashed so far,
 * length the count of bytes added since the start, and block the bytes of
 * the block in progress, the last length % 64 of them. Whatever the fields
 * hold, the calls read and write no byte outside the context and the
 * buffers they are given, as the block in progress is always length % 64.
 */
typedef struct {
    uint32_t state[8];
    uint64_t length;
    uint8_t  block[64];
} lc_sha256_context;

/*
 * Begin a SHA-256 hash in context, of no bytes yet.
 *
 * Its state becomes FIPS 180-4's initial hash value and its block in
 * progress zeros, whatever it held before.
 *
 *   lc_sha256_context context;
 *   lc_sha256_start(&context);
 *   while (... a buffer of n bytes at piece ...)
 *       lc_sha256_add(&context, piece, n);
 *   uint8_t digest[LC_SHA256_BYTES];
 *   lc_sha256_finish(&context, digest);
 */
[[gnu::nonnull(1)]]
void lc_sha256_start(lc_sha256_context *context);

/*
 * Add the length bytes at data to the SHA-256 hash in context.
 *
 * Pieces of any length, 0 too, at any address, add up to the bytes they
 * hold in order: the digest is the same however the message was cut. Each
 * whole block of 64 bytes is hashed from data where it lies, and only what
 * is left of a block is copied into the context, to wait for the next
 * piece. With length 0 it reads nothing, and data may then be NULL.
 *
 * FIPS 180-4 hashes messages of fewer than 2^64 bits, 2^61 bytes. A
 * longer one, which no program will hash, is padded with its length in
 * bits modulo 2^64, and never makes a call read or write out of bounds.
 */
[[gnu::nonnull(1)]]
void lc_sha256_add(lc_sha256_context *context, const void *data, size_t length);

/*
 * Write the SHA-256 digest of the bytes added to context, LC_SHA256_BYTES
 * bytes, into digest, and begin a new hash in context.
 *
 * It pads the message as FIPS 180-4 says, hashes the last block or two,
 * and writes the hash value's eight words in order, each with its most
 * significant byte first: the bytes that sha256sum prints in hex.
 *
 * Then context is as lc_sha256_start leaves it, its block in progress
 * zeros, so it holds no byte of the message: an lc_sha256_add after
 * lc_sha256_finish begins a new message, and a second lc_sha256_finish
 * gives the digest of no bytes, e3b0c442...b855. digest must not lie
 * inside context.
 */
[[gnu::nonnull(1, 2)]]
void lc_sha256_finish(lc_sha256_context *context, uint8_t digest[LC_SHA256_BYTES]);

/*
 * Write the SHA-256 digest of the length bytes at data, LC_SHA256_BYTES
 * bytes, into digest.
 *
 * It is lc_sha256_start, lc_sha256_add and lc_sha256_finish with a context
 * on its own stack. With length 0, data may be NULL.
 *
 *   uint8_t digest[LC_SHA256_BYTES];
 *   lc_sha256("abc", 3, digest);    // ba7816bf...15ad
 */
[[gnu::nonnull(3)]]
void lc_sha256(const void *data, size_t length, uint8_t digest[LC_SHA256_BYTES]);

/*
 * Write a SHA-256 digest as LC_SHA256_HEX lowercase hex digits and a NUL,
 * 65 bytes, into hex.
 *
 * Each byte of the digest gives two digits, '0' to '9' and 'a' to 'f',
 * its high four bits first: the text sha256sum prints, and the form that
 * lc_sha256_hex_valid takes. hex and digest must not overlap.
 *
 *   char hex[LC_SHA256_HEX + 1];
 *   lc_sha256_hex(digest, hex);
 */
[[gnu::nonnull(1, 2)]]
void lc_sha256_hex(const uint8_t digest[LC_SHA256_BYTES], char hex[LC_SHA256_HEX + 1]);

/*
 * Say whether the length bytes at text are a SHA-256 digest in hex, as
 * lc_sha256_hex writes it: exactly LC_SHA256_HEX digits, each '0' to '9'
 * or 'a' to 'f'.
 *
 * This is the form of the hex part of a content address, as an OCI
 * image's blobs are named under blobs/sha256/ and a descriptor gives it
 * after "sha256:". So it refuses an uppercase digit, a "sha256:" or other
 * prefix, a space or newline before or after, a NUL among the digits, and
 * 63 or 65 digits: the caller takes the prefix off first. It reads no byte
 * past length, so text needs no NUL. NULL text is no text, and false.
 */
[[nodiscard, gnu::pure]]
bool lc_sha256_hex_valid(const char *text, size_t length);

/*
 * Add the length bytes at data to crc, a CRC-32 as gzip computes it, and
 * return the CRC-32 of the bytes added so far.
 *
 * It is the CRC of ISO 3309 and ITU-T V.42 that gzip, zip, PNG and zlib's
 * crc32() compute: the reflected polynomial 0xEDB88320, the register
 * started at 0xFFFFFFFF and the result inverted. Start with crc 0, the
 * CRC-32 of no bytes, and pass each result back with the next piece:
 * lc_crc32_add(lc_crc32_add(0, a, n), b, m) is the CRC-32 of the n bytes
 * at a followed by the m bytes at b, as zlib's crc32(crc, buf, len)
 * chains. The result is the value gzip's trailer holds, there least
 * significant byte first.
 *
 * It takes eight bytes at a time through eight read-only tables of 256
 * words, and the bytes left one at a time. With length 0 it reads nothing
 * and returns crc, and data may then be NULL.
 *
 *   uint32_t crc = lc_crc32_add(0, "123456789", 9);    // 0xcbf43926
 */
[[nodiscard, gnu::pure]]
uint32_t lc_crc32_add(uint32_t crc, const void *data, size_t length);

#endif /* LIGHTC_DIGEST_H */
