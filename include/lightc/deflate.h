#ifndef LIGHTC_DEFLATE_H
#define LIGHTC_DEFLATE_H

#include "types.h"

/*
 * Decoding DEFLATE (RFC 1951) and gzip (RFC 1952), as a stream.
 *
 * DEFLATE is the compression of gzip, zip and PNG: blocks of bytes stored
 * as they are, or coded with Huffman codes, fixed or the block's own, as
 * literal bytes and matches that repeat bytes up to 32 KiB back. gzip
 * wraps it in members: a header, the DEFLATE data and a trailer with the
 * CRC-32 and the size of what it unpacks to. A container runtime unpacks
 * an image's gzip layers with it, in a process whose seccomp filter allows
 * little more than read and write.
 *
 * The caller owns all the decoder's state, an lc_inflate_state of about 39
 * KiB, its 32 KiB window included, and passes input and output buffers of
 * any size, 0 too, to lc_inflate_step, which decodes what it can and says
 * how far it got:
 *
 *   lc_inflate_state *state = ...;   // static, on a thread's stack or allocated
 *   lc_inflate_start(state, LC_INFLATE_GZIP);
 *   uint8_t in[65536], out[65536];
 *   size_t have = 0, at = 0;
 *   bool last = false;
 *   for (;;) {
 *       if (at == have && !last) {
 *           lc_sysret n = lc_kernel_read_retry(fd, in, sizeof in);
 *           if (n < 0) return lc_err((int32_t)-n);
 *           have = (size_t)n, at = 0, last = n == 0;
 *       }
 *       size_t consumed, produced;
 *       lc_result r = lc_inflate_step(state, in + at, have - at, last,
 *                                     out, sizeof out, &consumed, &produced);
 *       at += consumed;
 *       ... write the produced bytes at out ...
 *       if (r.error) return r;   // LC_ERR_BADMSG: state->error_offset says where
 *       if (r.value == LC_INFLATE_DONE) break;
 *   }
 *
 * It makes no system call, allocates nothing and keeps no state but the
 * caller's: a signal handler or the child of a raw clone may call it, and
 * threads may decode at once, each with a state of its own. It reads no
 * byte outside the input it is given and writes none outside the output
 * room and the state, whatever the input holds: a corrupt or hostile
 * stream gives LC_ERR_BADMSG, never a read or write out of bounds, and no
 * step loops without consuming input or producing output.
 *
 * It is table-driven: each block's codes are made into tables in the
 * state, a lookup of 10 bits for a literal or length and of 8 for a
 * distance, and a code longer than that walks the canonical code from
 * there. zlib's framing (RFC 1950, with Adler-32) is not read: a zlib
 * stream is two bytes of header, raw DEFLATE and four of Adler-32.
 */

/* What lc_inflate_start decodes. */
typedef enum {
    LC_INFLATE_RAW = 1,     /* raw DEFLATE, RFC 1951: blocks and nothing around them */
    LC_INFLATE_GZIP = 2     /* gzip, RFC 1952: one member or more, then only zeros */
} lc_inflate_format;

/* What lc_inflate_step says, in its .value, when it succeeds. */
typedef enum {
    LC_INFLATE_NEEDS_INPUT = 1, /* it consumed all its input, and the stream goes on */
    LC_INFLATE_NEEDS_ROOM = 2,  /* it filled all its output room, and has more to write */
    LC_INFLATE_DONE = 3         /* the stream has ended, and was whole and right */
} lc_inflate_status;

