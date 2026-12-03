/*
 * test_digest.c: SHA-256 and CRC-32 of <lightc/digest.h>.
 *
 * SHA-256 is checked against digests from outside lightc: NIST's examples
 * of FIPS 180-2 and 180-4 ("abc", the 448-bit message of two blocks and a
 * million 'a'), the first entries of NIST's byte-oriented SHA256ShortMsg
 * vectors, and a table of sha256sum's digests of every length from 0 to
 * 64 bytes of a fixed pattern, which crosses each place the padding can
 * fall. Then the same bytes at every offset from 0 to 7, and cut into
 * pieces at every byte, give the digest of one aligned piece.
 *
 * CRC-32 is checked against its check value, 0xcbf43926 for "123456789",
 * and against a CRC computed here one bit at a time: every entry of the
 * eight tables, by each byte value at each of the eight places of a word,
 * then lengths from 0 to 200 at every offset and in pieces.
 *
 * Guard pages that no byte may be read from lie right before and right
 * after the bytes of the reads, and right after the digest, the hex and
 * the context of the writes, so a read or write past them dies of SIGSEGV.
 *
 * ci/digest-check.sh checks both against sha256sum and gzip on lengths
 * from 0 to 130 bytes and four around 1 MiB, and test_index runs each
 * function under a seccomp filter that allows no system call, with the
 * program's data read-only and no thread pointer.
 */

#include "test.h"
#include <lightc/digest.h>

/* --- Bytes --- */

/* The pattern of tools/digest-check.c's -p: the bytes of splitmix64's
 * numbers from a state of 0, least significant first. */
static void pattern_fill(uint8_t *buf, size_t size) {
    uint64_t state = 0;
    for (size_t i = 0; i < size; i += 8) {
        uint64_t z = (state += 0x9e3779b97f4a7c15u);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
        z ^= z >> 31;
        for (size_t j = 0; j < 8 && i + j < size; j++)
            buf[i + j] = (uint8_t)(z >> (8 * j));
    }
}

static uint8_t hex_value(char c) {
    return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10);
}

/* The n bytes that the 2 n lowercase hex digits at hex give. */
static void from_hex(const char *hex, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++)
        out[i] = (uint8_t)(hex_value(hex[2 * i]) << 4 | hex_value(hex[2 * i + 1]));
}

/*
 * Three pages: the middle one readable and writable, the ones around it
 * not, so a read or write past either end of the middle page faults.
 * Returns the middle page, and its size in *page; NULL if mmap failed.
 */
static uint8_t *guarded_page(size_t *page) {
    size_t size = lc_runtime_page_size();
    uint8_t *area = lc_kernel_map_memory(NULL, 3 * size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (area == MAP_FAILED) return NULL;
    if (lc_kernel_protect_memory(area + size, size, PROT_READ | PROT_WRITE) != 0) return NULL;
    *page = size;
    return area + size;
}

/* --- Checking a digest --- */

/* Is digest the one the 64 hex digits of want give? When not, print a FAIL
 * line with both, naming what was hashed. */
static bool check_digest(const char *file, int line, const uint8_t digest[LC_SHA256_BYTES],
                         const char *want, const char *what) {
    char got[LC_SHA256_HEX + 1];
    lc_sha256_hex(digest, got);
    if (lc_string_equal(got, LC_SHA256_HEX, want, lc_string_length(want))) return true;
    _test_fail_start(file, line, what);
    _test_print_text(": ");
    _test_print_text(got);
    _test_print_text(", not ");
    _test_print_text(want);
    _test_print_text("\n");
    return false;
}

#define CHECK_DIGEST(digest, want, what) check_digest(__FILE__, __LINE__, (digest), (want), (what))

/* The digest of the length bytes at data, in one piece through a context
 * of start, add and finish; lc_sha256 must give the same. */
static void sha256_in_one_piece(const void *data, size_t length, uint8_t digest[LC_SHA256_BYTES]) {
    lc_sha256_context context;
    lc_sha256_start(&context);
    lc_sha256_add(&context, data, length);
    lc_sha256_finish(&context, digest);
}

/* --- SHA-256: digests from outside lightc --- */

static const char abc_digest[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static const char empty_digest[] = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

/* FIPS 180-4's examples of SHA-256 (NIST's "SHA256.pdf"): "abc", one
 * block, and the 448-bit message, whose padding takes a second block; and
 * the empty message. */
static void test_sha256_nist_examples(void) {
    static const char two_blocks[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const char two_blocks_digest[] =
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
    uint8_t digest[LC_SHA256_BYTES];

    lc_sha256("abc", 3, digest);
    CHECK_DIGEST(digest, abc_digest, "lc_sha256 of \"abc\"");
    sha256_in_one_piece("abc", 3, digest);
    CHECK_DIGEST(digest, abc_digest, "start, add and finish of \"abc\"");

    TEST_ASSERT_EQ(sizeof two_blocks - 1, (size_t)56);
    lc_sha256(two_blocks, 56, digest);
    CHECK_DIGEST(digest, two_blocks_digest, "lc_sha256 of the 448-bit message");
    sha256_in_one_piece(two_blocks, 56, digest);
    CHECK_DIGEST(digest, two_blocks_digest, "start, add and finish of the 448-bit message");

    lc_sha256(NULL, 0, digest);
    CHECK_DIGEST(digest, empty_digest, "lc_sha256 of no bytes, at NULL");
    lc_sha256("", 0, digest);
    CHECK_DIGEST(digest, empty_digest, "lc_sha256 of no bytes");
    lc_sha256_context context;
    lc_sha256_start(&context);
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, empty_digest, "start and finish with nothing added");
}

/* FIPS 180-2, appendix B.3: a million 'a', in one piece, in the 1000
 * pieces of 1000 bytes the appendix names, and one byte at a time. */
static void test_sha256_a_million_a(void) {
    static const char million_digest[] =
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
    static uint8_t a[1000000];
    lc_bytes_fill(a, 'a', sizeof a);
    uint8_t digest[LC_SHA256_BYTES];

    lc_sha256(a, sizeof a, digest);
    CHECK_DIGEST(digest, million_digest, "a million 'a' in one piece");

    lc_sha256_context context;
    lc_sha256_start(&context);
    for (size_t i = 0; i < 1000; i++)
        lc_sha256_add(&context, a + 1000 * i, 1000);
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, million_digest, "a million 'a' in pieces of 1000");

    lc_sha256_start(&context);
    for (size_t i = 0; i < sizeof a; i++)
        lc_sha256_add(&context, a + i, 1);
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, million_digest, "a million 'a' one byte at a time");
}

