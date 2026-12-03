/*
 * fuzz_inflate — lightc's DEFLATE and gzip decoder, <lightc/deflate.h>,
 * against zlib's inflate, and against itself.
 *
 * The input chooses a format, raw DEFLATE or gzip, the sizes of the
 * pieces of input and of output room, and the stream. The target decodes
 * the stream three ways:
 *
 *   zlib     inflate, all the input at once, with windowBits -15 for raw
 *            DEFLATE and 31 for gzip, into room that grows as it fills.
 *            zlib stops after one gzip member, so when Z_STREAM_END leaves
 *            input the target calls inflateReset and decodes on: a member
 *            after another decodes as part of one stream, as gzip -dc and
 *            lightc decode it (but see TRAILING-ZEROS and TRAILING-BYTES
 *            below). zlib reports no error for input cut short, only a
 *            Z_BUF_ERROR when it can go no further: the target counts a
 *            stream that never reached Z_STREAM_END as one zlib failed to
 *            decode (CUT-SHORT).
 *   pieces   lc_inflate_step from lc_inflate_start, in steps of a piece of
 *            input and a piece of room, each of 0 to N bytes drawn from
 *            the seed, N of the shape's class. Each piece of input is a
 *            copy in a malloc block of exactly its size, each room a block
 *            of exactly its size, and the state a block of its own, so
 *            ASan stops a read or a write past any of them. The step whose
 *            piece ends the input marks it last; with the shape's late
 *            mark, that step and each after it marks it or not at random,
 *            but a step after one that made no progress always marks it.
 *   whole    lc_inflate_step once, from lc_inflate_start, with all the
 *            input marked last and room for one byte more than the pieces
 *            gave.
 *
 * Each step of pieces and whole must keep the contract of deflate.h:
 * consumed at most the input given and produced at most the room;
 * input_total and output_total the sums of what the steps consumed and
 * produced; LC_INFLATE_NEEDS_INPUT only with all the input given consumed,
 * and never once the marked end is all consumed; LC_INFLATE_NEEDS_ROOM
 * only with all the room filled; gzip's LC_INFLATE_DONE only with every
 * byte of the input consumed, and marked; and no error but LC_ERR_BADMSG,
 * with error_offset at most the input's length. After LC_INFLATE_DONE or
 * an error, two more steps, of input and room that ASan forbids any
 * access to, must return the same, consume and produce nothing and leave
 * the totals and error_offset as they were. A step after one that
 * consumed and produced nothing is given at least a byte of what it
 * needs, so the steps are bounded: at most 2 (input + output) + 16
 * (STEP_BOUND), past which a step made no progress it should have.
 *
 * Then the three must agree:
 *
 *   - pieces and whole give the same result, the same output, the same
 *     error_offset after LC_ERR_BADMSG, and in raw DEFLATE the same
 *     input_total at LC_INFLATE_DONE: how a stream is cut changes nothing;
 *   - lightc and zlib give the same output, or both fail: lightc's
 *     LC_INFLATE_DONE where zlib reached its last Z_STREAM_END, with the
 *     same bytes; LC_ERR_BADMSG where zlib failed, the output of the one
 *     that stopped first a prefix of the other's, as both write only what
 *     the stream gave before its error;
 *   - in raw DEFLATE, lightc's input_total at LC_INFLATE_DONE is zlib's
 *     total_in at Z_STREAM_END: both stop at the byte that holds the last
 *     block's last bit, and leave what follows to the caller.
 *
 * The deliberate differences from zlib it allows, each marked in the code
 * with its name, are those of deflate.h and the Decompression section of
 * docs/contracts.html:
 *
 *   TRAILING-ZEROS  zeros after the last gzip member are skipped by
 *                   lightc, as gzip -dc skips them; zlib would read them
 *                   as another member's header and fail. The target
 *                   counts the stream as decoded when only zeros follow a
 *                   member.
 *   TRAILING-BYTES  bytes after the last gzip member that are neither
 *                   another member nor zeros are LC_ERR_BADMSG for
 *                   lightc, where zlib stops at the member's end and
 *                   leaves them to the caller, and gzip -dc warns of
 *                   trailing garbage and exits with status 2. The target
 *                   counts them as zlib's failure: a byte other than zero
 *                   reads as another member, whose header zlib then
 *                   rejects, and a byte other than zero after a zero
 *                   fails the stream.
 *
 * And the limits of the harness, also named in the code:
 *
 *   CUT-SHORT     as above: zlib's stream that never ends is a failure.
 *   SMALL-PIECES  the shape's classes cut the first 4 KiB of input and
 *                 of output; past them, pieces are of 0 to 65536 bytes
 *                 at the least, so that a stream that gives 45 KiB, as
 *                 the fixtures do, takes a few thousand steps, and one
 *                 that gives tens of MiB, as DEFLATE can from 45 KiB, not
 *                 tens of millions. Each step allocates and frees its
 *                 pieces, which ASan makes slow.
 *   OUTPUT-BOUND  each decoding stops past 64 MiB of output; when both
 *                 do, their first 64 MiB and one byte must agree, and
 *                 neither the end nor whole is checked.
 *
 * Defects it found and allows, by id: none.
 *
 * Input, read with tests/fuzz/fuzz.h: a byte of shape, 8 bytes of seed,
 * then the stream, to the end of the input. The shape's bit 0 chooses the
 * format, 0 raw DEFLATE and 1 gzip; bits 1 to 3 the class of the input
 * pieces and bits 4 to 6 that of the room, each of 0 to 1, 2, 8, 64, 259,
 * 4096 or 65536 bytes, or for class 7 all the input left in one piece or
 * 1 MiB of room; and bit 7 the late mark. The seed starts splitmix64,
 * which draws each piece. tests/fuzz/seeds.sh writes inputs of this form.
 */
