/*
 * inflate-speed: how fast lc_inflate_step of <lightc/deflate.h> decodes.
 * ninja inflate-speed builds it, for the arch and mode configure chose, as
 * build/inflate-speed; neither ninja nor ninja test does.
 *
 *   build/inflate-speed [-r] FILE...
 *       Reads each file whole, gzip or with -r raw DEFLATE, and decodes it
 *       five times two ways: in one step, from all its bytes into room for
 *       all its output, and in steps of 64 KiB of input into the same 64
 *       KiB of room, as a program that writes what it decodes to a pipe
 *       would. For each way it prints the best of the five in MB/s of
 *       output (10^6 bytes a second), and then the output's size and
 *       SHA-256, which sha256sum of gzip -dc's output must match.
 *
 *   build/inflate-speed -c [-r] < FILE.gz > FILE
 *       Decodes standard input to standard output in steps of 64 KiB, as
 *       gzip -dc does, for timing the whole program against it:
 *
 *         time build/inflate-speed -c < big.tar.gz > /dev/null
 *         time gzip -dc < big.tar.gz > /dev/null
 *
 * It exits 1 when a stream is corrupt, saying where, and 2 when a file
 * cannot be read or memory allocated.
 */

#include <lightc/deflate.h>
#include <lightc/digest.h>
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/io.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/time.h>

#define PIECE ((size_t)65536)

static lc_inflate_state state;
static uint8_t in_piece[PIECE], out_piece[PIECE];

static bool is(const char *arg, const char *flag) {
    return lc_string_equal(arg, lc_string_length(arg), flag, lc_string_length(flag));
}

static void say_corrupt(const char *name, lc_result r) {
    if (r.error == LC_ERR_BADMSG)
        LC_PRINT_LINE(STDERR, "inflate-speed: ", name, ": corrupt at byte ", state.error_offset);
    else
        LC_PRINT_LINE(STDERR, "inflate-speed: ", name, ": ", lc_error_name(r.error));
}

/* -c: standard input to standard output, a piece at a time. */
static int stream(lc_inflate_format format) {
    lc_inflate_start(&state, format);
    size_t have = 0, at = 0;
    bool last = false;
    for (;;) {
        if (at == have && !last) {
            lc_sysret n = lc_kernel_read_retry(STDIN, in_piece, PIECE);
            if (n < 0) {
                LC_PRINT_LINE(STDERR, "inflate-speed: cannot read: ", lc_error_name((int32_t)-n));
                return 2;
            }
            have = (size_t)n;
            at = 0;
            last = n == 0;
        }
        size_t consumed, produced;
        lc_result r = lc_inflate_step(&state, in_piece + at, have - at, last, out_piece, PIECE, &consumed,
                                      &produced);
        at += consumed;
        if (produced > 0 && lc_kernel_write_all(STDOUT, out_piece, produced) < 0) {
            LC_PRINT_LINE(STDERR, "inflate-speed: cannot write");
            return 2;
        }
        if (r.error) {
            say_corrupt("standard input", r);
            return 1;
        }
        if (r.value == LC_INFLATE_DONE) return 0;
    }
}

/*
 * Decode the size bytes at data in steps of PIECE into out_piece, adding
 * the output to sha when it is not NULL. Returns the output's size, or
 * the error.
 */
static lc_result by_pieces(lc_inflate_format format, const uint8_t *data, size_t size, lc_sha256_context *sha) {
    lc_inflate_start(&state, format);
    size_t at = 0;
    for (;;) {
        size_t n = size - at < PIECE ? size - at : PIECE, consumed, produced;
        lc_result r = lc_inflate_step(&state, data + at, n, at + n == size, out_piece, PIECE, &consumed,
                                      &produced);
        at += consumed;
        if (sha != NULL) lc_sha256_add(sha, out_piece, produced);
        if (r.error) return r;
        if (r.value == LC_INFLATE_DONE) return lc_ok((int64_t)state.output_total);
    }
}