/*
 * The first entries of NIST's byte-oriented SHA256ShortMsg.rsp, of the
 * SHA Test Vectors for Hashing Byte-Oriented Messages of the CAVP: Len 0,
 * whose message is no bytes, then 8 to 64 bits. The file is not here:
 * these are as recalled, and each digest is the one sha256sum gives for
 * its message. The table below covers each length from 0 to 64 bytes.
 */
static void test_sha256_nist_short_messages(void) {
    static const struct {
        const char *message;   /* in hex */
        const char *digest;
    } vectors[] = {
        { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { "d3", "28969cdfa74a12c82f3bad960b0b000aca2ac329deea5c2328ebc6f2ba9802c1" },
        { "11af", "5ca7133fa735326081558ac312c620eeca9970d1e70a4b95533d956f072d1f98" },
        { "b4190e", "dff2e73091f6c05e528896c4c831b9448653dc2ff043528f6769437bc7b975c2" },
        { "74ba2521", "b16aa56be3880d18cd41e68384cf1ec8c17680c45a02b1575dc1518923ae8b0e" },
        { "c299209682", "f0887fe961c9cd3beab957e8222494abb969b1ce4c6557976df8b0f6d20e9166" },
        { "e1dc724d5621", "eca0a060b489636225b4fa64d267dabbe44273067ac679f20820bddc6b6a90ac" },
        { "06e076f5a442d5", "3fd877e27450e6bbd5d74bb82f9870c64c66e109418baa8e6bbcff355e287926" },
        { "5738c929c4f4ccb6", "963bb88f27f512777aab6c8b1a02c70ec0ad651d428f870036e1917120fb48bf" },
    };
    for (size_t i = 0; i < sizeof vectors / sizeof vectors[0]; i++) {
        uint8_t message[8], digest[LC_SHA256_BYTES];
        size_t n = lc_string_length(vectors[i].message) / 2;
        from_hex(vectors[i].message, message, n);
        lc_sha256(message, n, digest);
        CHECK_DIGEST(digest, vectors[i].digest, vectors[i].message);
    }
}

/*
 * sha256sum's digest of the first n bytes of the pattern, for n from 0 to
 * 64: the bytes `build/digest-check -p 64 | head -c n | sha256sum` hashes.
 * Lengths 0 to 55 pad in one block, 56 to 63 in two, as the length no
 * longer fits after the 0x80, and 64 fills a block and pads in the next.
 */
static const char *const pattern_digests[65] = {
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "5a6e7a4754af8e7f47fc9493040d853e7b01e39d537cb1dd353c93b7ae58eb3d",
    "ee43b118bdaadec29148de42690d5555f4073178ab504cfb7858d33247832f41",
    "eeef7ed3033333d003054f7e285b159ade42de71c7a53d083b2e073b1957733e",
    "a932605042b2bca90766b6eacb5beee8ea9f0a58aea7594ff70ad52d9f30e747",
    "cd1ed337df1836a08336d6d292f51a6d492e02cb754bbc0bcf4e1656948e6d56",
    "f386f5e1877964d5f7a6d11f537dfa0143ba8d717f1b2606652f019abd2018d5",
    "29c0ae14de285cdeddad5e51f476316e31f2c48f3e194e3bc6c379c38259e3f4",
    "ce31a0874129872dc43ee51174eb9042517a915fae0065f2789bdb9e82c229ca",
    "74416fea0d6315823dd4978acba8eaa882801dc9634ab059c9c466c0472e71b5",
    "f87fbc246bbc91e3f0f1132b13e9aab46fae05e805e751bcb1d6146b395300bd",
    "220786e6f32997695360e44c2ac9539c1ca8057f6a313c24fcff34993d3c08ae",
    "bccd8813f4780c1b746e09e472137302f8b44fbb0797d67815263e915182ee9b",
    "402387c3198674ec4821c567708bc2a5e99e142b16ca24f3eb40f9c7b5c78ef5",
    "f312283b3a9048ce698e14744d11557496747315dd9f7026fd43e168a7ed213d",
    "66c9910bb180acc7baf1b7f42b4762813fde4fb335bfabe5e2d36fcf3d712541",
    "f9308187d2713e9e067c78dda10609843639f994a663cda1c665e7d1946e8e69",
    "dff779d6e16e05b64526cb4d8cc617acac790addee80d0e17d76251a8f5f3d72",
    "89e8534dee1e2bc12c17a35ecb3a451180c35cfc673237faa2d8609bc6560994",
    "eb4666a2b19bdaa9ede9259ce78f5aa80af42bdae01d6118e72a1ecf9b01abdd",
    "8e13c30ecb8f18f9bba1c1f41413e79c8af684307dbc17874dd1a176b4b7c7ad",
    "1ff05e8e00f09e63053b37c6c03cffe9a1c1fb4d7c449754da54ed587b1ab99f",
    "52db887f2ffa708f85e780ec7874764632fce4042d71aebab422ee3763490387",
    "cb4d37cf8ee52bdb73ba44c843b000a897e67d92976a52600276326e79f8508b",
    "25fe8bb52deb411992b008a398cb5a428dba730962c085f9598e199691ab9e79",
    "6f4aaafada30b59f417cfcbdc4d903e3822d40da11a532061e16969f74917bea",
    "93701764af82f7786096e6a6fbff76964693e67ff93dc091dde8fcc345a5bbe4",
    "3f9caba6c1f97d467e309d45bfbcc8965714b891200499e8dbc2ad053161b534",
    "b32fe492208089f6ba96f0ad624f88c0ade6bfeeff8b2cf2aa35c93566a1ea9e",
    "65d258d78f2d262ce743ccb1ced1c7aa022278bb21918c71d2396659d2cfcb1f",
    "e034ab63f45c96d926ab15c9888ec39543464758669e321d738bc0002b2d0d43",
    "23589744ad1e8955b23267d1eadd0fa1c35648a2d029913cb845cdb481783273",
    "c8cbf78355039f58f49415188c1a691b335255ed1e1044ecaa012250c0191243",
    "a78099453be532c3926e6d629bef0517f1024cd1773db922e4ba14dd9b23293d",
    "99761b1c57757e63baf3d488721bec3c326a37d46d5964ecf0eea141caf8e27e",
    "06be5b8f02724ac19e5f36edc846a1b82bdd77a1c690284aebef625370808b41",
    "681100471db9c2ad7c3bd9aedce09546ba8da6246b227c438bbecdaa5b1ad15b",
    "037fbeaa2e0e5b498451201c346c963069cf3fdc73d5d501a66ed12928ab4288",
    "0edb479ef04c9fc69cf03c8d8112c686c265422ee4a389d73e6a906bd39153d2",
    "7bc828f4694d86e06774d8b0c9537f095bcd7266cce22dcc8d4053d1dbd77d3c",
    "e63955035596ac7532bd0abd2b5369755bef47a80c7c0f3883987fb61082a53c",
    "84efc418f8c36dd49af8b8c31df92ef4a2f8d9d755ae272608be144e3a15722d",
    "c028b79ca9b32f41f1293cbc0fac9b8a7e293fa5b7fc410c38d5d6cab23e20f2",
    "d48ce95277041069b71cf8cbd93eb62bae5ccf532ec468f21084e59645488361",
    "e85441c5c4c99d627e1f515eb1a089629e3e354681638f16117b44c964b78f07",
    "98e70ef9adcc58fc63911cf859189cdbd6dc9dffa62909b4bb6e17fd67475521",
    "e42589106bc579d0f7895d51fcc592efe86b36af157dc0be566a315411f0cce1",
    "5e0f3d3cf14994fe09d563d365261c3ecf964305a8a7100e6b32ddc4d574ca96",
    "b98ebfdf30fa9a87344e462f456802d1bfaab79f2941a92e313d76cf32596276",
    "0c99c3b2e0071126f323cbfa5760a841786c639557933964a134c9a736af62b8",
    "d64919f6eacba3fae79b4ef563cb236edd3f8cddcbc3fb5f5d3350857ebf8bad",
    "ab5fcca0c05a14131310e8a83f43fb0772aabbb6cb1c5841cb944a359fc4d4e3",
    "c571011c331dc9fbe805cb1b4d8056fd30fce1a3569c95bda803fca154820f34",
    "4f08bff1ed87ce116bb8e751e152a417d1dfe9a80dce0a0b4f326df5a09e0c95",
    "18fba0490a8ac176740955752ce4903f2fdbc906d8788392b637c3d61a0872c7",
    "fa5f8d36d9bf07152c95e6680ec2beb6976ff6cfed7768db4c0bdc1c792cfab6",
    "fa6635ac8f5044e22773058aad26f27e4f4cff882b765ec32b1afd850e44ca22",
    "0ebfaea0003031e66fc98a7d262ee6260b9855eb0b0e5ce35e011fcf8db5b307",
    "246c05d2c00af2ffb6b0d0d11c32fdbf6212b36475ac2a151297960095fd711a",
    "dd30f958f370135969b4b072af6a55d425e7f391bb48a13671e8ac6b0485b0e5",
    "65f36b6c7e6e2467f41e6db6f76ade640e7c61bf1002d0447eed02680350fb27",
    "91eddf8ec039ecf98c62ee1a080e6f9dca7c242f20bc937ca7670bc4957ea9b6",
    "d1bce54f7eea1696fad54da60cec705685da2205f6e7f538d1da3f7fc33efb8c",
    "fb4d694a4d8c6c2b7a1f75347c6d42904c5d3e45fa91aaf949658a48980e95e8",
    "6b612dc83c3f723b8199dbcbfaf1990b2947be15c3a6eb922a38bbfeacc46ce1",
};

static void test_sha256_every_length_to_64(void) {
    uint8_t bytes[64];
    pattern_fill(bytes, sizeof bytes);
    for (size_t n = 0; n <= 64; n++) {
        uint8_t digest[LC_SHA256_BYTES];
        lc_sha256(bytes, n, digest);
        if (!CHECK_DIGEST(digest, pattern_digests[n], "lc_sha256 of the pattern")) {
            _test_print_text("    of length ");
            lc_print_unsigned(TEST_FD, n);
            _test_print_text("\n");
        }
    }
}

/* --- SHA-256: pieces and offsets --- */

#define SPAN 200

/* The longest length cut at every byte: past the ends of two blocks. */
#define CUT_SPAN 130

/*
 * The bytes of every length up to SPAN, which ends 3 blocks and 8 bytes
 * in, at each offset from 0 to 7 of an aligned buffer, give the digest of
 * the same bytes in one aligned piece, so a load does not depend on the
 * alignment of its address.
 */
static void test_sha256_any_offset(void) {
    static _Alignas(64) uint8_t aligned[SPAN];
    static _Alignas(64) uint8_t shifted[SPAN + 8];
    pattern_fill(aligned, sizeof aligned);
    size_t mismatches = 0;
    for (size_t offset = 0; offset < 8; offset++) {
        lc_bytes_copy(shifted + offset, aligned, SPAN);
        for (size_t n = 0; n <= SPAN; n++) {
            uint8_t want[LC_SHA256_BYTES], got[LC_SHA256_BYTES];
            lc_sha256(aligned, n, want);
            lc_sha256(shifted + offset, n, got);
            if (lc_bytes_compare(want, got, sizeof want) != 0 && mismatches++ == 0) {
                _test_print_text("  first mismatch: offset ");
                lc_print_unsigned(TEST_FD, offset);
                _test_print_text(", length ");
                lc_print_unsigned(TEST_FD, n);
                _test_print_text("\n");
            }
        }
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);
}

/*
 * Every length up to CUT_SPAN, cut in two at every byte, gives the digest
 * of one piece, and so do the lengths of three_cuts, at the room for the
 * padding in one block and past the ends of one and two blocks, cut in
 * three at every pair of bytes: so a piece may end anywhere in a block,
 * and a piece that fills the block in progress, or does not, hands on
 * what is left.
 */
static void test_sha256_cut_at_every_byte(void) {
    static uint8_t bytes[CUT_SPAN];
    pattern_fill(bytes, sizeof bytes);
    size_t mismatches = 0, cases = 0;
    for (size_t n = 0; n <= CUT_SPAN; n++) {
        uint8_t want[LC_SHA256_BYTES];
        lc_sha256(bytes, n, want);
        for (size_t cut = 0; cut <= n; cut++) {
            uint8_t got[LC_SHA256_BYTES];
            lc_sha256_context context;
            lc_sha256_start(&context);
            lc_sha256_add(&context, bytes, cut);
            lc_sha256_add(&context, bytes + cut, n - cut);
            lc_sha256_finish(&context, got);
            cases++;
            if (lc_bytes_compare(want, got, sizeof want) != 0 && mismatches++ == 0) {
                _test_print_text("  first mismatch: length ");
                lc_print_unsigned(TEST_FD, n);
                _test_print_text(", cut at ");
                lc_print_unsigned(TEST_FD, cut);
                _test_print_text("\n");
            }
        }
    }
    static const size_t three_cuts[] = { 55, 56, 64, 65, 129 };
    _Static_assert(129 <= CUT_SPAN, "three_cuts fits in bytes");
    for (size_t k = 0; k < sizeof three_cuts / sizeof three_cuts[0]; k++) {
        size_t n = three_cuts[k];
        uint8_t want[LC_SHA256_BYTES];
        lc_sha256(bytes, n, want);
        for (size_t first = 0; first <= n; first++) {
            for (size_t second = first; second <= n; second++) {
                uint8_t got[LC_SHA256_BYTES];
                lc_sha256_context context;
                lc_sha256_start(&context);
                lc_sha256_add(&context, bytes, first);
                lc_sha256_add(&context, bytes + first, second - first);
                lc_sha256_add(&context, bytes + second, n - second);
                lc_sha256_finish(&context, got);
                cases++;
                if (lc_bytes_compare(want, got, sizeof want) != 0 && mismatches++ == 0) {
                    _test_print_text("  first mismatch: length ");
                    lc_print_unsigned(TEST_FD, n);
                    _test_print_text(", cuts at ");
                    lc_print_unsigned(TEST_FD, first);
                    _test_print_text(" and ");
                    lc_print_unsigned(TEST_FD, second);
                    _test_print_text("\n");
                }
            }
        }
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);
    TEST_ASSERT(cases > 0);
}

/* --- SHA-256: what finish leaves, and contexts of any content --- */

/* After lc_sha256_finish the context is a new one: byte for byte what
 * lc_sha256_start leaves, with no byte of the message left in it, so the
 * next add begins a message, and a finish right away gives the digest of
 * no bytes. */
static void test_sha256_finish_begins_a_new_hash(void) {
    lc_sha256_context context, fresh;
    lc_bytes_fill(&fresh, 0x5a, sizeof fresh);
    lc_sha256_start(&fresh);
    uint8_t digest[LC_SHA256_BYTES];
    uint8_t secret[100];
    lc_bytes_fill(secret, 0xc3, sizeof secret);

    lc_sha256_start(&context);
    lc_sha256_add(&context, secret, sizeof secret);
    lc_sha256_finish(&context, digest);
    TEST_ASSERT_EQ(lc_bytes_compare(&context, &fresh, sizeof context), 0);

    lc_sha256_add(&context, "abc", 3);
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, abc_digest, "\"abc\" added after a finish");
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, empty_digest, "a second finish in a row");

    /* A start in the middle of a message drops it. */
    lc_sha256_add(&context, secret, 77);
    lc_sha256_start(&context);
    lc_sha256_add(&context, "abc", 3);
    lc_sha256_finish(&context, digest);
    CHECK_DIGEST(digest, abc_digest, "\"abc\" after a start that dropped 77 bytes");
}