#define _GNU_SOURCE
#define ZLIB_CONST
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#if defined(__has_include)
#if __has_include(<sanitizer/asan_interface.h>)
#include <sanitizer/asan_interface.h>
#endif
#endif
#ifndef ASAN_POISON_MEMORY_REGION
#define ASAN_POISON_MEMORY_REGION(p, n) ((void)(p), (void)(n))
#define ASAN_UNPOISON_MEMORY_REGION(p, n) ((void)(p), (void)(n))
#endif

#include <lightc/deflate.h>

#include "fuzz.h"

#define TARGET "fuzz_inflate"

/* OUTPUT-BOUND: the output each decoding may give, and one byte more, by
 * which it is past the bound. */
#define OUTPUT_BOUND ((size_t)64 << 20)

/* The largest piece of each class, from 0 bytes; class 7 is all the input
 * left, or ROOM_ALL of room. */
static const size_t piece_class[8] = { 1, 2, 8, 64, 259, 4096, 65536, 0 };
#define ROOM_ALL ((size_t)1 << 20)

/* SMALL-PIECES: past the first 4 KiB of input or of output, the pieces
 * of it are of class 6 at the least, 0 to 65536 bytes. */
#define SMALL_PIECES ((size_t)4096)

/* --- Bytes that grow --- */

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} bytes;

/* Room for at least want more bytes, to OUTPUT_BOUND + 1 in all. */
static void bytes_reserve(bytes *b, size_t want) {
    if (b->cap - b->size >= want) return;
    size_t cap = b->cap ? b->cap : 4096;
    while (cap - b->size < want) cap *= 2;
    if (cap > OUTPUT_BOUND + 1) cap = OUTPUT_BOUND + 1;
    uint8_t *data = realloc(b->data, cap);
    if (data == NULL) abort();
    b->data = data;
    b->cap = cap;
}

static void bytes_add(bytes *b, const uint8_t *from, size_t n) {
    if (n == 0) return;
    bytes_reserve(b, n);
    memcpy(b->data + b->size, from, n);
    b->size += n;
}

/* Where a and b first differ, or the shorter's length. */
static size_t first_difference(const bytes *a, const bytes *b) {
    size_t n = a->size < b->size ? a->size : b->size;
    for (size_t i = 0; i < n; i++)
        if (a->data[i] != b->data[i]) return i;
    return n;
}