/*
 * A decoding in progress: lc_inflate_start begins one, lc_inflate_step
 * feeds it.
 *
 * It is a plain struct, 39,792 bytes on both arches, with nothing to free:
 * static, in an allocation or on a stack big enough. Its fields are
 * lightc's, but for the first three, which a program may read:
 *
 *   input_total    the bytes lc_inflate_step has consumed since the start
 *   output_total   the bytes it has produced since the start
 *   error_offset   after LC_ERR_BADMSG, where the stream is wrong: the
 *                  offset from the first byte of input, counted as
 *                  input_total counts, of the byte that holds the last bit
 *                  the decoder read when it found the error. The decoder
 *                  reads each field of the stream whole before it judges
 *                  it, so that is the byte where the wrong field ends: the
 *                  second bit of a block type of 3, the last bit of a
 *                  distance that reaches too far back, the fourth byte of
 *                  a CRC-32 that does not match. When the input ends
 *                  before the stream does, it is the length of the input,
 *                  the offset of the first byte missing.
 *
 * The rest is the bit buffer, the mode and the field in progress, the
 * Huffman tables of the block being decoded, the code lengths they are
 * made from, and the window of the last 32 KiB of output, which a match
 * can reach back into across steps. The state is trusted and the input is
 * not: no input makes a step reach outside its buffers and the state, but
 * a state that lc_inflate_start did not begin, or whose fields but the
 * three above a program changed, may.
 */
typedef struct {
    uint64_t input_total;
    uint64_t output_total;
    uint64_t error_offset;

    uint64_t bits;              /* bits read and not yet used, the next lowest */
    uint64_t member_output;     /* bytes of output of the member in progress */
    uint64_t input_end;         /* where the input marked last ends, or UINT64_MAX */
    uint32_t bit_count;         /* how many bits bits holds */
    uint32_t mode;              /* what the decoder reads next */
    int32_t  error;             /* the error a failed step returns again */
    uint32_t format;            /* LC_INFLATE_RAW or LC_INFLATE_GZIP */
    uint32_t final_block;       /* 1 when the block in progress is the last */
    uint32_t tables;            /* what the tables hold: no code, the fixed, a block's */
    uint32_t crc;               /* of the gzip header so far, then of the member's output */
    uint32_t window_next;       /* where the next byte of output goes in window */
    uint32_t length;            /* left of a match, a stored block or a header field */
    uint32_t distance;          /* of the match in progress */
    uint32_t extra;             /* extra bits of the length or distance in progress */
    uint32_t value;             /* a field of bytes read so far */
    uint32_t have;              /* how many parts of the field in progress are in */
    uint32_t gzip_flags;        /* FLG of the member's header */
    uint16_t literal_codes;     /* HLIT + 257 */
    uint16_t distance_codes;    /* HDIST + 1 */
    uint16_t length_codes;      /* HCLEN + 4 */
    uint16_t reserved;
    uint16_t literal_first[16]; /* by length, the first code past the table's 10 bits */
    uint16_t literal_count[16];
    uint16_t literal_index[16];
    uint16_t distance_first[16];
    uint16_t distance_count[16];
    uint16_t distance_index[16];
    uint32_t literal_table[1024];
    uint32_t distance_table[256];
    uint32_t literal_long[288];
    uint32_t distance_long[32];
    uint8_t  lengths[320];
    uint8_t  window[32768];
} lc_inflate_state;

/*
 * Begin decoding format in state, from its first byte.
 *
 * LC_INFLATE_RAW reads raw DEFLATE: blocks, the last of which ends the
 * stream. LC_INFLATE_GZIP reads gzip: a member, and after it more members,
 * which decode as one stream, or zeros, which are skipped, as gzip -dc
 * does, to the end of the input. Whatever state held before is dropped.
 * Any other format makes every step of state return LC_ERR_INVAL.
 *
 * It sets only the fields that say where decoding stands, not the tables
 * or the window, which a step fills before it reads them, so it is cheap
 * enough to call for each stream.
 */
[[gnu::nonnull(1)]]
void lc_inflate_start(lc_inflate_state *state, lc_inflate_format format);