/*
 * Whatever a context holds, add and finish write only inside it and the
 * digest: the block in progress is always length % 64. A context of all
 * ones, whose length says 63 bytes wait in its block, ends at a guard
 * page, with the digest right before it, and every length up to 130 is
 * added to it. The digests are of no message, but nothing faults. A
 * message of 2^61 bytes or more is padded with its length in bits modulo
 * 2^64.
 */
static void test_sha256_any_context_stays_in_bounds(void) {
    size_t page = 0;
    uint8_t *area = guarded_page(&page);
    TEST_REQUIRE(area != NULL);
    lc_sha256_context *context = (lc_sha256_context *)(area + page - sizeof *context);
    uint8_t *digest = area + page - sizeof *context - LC_SHA256_BYTES;
    uint8_t bytes[130];
    pattern_fill(bytes, sizeof bytes);
    for (size_t n = 0; n <= sizeof bytes; n++) {
        lc_bytes_fill(context, 0xff, sizeof *context);
        lc_sha256_add(context, bytes, n);
        lc_sha256_finish(context, digest);
    }
    /* A message of 2^61 - 1 bytes then 2: its length in bits wraps. */
    lc_sha256_start(context);
    context->length = ((uint64_t)1 << 61) - 1;
    lc_sha256_add(context, bytes, 2);
    TEST_ASSERT_EQ(context->length, ((uint64_t)1 << 61) + 1);
    lc_sha256_finish(context, digest);
    TEST_ASSERT_EQ(context->length, (uint64_t)0);
}