/* --- What a decoding gives --- */

enum outcome { DECODED, FAILED, PAST_BOUND };   /* PAST_BOUND: OUTPUT-BOUND */

static const char *const outcome_names[] = { "decoded", "failed", "past the bound" };

typedef struct {
    enum outcome outcome;
    bytes out;
    uint64_t consumed;      /* zlib: total_in at the last Z_STREAM_END; lightc: input_total */
    uint64_t error_offset;  /* lightc, after LC_ERR_BADMSG */
    size_t steps;           /* lightc's steps */
    const char *why;        /* zlib: how it failed */
} decoding;

/* The input, for reports. */
static struct {
    bool gzip;
    unsigned shape;
    uint64_t seed;
    const uint8_t *stream;
    size_t size;
} input;

static void print_input(void) {
    fprintf(stderr, "  %s, shape 0x%02x (input class %u, room class %u%s), seed 0x%016" PRIx64 "\n",
            input.gzip ? "gzip" : "raw DEFLATE", input.shape, (input.shape >> 1) & 7, (input.shape >> 4) & 7,
            input.shape & 0x80 ? ", late mark" : "", input.seed);
    fuzz_print_bytes("stream", input.stream, input.size < 512 ? input.size : 512);
    if (input.size > 512) fprintf(stderr, "  (the first 512 of its %zu bytes)\n", input.size);
}

static void print_decoding(const char *label, const decoding *d) {
    fprintf(stderr, "  %s: %s, %zu bytes of output, input %" PRIu64, label, outcome_names[d->outcome],
            d->out.size, d->consumed);
    if (d->why != NULL) fprintf(stderr, ", %s", d->why);
    if (d->outcome == FAILED && d->why == NULL) fprintf(stderr, ", error_offset %" PRIu64, d->error_offset);
    if (d->steps) fprintf(stderr, ", %zu steps", d->steps);
    fputc('\n', stderr);
}

/* --- zlib --- */

static decoding decode_zlib(void) {
    decoding d = { .outcome = FAILED };
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, input.gzip ? 31 : -15) != Z_OK) abort();
    zs.next_in = input.stream;
    zs.avail_in = (uInt)input.size;
    for (;;) {
        if (d.out.size > OUTPUT_BOUND) {
            d.outcome = PAST_BOUND;
            break;
        }
        bytes_reserve(&d.out, 4096 < OUTPUT_BOUND + 1 - d.out.size ? 4096 : OUTPUT_BOUND + 1 - d.out.size);
        size_t room = d.out.cap - d.out.size;
        zs.next_out = d.out.data + d.out.size;
        zs.avail_out = (uInt)room;
        int z = inflate(&zs, Z_NO_FLUSH);
        d.out.size += room - zs.avail_out;
        if (z == Z_STREAM_END) {
            size_t left = zs.avail_in;
            d.consumed = input.size - left;
            if (!input.gzip || left == 0) {
                d.outcome = DECODED;
                break;
            }
            const uint8_t *rest = zs.next_in;
            if (rest[0] == 0) {
                /* TRAILING-ZEROS: zeros to the end are skipped. TRAILING-BYTES:
                 * a byte other than zero after them fails the stream. */
                size_t i = 0;
                while (i < left && rest[i] == 0) i++;
                d.outcome = i == left ? DECODED : FAILED;
                d.consumed = input.size;
                if (i < left) d.why = "a byte other than zero after a zero after a member (TRAILING-BYTES)";
                break;
            }
            /* TRAILING-BYTES: any other byte begins another member, which
             * fails at its header when it is not one. */
            if (inflateReset(&zs) != Z_OK) abort();
            continue;
        }
        if (z == Z_OK) continue;
        if (z == Z_BUF_ERROR && zs.avail_out == 0) continue;
        /* CUT-SHORT: a Z_BUF_ERROR with room left is input that ends before
         * the stream does. */
        d.why = z == Z_BUF_ERROR ? "the input ends before the stream (CUT-SHORT)"
                : zs.msg != NULL ? zs.msg : "an error";
        break;
    }
    inflateEnd(&zs);
    return d;
}