/*
 * Decode what it can of the input_size bytes at input into the
 * output_size bytes of room at output, and say whether the stream needs
 * input, needs room or has ended.
 *
 * *consumed is the count of input bytes it consumed, the first of the
 * ones given, and *produced the count of output bytes it wrote, at the
 * start of the room; the next step takes the input after the consumed
 * bytes, and the room may be the same buffer again, as the decoder keeps
 * the last 32 KiB of output in the state. Bytes it consumed but could not
 * use yet, such as half of a Huffman code, it keeps in the state too: a
 * stream fed one byte at a time decodes as it does in one piece, and so
 * it does into one byte of room at a time.
 *
 * On success .value is:
 *
 *   LC_INFLATE_NEEDS_INPUT  it consumed all input_size bytes and the
 *                           stream goes on: give it the next input.
 *   LC_INFLATE_NEEDS_ROOM   it wrote all output_size bytes and has more:
 *                           give it room, and the input it did not consume.
 *   LC_INFLATE_DONE         the stream has ended. Raw DEFLATE ends with its
 *                           last block, and *consumed then stops at the
 *                           byte that holds the block's last bit, so what
 *                           follows the stream, as in a zip file, is left
 *                           to the caller. gzip ends only at the end of the
 *                           input, once the caller has marked it: every
 *                           member's header and trailer checked, then
 *                           nothing or only zero bytes.
 *
 * last_input says that the stream's input ends with the input_size bytes
 * at input: no more will follow them. The state keeps where that is, and
 * from then on a stream that needs input past it is corrupt, and gzip may
 * end there after a member. A step that stops before it, for want of
 * room, leaves the rest to the steps after, which may take it in pieces of
 * any size, marked or not; a later mark moves the end to that step's.
 * Until the first mark, the end of the input is only the end of a step's.
 *
 * LC_ERR_BADMSG says the stream is corrupt, and state->error_offset where:
 *
 *   - a code that is over-subscribed, or incomplete, but for the two that
 *     RFC 1951 allows: a literal/length or distance code of a single
 *     symbol of length 1, whose other code of one bit is an error, and a
 *     distance code of no symbol, after which any match is an error;
 *   - a block type of 3; a dynamic block with more than 286 literal/length
 *     codes or 30 distance codes; a code-length repeat of the length
 *     before with none before it, or a repeat past the last length; a
 *     literal/length code with no end-of-block;
 *   - a literal/length code of 286 or 287, or a distance code of 30 or 31,
 *     which DEFLATE does not define; a distance that reaches before the
 *     start of the output of its stream or gzip member;
 *   - a stored block whose length and its complement disagree;
 *   - in gzip, a header without 31, 139 and method 8, with a reserved flag
 *     set or a header CRC that does not match; a trailer whose CRC-32 or
 *     size, modulo 2^32, is not the member's; a byte after a member that
 *     is neither a zero nor the first of another member, or a byte other
 *     than zero after a zero, which gzip -dc warns of, or fails on, and
 *     exits with status 2 or 1;
 *   - input that ends before the stream does, once marked.
 *
 * On an error, *consumed and *produced say how far it got, and the output
 * it wrote is what the stream gave up to there. Once a step has failed or
 * said LC_INFLATE_DONE, every further step returns the same, consumes and
 * produces nothing and reads and writes no byte of input or output.
 * LC_ERR_INVAL says state was begun with no format lc_inflate_start knows.
 *
 * A step makes no system call. Its work grows with the bytes it consumes
 * and produces and with the block headers among them, for each of which
 * it builds tables of a fixed size; a step that can consume and produce
 * nothing, as with no input and no room, returns at once.
 *
 * input may be NULL when input_size is 0, and output when output_size is
 * 0. Neither may overlap the other or state.
 */
[[nodiscard, gnu::nonnull(1, 7, 8)]]
lc_result lc_inflate_step(lc_inflate_state *state, const void *input, size_t input_size,
                          bool last_input, void *output, size_t output_size,
                          size_t *consumed, size_t *produced);

#endif /* LIGHTC_DEFLATE_H */