/* Decode the size bytes at data in one step into the room at out. */
static lc_result whole(lc_inflate_format format, const uint8_t *data, size_t size, uint8_t *out, size_t room) {
    lc_inflate_start(&state, format);
    size_t consumed, produced;
    lc_result r = lc_inflate_step(&state, data, size, true, out, room, &consumed, &produced);
    if (r.error) return r;
    if (r.value != LC_INFLATE_DONE) return lc_err(LC_ERR_INVAL);
    return lc_ok((int64_t)produced);
}

/* MB/s of output from the best of five nanosecond counts. */
static uint64_t megabytes_a_second(uint64_t bytes, int64_t best) {
    return best > 0 ? bytes * 1000 / (uint64_t)best : 0;
}

static int time_file(const char *name, lc_inflate_format format) {
    uint8_t *data = NULL;
    size_t size = 0;
    lc_result r = lc_file_read_all(name, &data, &size);
    if (r.error) {
        LC_PRINT_LINE(STDERR, "inflate-speed: cannot read ", name, ": ", lc_error_name(r.error));
        return 2;
    }
    lc_sha256_context sha;
    lc_sha256_start(&sha);
    r = by_pieces(format, data, size, &sha);
    if (r.error) {
        say_corrupt(name, r);
        return 1;
    }
    size_t out_size = (size_t)r.value;
    uint8_t digest[LC_SHA256_BYTES];
    char hex[LC_SHA256_HEX + 1];
    lc_sha256_finish(&sha, digest);
    lc_sha256_hex(digest, hex);

    lc_result_ptr room = lc_heap_allocate(out_size + 1);
    if (room.error) {
        LC_PRINT_LINE(STDERR, "inflate-speed: cannot allocate ", (uint64_t)out_size + 1, " bytes");
        return 2;
    }
    int64_t best_whole = INT64_MAX, best_pieces = INT64_MAX;
    for (int run = 0; run < 5; run++) {
        int64_t start = lc_time_now_ns(LC_CLOCK_MONOTONIC);
        r = whole(format, data, size, room.value, out_size + 1);
        int64_t ns = lc_time_now_ns(LC_CLOCK_MONOTONIC) - start;
        if (r.error || (size_t)r.value != out_size) {
            LC_PRINT_LINE(STDERR, "inflate-speed: ", name, ": one step did not give what steps of 64 KiB did");
            return 1;
        }
        if (ns < best_whole) best_whole = ns;
        start = lc_time_now_ns(LC_CLOCK_MONOTONIC);
        r = by_pieces(format, data, size, NULL);
        ns = lc_time_now_ns(LC_CLOCK_MONOTONIC) - start;
        if (r.error) return 1;
        if (ns < best_pieces) best_pieces = ns;
    }
    uint8_t check[LC_SHA256_BYTES];
    lc_sha256(room.value, out_size, check);
    if (lc_bytes_compare(check, digest, sizeof digest) != 0) {
        LC_PRINT_LINE(STDERR, "inflate-speed: ", name, ": one step's output differs from 64 KiB steps'");
        return 1;
    }
    LC_PRINT_LINE(STDOUT, name, ": in one step ", megabytes_a_second(out_size, best_whole),
                  " MB/s, in steps of 64 KiB ", megabytes_a_second(out_size, best_pieces), " MB/s");
    LC_PRINT_LINE(STDOUT, hex, "  ", (uint64_t)out_size, " bytes");
    lc_heap_free(room.value);
    lc_heap_free(data);
    return 0;
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    bool to_stdout = false;
    lc_inflate_format format = LC_INFLATE_GZIP;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (is(argv[i], "-c")) to_stdout = true;
        else if (is(argv[i], "-r")) format = LC_INFLATE_RAW;
        else break;
    }
    if (to_stdout && i == argc) return stream(format);
    if (to_stdout || i == argc || argv[i][0] == '-') {
        LC_PRINT_LINE(STDERR, "usage: inflate-speed [-r] FILE... | -c [-r] < FILE > OUTPUT");
        return 2;
    }
    int status = 0;
    for (; i < argc; i++) {
        int s = time_file(argv[i], format);
        if (s > status) status = s;
    }
    return status;
}