/*
 * No byte before or after the input is read, nor written past the digest
 * or the hex: the bytes lie at the start, then at the end, of a page
 * between guard pages, for every length up to SPAN, and the digest and
 * hex end on the guard page after.
 */
static void test_sha256_reads_and_writes_only_its_bytes(void) {
    size_t page = 0;
    uint8_t *area = guarded_page(&page);
    TEST_REQUIRE(area != NULL);
    TEST_REQUIRE(page >= 2 * SPAN);
    static uint8_t bytes[SPAN];
    pattern_fill(bytes, sizeof bytes);
    size_t mismatches = 0;
    for (size_t n = 0; n <= SPAN; n++) {
        uint8_t want[LC_SHA256_BYTES], got[LC_SHA256_BYTES];
        lc_sha256(bytes, n, want);

        lc_bytes_copy(area, bytes, n);
        lc_sha256(area, n, got);
        if (lc_bytes_compare(want, got, sizeof want) != 0) mismatches++;

        uint8_t *end = area + page;
        lc_bytes_copy(end - n, bytes, n);
        lc_sha256_context context;
        lc_sha256_start(&context);
        lc_sha256_add(&context, end - n, n);
        uint8_t *digest = end - LC_SHA256_BYTES;
        lc_sha256_finish(&context, digest);
        if (lc_bytes_compare(want, digest, sizeof want) != 0) mismatches++;
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);

    uint8_t digest[LC_SHA256_BYTES];
    lc_sha256("abc", 3, digest);
    char *hex = (char *)area + page - (LC_SHA256_HEX + 1);
    lc_sha256_hex(digest, hex);
    TEST_ASSERT_STR_EQ(hex, lc_string_length(hex), abc_digest, LC_SHA256_HEX);
}