/* --- lightc --- */

/* splitmix64. */
static uint64_t next_random(uint64_t *state) {
    uint64_t z = (*state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

/* A piece of class c of the left bytes there are: 0 to its largest, or 1
 * to it when at_least_one, or for class 7 all of them, or all_class. */
static size_t draw(uint64_t *random, unsigned c, size_t left, size_t all_class, bool at_least_one) {
    size_t max = c == 7 ? (all_class ? all_class : left) : piece_class[c];
    if (max > left) max = left;
    if (c == 7) return max;
    if (at_least_one && max > 0) return 1 + (size_t)(next_random(random) % max);
    return (size_t)(next_random(random) % (max + 1));
}

/* A block of exactly n bytes, n of 0 too, or NULL for 0 when null_ok. */
static void *block(size_t n, bool null_ok) {
    if (n == 0 && null_ok) return NULL;
    uint8_t *p = malloc(n);
    if (p == NULL && n > 0) abort();
    return p;
}

/* Report a step that broke deflate.h's contract, and stop. */
[[noreturn]]
static void broken(const char *way, size_t step, const char *what, lc_result r, size_t given, size_t room,
                   size_t consumed, size_t produced, const lc_inflate_state *s) {
    fuzz_report(TARGET, "%s, step %zu: %s", way, step, what);
    fprintf(stderr, "  the step: error %d, value %" PRId64 ", given %zu bytes and %zu of room, consumed %zu, "
            "produced %zu; input_total %" PRIu64 ", output_total %" PRIu64 ", error_offset %" PRIu64 "\n",
            (int)r.error, r.value, given, room, consumed, produced, s->input_total, s->output_total,
            s->error_offset);
    print_input();
    fuzz_abort();
}

/*
 * The checks of one step of the state s, given `given` bytes and room
 * bytes, after which totals_in and totals_out are what it has consumed
 * and produced in all, and the input's end is all consumed and marked
 * when at_marked_end.
 */
static void check_step(const char *way, size_t step, lc_result r, size_t given, size_t room, size_t consumed,
                       size_t produced, uint64_t totals_in, uint64_t totals_out, bool at_marked_end,
                       const lc_inflate_state *s) {
#define BROKEN(what) broken(way, step, what, r, given, room, consumed, produced, s)
    if (consumed > given) BROKEN("consumed more than its input");
    if (produced > room) BROKEN("produced more than its room");
    if (s->input_total != totals_in) BROKEN("input_total is not the bytes consumed");
    if (s->output_total != totals_out) BROKEN("output_total is not the bytes produced");
    if (r.error != 0) {
        if (r.error != LC_ERR_BADMSG) BROKEN("an error other than LC_ERR_BADMSG");
        if (s->error_offset > input.size) BROKEN("error_offset is past the input");
        return;
    }
    switch (r.value) {
    case LC_INFLATE_NEEDS_INPUT:
        if (consumed != given) BROKEN("LC_INFLATE_NEEDS_INPUT with input left");
        if (at_marked_end) BROKEN("LC_INFLATE_NEEDS_INPUT past the marked end of the input");
        break;
    case LC_INFLATE_NEEDS_ROOM:
        if (produced != room) BROKEN("LC_INFLATE_NEEDS_ROOM with room left");
        break;
    case LC_INFLATE_DONE:
        if (input.gzip && !(at_marked_end && totals_in == input.size))
            BROKEN("gzip's LC_INFLATE_DONE before the marked end of the input");
        break;
    default:
        BROKEN("a value other than NEEDS_INPUT, NEEDS_ROOM and DONE");
    }
#undef BROKEN
}

/*
 * After LC_INFLATE_DONE or an error, which was last: two more steps, of 16
 * bytes of input and of room that ASan forbids any access to, marked last
 * and not, return the same, consume and produce nothing, and change no
 * total and not error_offset.
 */
static void check_after_end(const char *way, size_t step, lc_inflate_state *s, lc_result last) {
    uint64_t in_total = s->input_total, out_total = s->output_total, offset = s->error_offset;
    uint8_t *in = block(16, false), *out = block(16, false);
    memset(in, 0x1f, 16);
    memset(out, 0xa5, 16);
    for (int mark = 0; mark < 2; mark++) {
        ASAN_POISON_MEMORY_REGION(in, 16);
        ASAN_POISON_MEMORY_REGION(out, 16);
        size_t consumed = SIZE_MAX, produced = SIZE_MAX;
        lc_result again = lc_inflate_step(s, in, 16, mark, out, 16, &consumed, &produced);
        ASAN_UNPOISON_MEMORY_REGION(in, 16);
        ASAN_UNPOISON_MEMORY_REGION(out, 16);
        bool same = again.error == last.error && (last.error != 0 || again.value == last.value);
        bool untouched = true;
        for (int i = 0; i < 16; i++) untouched = untouched && out[i] == 0xa5;
        if (!same || consumed != 0 || produced != 0 || !untouched || s->input_total != in_total ||
            s->output_total != out_total || s->error_offset != offset)
            broken(way, step + 1 + (size_t)mark,
                   "a step after LC_INFLATE_DONE or an error did not return the same and do nothing", again,
                   16, 16, consumed, produced, s);
    }
    free(in);
    free(out);
}

/* The stream in pieces, as the comment at the top says. */
static decoding decode_pieces(uint64_t seed) {
    static const char way[] = "in pieces";
    decoding d = { .outcome = FAILED };
    lc_inflate_state *s = block(sizeof *s, false);
    lc_inflate_start(s, input.gzip ? LC_INFLATE_GZIP : LC_INFLATE_RAW);
    unsigned in_class = (input.shape >> 1) & 7, room_class = (input.shape >> 4) & 7;
    bool late_mark = input.shape & 0x80;
    uint64_t random = seed;
    size_t at = 0;
    bool marked = false, stalled = false;
    lc_result r;
    for (;;) {
        /* SMALL-PIECES: smaller pieces only for the first 4 KiB. */
        unsigned in_c = at >= SMALL_PIECES && in_class < 6 ? 6 : in_class;
        unsigned room_c = d.out.size >= SMALL_PIECES && room_class < 6 ? 6 : room_class;
        size_t n = draw(&random, in_c, input.size - at, 0, stalled);
        size_t room = draw(&random, room_c, OUTPUT_BOUND + 1 - d.out.size, ROOM_ALL, stalled);
        /* The end is marked only by a step whose piece reaches it. */
        bool last = false;
        if (at + n == input.size) last = !late_mark || (next_random(&random) & 1) || (stalled && !marked);
        uint8_t *piece = block(n, d.steps & 1);
        uint8_t *out = block(room, d.steps & 2);
        if (n > 0) memcpy(piece, input.stream + at, n);
        size_t consumed = SIZE_MAX, produced = SIZE_MAX;
        r = lc_inflate_step(s, piece, n, last, out, room, &consumed, &produced);
        d.steps++;
        marked = marked || last;
        if (consumed <= n) at += consumed;
        if (produced <= room) bytes_add(&d.out, out, produced);
        free(piece);
        free(out);
        check_step(way, d.steps, r, n, room, consumed, produced, at, d.out.size,
                   marked && at == input.size, s);
        if (r.error != 0 || r.value == LC_INFLATE_DONE) break;
        if (d.out.size > OUTPUT_BOUND) break;
        /* STEP_BOUND: after a step with no progress, the next is given at
         * least a byte of input and of room, or the mark, so each pair of
         * steps consumes or produces a byte or ends. */
        if (d.steps > 2 * (at + d.out.size) + 16)
            broken(way, d.steps, "a step made no progress it could have (STEP_BOUND)", r, n, room, consumed,
                   produced, s);
        stalled = consumed == 0 && produced == 0;
    }
    d.consumed = s->input_total;
    if (d.out.size > OUTPUT_BOUND) {
        d.outcome = PAST_BOUND;
    } else {
        d.outcome = r.error != 0 ? FAILED : DECODED;
        d.error_offset = s->error_offset;
        check_after_end(way, d.steps, s, r);
    }
    free(s);
    return d;
}

/* The stream in one step, into room bytes of room. */
static decoding decode_whole(size_t room) {
    static const char way[] = "in one piece";
    decoding d = { .outcome = FAILED, .steps = 1 };
    lc_inflate_state *s = block(sizeof *s, false);
    lc_inflate_start(s, input.gzip ? LC_INFLATE_GZIP : LC_INFLATE_RAW);
    uint8_t *piece = block(input.size, false), *out = block(room, false);
    if (input.size > 0) memcpy(piece, input.stream, input.size);
    size_t consumed = SIZE_MAX, produced = SIZE_MAX;
    lc_result r = lc_inflate_step(s, piece, input.size, true, out, room, &consumed, &produced);
    check_step(way, 1, r, input.size, room, consumed, produced, consumed, produced,
               consumed == input.size, s);
    if (r.error == 0 && r.value != LC_INFLATE_DONE)
        broken(way, 1, "all the input, marked, and room to spare did not end the stream", r, input.size, room,
               consumed, produced, s);
    bytes_add(&d.out, out, produced);
    d.consumed = s->input_total;
    d.outcome = r.error != 0 ? FAILED : DECODED;
    d.error_offset = s->error_offset;
    check_after_end(way, 1, s, r);
    free(piece);
    free(out);
    free(s);
    return d;
}

/* --- Comparing them --- */

[[noreturn]]
static void differ(const char *what, const char *a_label, const decoding *a, const char *b_label,
                   const decoding *b) {
    fuzz_report(TARGET, "%s", what);
    print_decoding(a_label, a);
    print_decoding(b_label, b);
    fprintf(stderr, "  the outputs first differ at byte %zu\n", first_difference(&a->out, &b->out));
    print_input();
    fuzz_abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    fuzz_input in = fuzz_input_of(data, size);
    input.shape = fuzz_take_u8(&in);
    input.gzip = input.shape & 1;
    input.seed = fuzz_take_u64(&in);
    input.stream = in.data;
    input.size = in.size;

    decoding zlib = decode_zlib();
    decoding pieces = decode_pieces(input.seed);

    /* How the stream is cut changes nothing. OUTPUT-BOUND: past the bound
     * there is no room to give the whole. */
    if (pieces.outcome != PAST_BOUND) {
        decoding whole = decode_whole(pieces.out.size + 1);
        bool same = whole.outcome == pieces.outcome && whole.out.size == pieces.out.size &&
                    first_difference(&whole.out, &pieces.out) == pieces.out.size &&
                    (whole.outcome != FAILED || whole.error_offset == pieces.error_offset) &&
                    (input.gzip || whole.outcome != DECODED || whole.consumed == pieces.consumed);
        if (!same) differ("in one piece and in pieces differ", "whole", &whole, "pieces", &pieces);
        free(whole.out.data);
    }

    /* lightc against zlib: the same outcome, and the same output, or one a
     * prefix of the other after both failed. */
    if (pieces.outcome != zlib.outcome)
        differ(pieces.outcome == DECODED   ? "lightc decodes what zlib does not"
               : zlib.outcome == DECODED   ? "zlib decodes what lightc does not"
               : "one decoding went past the bound and the other did not",
               "lightc", &pieces, "zlib", &zlib);
    size_t common = first_difference(&pieces.out, &zlib.out);
    if (pieces.outcome == FAILED) {
        if (common < pieces.out.size && common < zlib.out.size)
            differ("lightc's and zlib's output before their errors differ", "lightc", &pieces, "zlib", &zlib);
    } else if (common != pieces.out.size || common != zlib.out.size) {
        differ("lightc's and zlib's output differ", "lightc", &pieces, "zlib", &zlib);
    }
    if (!input.gzip && pieces.outcome == DECODED && pieces.consumed != zlib.consumed)
        differ("raw DEFLATE: lightc's input_total at its end is not zlib's total_in", "lightc", &pieces, "zlib",
               &zlib);

    free(pieces.out.data);
    free(zlib.out.data);
    return 0;
}
