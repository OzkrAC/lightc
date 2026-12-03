/*
 * digest-only: a program that calls one digest of <lightc/digest.h> and
 * not the other, for ci/digest-check.sh to show, with nm, that it links
 * none of the other's code or tables.
 *
 * ninja digest-check builds it twice, not stripped, so that nm lists its
 * symbols, local ones too, in every mode: build/digest/only-crc32, with
 * DIGEST_ONLY_CRC32, calls only lc_crc32_add, and build/digest/only-sha256,
 * with DIGEST_ONLY_SHA256, only lc_sha256 and lc_sha256_hex. Each prints
 * its digest of "abc", 352441c2 and ba7816bf...15ad, so the script also
 * runs what it looked at.
 */

#include <lightc/digest.h>
#include <lightc/format.h>
#include <lightc/syscall.h>

int main(int argc, char **argv, char **envp) {
    (void)argc;
    (void)argv;
    (void)envp;
#if defined(DIGEST_ONLY_CRC32)
    static const char digits[] = "0123456789abcdef";
    uint32_t crc = lc_crc32_add(0, "abc", 3);
    char hex[9];
    for (int i = 0; i < 8; i++)
        hex[i] = digits[(crc >> (28 - 4 * i)) & 0xf];
    hex[8] = '\0';
    LC_PRINT_LINE(STDOUT, hex);
#elif defined(DIGEST_ONLY_SHA256)
    uint8_t digest[LC_SHA256_BYTES];
    char hex[LC_SHA256_HEX + 1];
    lc_sha256("abc", 3, digest);
    lc_sha256_hex(digest, hex);
    LC_PRINT_LINE(STDOUT, hex);
#else
#error "define DIGEST_ONLY_CRC32 or DIGEST_ONLY_SHA256"
#endif
    return 0;
}