/* --- SHA-256 in hex --- */

static void test_sha256_hex(void) {
    uint8_t digest[LC_SHA256_BYTES];
    char hex[LC_SHA256_HEX + 2];

    lc_bytes_fill(hex, '#', sizeof hex);
    from_hex(abc_digest, digest, LC_SHA256_BYTES);
    lc_sha256_hex(digest, hex);
    TEST_ASSERT_STR_EQ(hex, LC_SHA256_HEX, abc_digest, LC_SHA256_HEX);
    TEST_ASSERT_EQ(hex[LC_SHA256_HEX], '\0');
    TEST_ASSERT_EQ(hex[LC_SHA256_HEX + 1], '#');

    /* Each byte value, high digit first, in lowercase. */
    static const char digits[] = "0123456789abcdef";
    for (size_t first = 0; first < 256; first += LC_SHA256_BYTES) {
        for (size_t i = 0; i < LC_SHA256_BYTES; i++)
            digest[i] = (uint8_t)(first + i);
        lc_sha256_hex(digest, hex);
        for (size_t i = 0; i < LC_SHA256_BYTES; i++) {
            TEST_ASSERT_EQ(hex[2 * i], digits[digest[i] >> 4]);
            TEST_ASSERT_EQ(hex[2 * i + 1], digits[digest[i] & 0xf]);
        }
        TEST_ASSERT_EQ(hex[LC_SHA256_HEX], '\0');
        TEST_ASSERT(lc_sha256_hex_valid(hex, LC_SHA256_HEX));
    }
}

static void test_sha256_hex_valid(void) {
    char text[80];

    TEST_ASSERT(lc_sha256_hex_valid(abc_digest, LC_SHA256_HEX));
    TEST_ASSERT(lc_sha256_hex_valid(empty_digest, LC_SHA256_HEX));
    lc_bytes_fill(text, '0', LC_SHA256_HEX);
    TEST_ASSERT(lc_sha256_hex_valid(text, LC_SHA256_HEX));
    lc_bytes_fill(text, 'f', LC_SHA256_HEX);
    TEST_ASSERT(lc_sha256_hex_valid(text, LC_SHA256_HEX));

    /* Each byte value at each place: only '0' to '9' and 'a' to 'f' pass,
     * so an uppercase digit, a 'g', a space, a newline and a NUL do not. */
    size_t wrong = 0;
    for (size_t at = 0; at < LC_SHA256_HEX; at++) {
        for (uint32_t c = 0; c < 256; c++) {
            lc_bytes_copy(text, abc_digest, LC_SHA256_HEX);
            text[at] = (char)c;
            bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            if (lc_sha256_hex_valid(text, LC_SHA256_HEX) != digit) wrong++;
        }
    }
    TEST_ASSERT_EQ(wrong, (size_t)0);

    /* Uppercase, as some tools print it. */
    static const char upper[] = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
    TEST_ASSERT(!lc_sha256_hex_valid(upper, LC_SHA256_HEX));

    /* A "sha256:" prefix, as a descriptor's digest has: the caller takes
     * it off. */
    static const char prefixed[] =
        "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    TEST_ASSERT(!lc_sha256_hex_valid(prefixed, sizeof prefixed - 1));
    TEST_ASSERT(lc_sha256_hex_valid(prefixed + 7, sizeof prefixed - 8));

    /* 63 and 65 digits, and 0. */
    TEST_ASSERT(!lc_sha256_hex_valid(abc_digest, LC_SHA256_HEX - 1));
    lc_bytes_copy(text, abc_digest, LC_SHA256_HEX);
    text[LC_SHA256_HEX] = 'a';
    TEST_ASSERT(!lc_sha256_hex_valid(text, LC_SHA256_HEX + 1));
    text[LC_SHA256_HEX] = '\n';
    TEST_ASSERT(!lc_sha256_hex_valid(text, LC_SHA256_HEX + 1));
    text[LC_SHA256_HEX] = '\0';
    TEST_ASSERT(!lc_sha256_hex_valid(text, LC_SHA256_HEX + 1));
    TEST_ASSERT(!lc_sha256_hex_valid("", 0));
    TEST_ASSERT(!lc_sha256_hex_valid(NULL, 0));
    TEST_ASSERT(!lc_sha256_hex_valid(NULL, LC_SHA256_HEX));

    /* It reads no byte past the length: the digits end at a guard page,
     * and none follows them, not even a NUL. */
    size_t page = 0;
    uint8_t *area = guarded_page(&page);
    TEST_REQUIRE(area != NULL);
    char *end = (char *)area + page;
    lc_bytes_copy(end - LC_SHA256_HEX, abc_digest, LC_SHA256_HEX);
    TEST_ASSERT(lc_sha256_hex_valid(end - LC_SHA256_HEX, LC_SHA256_HEX));
    end[-1] = 'D';
    TEST_ASSERT(!lc_sha256_hex_valid(end - LC_SHA256_HEX, LC_SHA256_HEX));
}

/* --- CRC-32 --- */

/* The CRC-32 of the length bytes at data after crc, one bit at a time, as
 * ISO 3309 defines it. */
static uint32_t crc32_by_bits(uint32_t crc, const uint8_t *data, size_t length) {
    uint32_t c = ~crc;
    for (size_t i = 0; i < length; i++) {
        c ^= data[i];
        for (int bit = 0; bit < 8; bit++)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

/* The check value of the CRC catalogues, and the CRCs that zlib's crc32()
 * and gzip give. */
static void test_crc32_check_value(void) {
    TEST_ASSERT_EQ(lc_crc32_add(0, "123456789", 9), (uint32_t)0xcbf43926);
    TEST_ASSERT_EQ(lc_crc32_add(0, "abc", 3), (uint32_t)0x352441c2);
    TEST_ASSERT_EQ(lc_crc32_add(0, "a", 1), (uint32_t)0xe8b7be43);
    TEST_ASSERT_EQ(lc_crc32_add(0, "", 0), (uint32_t)0);
    TEST_ASSERT_EQ(lc_crc32_add(0, NULL, 0), (uint32_t)0);
    TEST_ASSERT_EQ(lc_crc32_add(0xcbf43926, NULL, 0), (uint32_t)0xcbf43926);
    TEST_ASSERT_EQ(lc_crc32_add(0, "The quick brown fox jumps over the lazy dog", 43),
                   (uint32_t)0x414fa339);

    /* Chained: the CRC of one piece and then the next is that of both. */
    TEST_ASSERT_EQ(lc_crc32_add(lc_crc32_add(0, "1234", 4), "56789", 5), (uint32_t)0xcbf43926);
    static const char check[] = "123456789";
    uint32_t crc = 0;
    for (size_t i = 0; i < 9; i++)
        crc = lc_crc32_add(crc, check + i, 1);
    TEST_ASSERT_EQ(crc, (uint32_t)0xcbf43926);
}

/*
 * Every entry of the eight tables: each byte value at each of the eight
 * places of a word of 8 bytes, and of the second word of 16, the rest
 * zeros, after a crc of 0 and of another value, gives the CRC of one bit
 * at a time. The CRC is linear, so with every entry right, every input is.
 */
static void test_crc32_every_table_entry(void) {
    static const uint32_t starts[] = { 0, 0xcbf43926, 0xffffffff };
    size_t mismatches = 0;
    for (size_t s = 0; s < sizeof starts / sizeof starts[0]; s++) {
        for (size_t place = 0; place < 16; place++) {
            for (uint32_t value = 0; value < 256; value++) {
                uint8_t word[16] = { 0 };
                word[place] = (uint8_t)value;
                size_t length = place < 8 ? 8 : 16;
                uint32_t want = crc32_by_bits(starts[s], word, length);
                uint32_t got = lc_crc32_add(starts[s], word, length);
                if (want != got && mismatches++ == 0) {
                    _test_print_text("  first mismatch: byte ");
                    lc_print_unsigned(TEST_FD, value);
                    _test_print_text(" at place ");
                    lc_print_unsigned(TEST_FD, place);
                    _test_print_text(" of ");
                    lc_print_unsigned(TEST_FD, length);
                    _test_print_text("\n");
                }
            }
        }
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);
}

/* Every length up to SPAN at each offset from 0 to 7 gives the CRC of one
 * bit at a time, and so does each length cut in two at every byte, at one
 * of the offsets, n % 8 for length n. */
static void test_crc32_any_offset_and_cut(void) {
    static _Alignas(64) uint8_t aligned[SPAN];
    static _Alignas(64) uint8_t shifted[SPAN + 8];
    pattern_fill(aligned, sizeof aligned);
    size_t mismatches = 0;
    for (size_t offset = 0; offset < 8; offset++) {
        lc_bytes_copy(shifted + offset, aligned, SPAN);
        for (size_t n = 0; n <= SPAN; n++) {
            uint32_t want = crc32_by_bits(0, aligned, n);
            if (lc_crc32_add(0, shifted + offset, n) != want) mismatches++;
            if (n % 8 != offset) continue;
            for (size_t cut = 0; cut <= n; cut++) {
                uint32_t crc = lc_crc32_add(0, shifted + offset, cut);
                crc = lc_crc32_add(crc, shifted + offset + cut, n - cut);
                if (crc != want) mismatches++;
            }
        }
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);
}

/* No byte before or after the input is read: the bytes lie at the start,
 * then at the end, of a page between guard pages, for every length up to
 * SPAN. */
static void test_crc32_reads_only_its_bytes(void) {
    size_t page = 0;
    uint8_t *area = guarded_page(&page);
    TEST_REQUIRE(area != NULL);
    TEST_REQUIRE(page >= 2 * SPAN);
    static uint8_t bytes[SPAN];
    pattern_fill(bytes, sizeof bytes);
    size_t mismatches = 0;
    for (size_t n = 0; n <= SPAN; n++) {
        uint32_t want = crc32_by_bits(0, bytes, n);
        lc_bytes_copy(area, bytes, n);
        if (lc_crc32_add(0, area, n) != want) mismatches++;
        lc_bytes_copy(area + page - n, bytes, n);
        if (lc_crc32_add(0, area + page - n, n) != want) mismatches++;
    }
    TEST_ASSERT_EQ(mismatches, (size_t)0);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_sha256_nist_examples);
    TEST_RUN(test_sha256_a_million_a);
    TEST_RUN(test_sha256_nist_short_messages);
    TEST_RUN(test_sha256_every_length_to_64);
    TEST_RUN(test_sha256_any_offset);
    TEST_RUN(test_sha256_cut_at_every_byte);
    TEST_RUN(test_sha256_finish_begins_a_new_hash);
    TEST_RUN(test_sha256_any_context_stays_in_bounds);
    TEST_RUN(test_sha256_reads_and_writes_only_its_bytes);
    TEST_RUN(test_sha256_hex);
    TEST_RUN(test_sha256_hex_valid);
    TEST_RUN(test_crc32_check_value);
    TEST_RUN(test_crc32_every_table_entry);
    TEST_RUN(test_crc32_any_offset_and_cut);
    TEST_RUN(test_crc32_reads_only_its_bytes);
    return test_main();
}
