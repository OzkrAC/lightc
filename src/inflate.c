/*
 * inflate.c: DEFLATE (RFC 1951) and gzip (RFC 1952) decoding, as a stream,
 * in the caller's lc_inflate_state. No system call, no allocation and no
 * state of its own: the tables below are constants of the RFCs, and every
 * table the decoding builds is built in the state.
 *
 * Bits. DEFLATE packs its fields from the least significant bit of each
 * byte up, and a Huffman code from its most significant bit. The decoder
 * holds the bits read and not yet used in a 64-bit word, the next bit
 * lowest, with bit_count of them valid and the bits above zero. A field is
 * read whole before it is judged: a step that runs out of input in the
 * middle of one keeps the bits it has and returns, and the next step
 * starts on that field again. The decoder reads a byte into its bits only
 * for a field that needs it, and its inner loop gives back the whole
 * bytes it loaded and did not use (below), so at the end of a raw stream,
 * and before each byte-aligned field, it holds no whole byte it has not
 * used.
 *
 * Tables. Each Huffman code is made into a table of 2^10 entries for the
 * literal/length code and of 2^8 for the distance code, indexed by the
 * next bits, the first of them lowest, as they come. A code of n bits at
 * most that long fills the 2^(10 - n) entries whose low n bits are its
 * bits in the order they come, that is the code reversed. Each entry is a
 * 32-bit word:
 *
 *   bits 0-3    the length of the code, the bits to use up
 *   bits 4-7    the count of extra bits that follow it
 *   bits 8-10   its kind: a literal, a length (or distance) base, the
 *               end of the block, a longer code, or no symbol
 *   bits 16-31  the literal byte, or the base of the length or distance
 *
 * A code longer than the table's bits, which only the rarest symbols get,
 * leaves at the entry of its first bits a pointer to the rest of the walk:
 * those bits as a canonical code number. The walk then adds one bit at a
 * time, as RFC 1951's section 3.2.2 numbers codes: the codes of one length
 * are consecutive numbers from the first of that length, so a number past
 * the last of its length is the start of a longer code. literal_first,
 * literal_count and literal_index give, for each length past the table's,
 * the first code number, how many codes there are and where their entries
 * are in literal_long, in the order of their numbers. So a block's tables
 * take a fixed 6.5 KiB, whatever its code, and need no bound on the size
 * of second-level tables.
 *
 * The incomplete codes RFC 1951 allows, a single code of one bit and a
 * distance code of none, fill the entries of the bits that start no code
 * with entries of no symbol, one bit long for the first and none for the
 * second, so a match then fails where its length ended. The fixed code's
 * literal/length codes 286 and 287 and distance codes 30 and 31 are in its
 * tables as no symbol, with their lengths.
 *
 * The inner loop. While at least 8 bytes of input and 259 of room are
 * left, for a literal and the longest match after it, a symbol is decoded
 * without a check of input: the bit word is filled to 56 bits or more
 * from an 8-byte load at once, which a length of 15 + 5 bits and a
 * distance of 15 + 13 cannot use up. For a literal it
 * then looks up the entry, uses its bits and stores the byte, and a second
 * literal follows without another fill. For a length it adds the extra
 * bits to the base, looks up the distance, adds its extra bits, checks the
 * distance against the output of the member so far, and copies the match:
 * from the window kept in the state for the part before this step's
 * output, then from the output itself, eight bytes at a time when the
 * distance is 8 or more, and as a run of one byte for a distance of 1.
 * When the loop stops it gives back the whole bytes of its last load that
 * it did not use, so the input it reports consumed is what it used, but
 * for the bits of one byte. Near the ends of the buffers, and to finish a
 * field begun in another step, the decoder reads one byte at a time.
 *
 * The window. A match reaches up to 32768 bytes back, and the caller may
 * reuse its room between steps, so each step copies the last 32 KiB of
 * what it wrote into window, a ring, when it returns.
 *
 * gzip. The header's bytes are read one at a time, each added to a CRC-32
 * for the optional header CRC. The member's output is added to its CRC-32
 * as each step returns, and when its last block ends. member_output counts
 * the member's bytes, which the trailer's size must equal modulo 2^32 and
 * which a distance may not reach past; a new member starts at zero.
 */

#include <lightc/deflate.h>
#include <lightc/digest.h>
#include <lightc/string.h>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "inflate.c loads the bits of eight input bytes as one little-endian word"
#endif

enum {
    WINDOW_SIZE = 32768,
    MAX_BITS = 15,          /* the longest code DEFLATE has */
    LITERAL_ROOT = 10,      /* the bits of the literal/length table's index */
    DISTANCE_ROOT = 8,      /* and of the distance table's */
    LENGTHS_ROOT = 7,       /* and of the code-length code's, which is 7 bits at most */
    FAST_INPUT = 8,         /* the input the inner loop needs for a symbol */
    FAST_ROOM = 259,        /* the room it needs: a literal, then the longest match */
};

_Static_assert(sizeof ((lc_inflate_state *)0)->window == WINDOW_SIZE, "the window is 32 KiB");
_Static_assert(sizeof ((lc_inflate_state *)0)->literal_table == sizeof(uint32_t) << LITERAL_ROOT,
               "the literal/length table has 2^LITERAL_ROOT entries");
_Static_assert(sizeof ((lc_inflate_state *)0)->distance_table == sizeof(uint32_t) << DISTANCE_ROOT,
               "the distance table has 2^DISTANCE_ROOT entries");
_Static_assert(DISTANCE_ROOT >= LENGTHS_ROOT, "the code-length code's table fits in distance_table");
_Static_assert(sizeof ((lc_inflate_state *)0)->lengths >= 288 + 32,
               "lengths holds the fixed code's, and 286 + 30 of a dynamic block");

/* What lc_inflate_state.mode holds: what the decoder reads next. 0 is no
 * mode, so a state never begun fails. */
enum {
    MODE_HEADER = 1,        /* gzip: the header's first ten bytes */
    MODE_EXTRA_LENGTH,      /* gzip: XLEN, if FEXTRA */
    MODE_EXTRA,             /* gzip: the extra field, if FEXTRA */
    MODE_NAME,              /* gzip: the file name, if FNAME, to its zero */
    MODE_COMMENT,           /* gzip: the comment, if FCOMMENT, to its zero */
    MODE_HEADER_CRC,        /* gzip: the header CRC, if FHCRC */
    MODE_BLOCK,             /* a block's BFINAL and BTYPE */
    MODE_STORED_LENGTHS,    /* a stored block's LEN and NLEN */
    MODE_STORED,            /* a stored block's bytes */
    MODE_COUNTS,            /* a dynamic block's HLIT, HDIST and HCLEN */
    MODE_CODE_LENGTHS,      /* the lengths of its code-length code */
    MODE_LENGTHS,           /* the lengths of its literal/length and distance codes */
    MODE_SYMBOL,            /* a literal/length code */
    MODE_LENGTH_EXTRA,      /* a length's extra bits */
    MODE_DISTANCE,          /* a distance code */
    MODE_DISTANCE_EXTRA,    /* a distance's extra bits */
    MODE_COPY,              /* the rest of a match */
    MODE_BLOCK_END,         /* after an end-of-block */
    MODE_TRAILER,           /* gzip: CRC32 and ISIZE */
    MODE_MEMBER_END,        /* gzip: after a trailer, another member, zeros or the end */
    MODE_ZEROS,             /* gzip: zeros to the end */
    MODE_DONE,
    MODE_ERROR,
};

/* What lc_inflate_state.tables holds. */
enum { TABLES_NONE = 0, TABLES_FIXED = 1, TABLES_DYNAMIC = 2 };

/* gzip's FLG bits. */
enum { FHCRC = 2, FEXTRA = 4, FNAME = 8, FCOMMENT = 16, FRESERVED = 0xe0 };

/* --- Table entries --- */

enum { KIND_LITERAL = 0, KIND_BASE = 1, KIND_END = 2, KIND_LONG = 3, KIND_NONE = 4 };

static inline uint32_t entry_bits(uint32_t e)  { return e & 15; }
static inline uint32_t entry_extra(uint32_t e) { return (e >> 4) & 15; }
static inline uint32_t entry_kind(uint32_t e)  { return (e >> 8) & 7; }
static inline uint32_t entry_value(uint32_t e) { return e >> 16; }

static inline uint32_t make_entry(uint32_t kind, uint32_t bits, uint32_t extra, uint32_t value) {
    return bits | extra << 4 | kind << 8 | value << 16;
}

/* RFC 1951, 3.2.5: the base and extra bits of length codes 257 to 285, and
 * of distance codes 0 to 29. */
static const uint16_t length_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
static const uint8_t length_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
static const uint16_t distance_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
static const uint8_t distance_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};

/* RFC 1951, 3.2.7: the order in which a dynamic block gives the lengths of
 * its code-length code. */
static const uint8_t length_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
};

/* Which code a table is of. */
enum { CODE_LENGTHS, LITERALS, DISTANCES };

/* The entry of symbol, whose code is length bits long, in a table of the
 * code which. */
static uint32_t symbol_entry(uint32_t which, uint32_t symbol, uint32_t length) {
    if (which == CODE_LENGTHS) return make_entry(KIND_LITERAL, length, 0, symbol);
    if (which == LITERALS) {
        if (symbol < 256) return make_entry(KIND_LITERAL, length, 0, symbol);
        if (symbol == 256) return make_entry(KIND_END, length, 0, 0);
        if (symbol < 286)
            return make_entry(KIND_BASE, length, length_extra[symbol - 257], length_base[symbol - 257]);
        return make_entry(KIND_NONE, length, 0, 0);
    }
    if (symbol < 30) return make_entry(KIND_BASE, length, distance_extra[symbol], distance_base[symbol]);
    return make_entry(KIND_NONE, length, 0, 0);
}

/* The low length bits of code, in the other order. */
static uint32_t reverse_bits(uint32_t code, uint32_t length) {
    uint32_t reversed = 0;
    for (uint32_t i = 0; i < length; i++) {
        reversed = reversed << 1 | (code & 1);
        code >>= 1;
    }
    return reversed;
}

/*
 * Make the table of the code whose lengths are the n at lengths, of the
 * code which, in root, of 2^root_bits entries, and its codes longer than
 * that in longs, with first, count and index by length. Each length is 0
 * to 15; 0 is no code.
 *
 * Returns false when the code cannot be: over-subscribed, or incomplete
 * but for a literal/length or distance code of a single symbol of length
 * 1, or a distance code of no symbol. The code-length code must be
 * complete, as zlib has it: no stream can use an incomplete one, since all
 * the lengths it gives would then be the same, which makes no literal/length
 * code.
 */
static bool build_table(const uint8_t *lengths, uint32_t n, uint32_t which, uint32_t *root,
                        uint32_t root_bits, uint32_t *longs, uint16_t *first, uint16_t *count,
                        uint16_t *index) {
    uint32_t per_length[MAX_BITS + 1] = { 0 };
    for (uint32_t symbol = 0; symbol < n; symbol++) per_length[lengths[symbol] & 15]++;
    uint32_t used = n - per_length[0];

    /* The codes left after each length, as RFC 1951 counts them: more codes
     * of a length than are left is over-subscribed. */
    int32_t left = 1;
    for (uint32_t length = 1; length <= MAX_BITS; length++) {
        left = 2 * left - (int32_t)per_length[length];
        if (left < 0) return false;
    }
    uint32_t size = 1u << root_bits;
    if (left > 0) {
        bool single = used == 1 && per_length[1] == 1;
        bool none = used == 0 && which == DISTANCES;
        if (which == CODE_LENGTHS || !(single || none)) return false;
        uint32_t nothing = make_entry(KIND_NONE, used ? 1 : 0, 0, 0);
        for (uint32_t i = 0; i < size; i++) root[i] = nothing;
    }

    /* The first code of each length, RFC 1951's next_code. */
    uint32_t next[MAX_BITS + 1];
    uint32_t code = 0;
    next[0] = 0;
    for (uint32_t length = 1; length <= MAX_BITS; length++) {
        code = (code + (length > 1 ? per_length[length - 1] : 0)) << 1;
        next[length] = code;
    }
    if (longs != NULL) {
        uint32_t so_far = 0;
        for (uint32_t length = root_bits + 1; length <= MAX_BITS; length++) {
            first[length] = (uint16_t)next[length];
            count[length] = (uint16_t)per_length[length];
            index[length] = (uint16_t)so_far;
            so_far += per_length[length];
        }
    }

    for (uint32_t symbol = 0; symbol < n; symbol++) {
        uint32_t length = lengths[symbol] & 15;
        if (length == 0) continue;
        uint32_t c = next[length]++;
        uint32_t e = symbol_entry(which, symbol, length);
        if (length <= root_bits) {
            for (uint32_t i = reverse_bits(c, length); i < size; i += 1u << length) root[i] = e;
        } else {
            longs[index[length] + (c - first[length])] = e;
            uint32_t prefix = c >> (length - root_bits);
            root[reverse_bits(prefix, root_bits)] = make_entry(KIND_LONG, root_bits + 1, 0, prefix);
        }
    }
    return true;
}

/* The entry of the code longer than root_bits whose first bits gave e,
 * found one more bit of bits at a time; an entry of no symbol, 15 bits
 * long, when none is, which only a code with too few bits held can give. */
static inline uint32_t walk_long(uint32_t e, uint64_t bits, uint32_t root_bits, const uint32_t *longs,
                                 const uint16_t *first, const uint16_t *count, const uint16_t *index) {
    uint32_t code = entry_value(e);
    for (uint32_t length = root_bits + 1; length <= MAX_BITS; length++) {
        code = code << 1 | (uint32_t)(bits >> (length - 1) & 1);
        uint32_t k = code - first[length];
        if (k < count[length]) return longs[index[length] + k];
    }
    return make_entry(KIND_NONE, MAX_BITS, 0, 0);
}

static inline uint32_t literal_entry(const lc_inflate_state *s, uint64_t bits) {
    uint32_t e = s->literal_table[bits & ((1u << LITERAL_ROOT) - 1)];
    if (entry_kind(e) == KIND_LONG)
        e = walk_long(e, bits, LITERAL_ROOT, s->literal_long, s->literal_first, s->literal_count,
                      s->literal_index);
    return e;
}

static inline uint32_t distance_entry(const lc_inflate_state *s, uint64_t bits) {
    uint32_t e = s->distance_table[bits & ((1u << DISTANCE_ROOT) - 1)];
    if (entry_kind(e) == KIND_LONG)
        e = walk_long(e, bits, DISTANCE_ROOT, s->distance_long, s->distance_first, s->distance_count,
                      s->distance_index);
    return e;
}

/* The fixed codes of RFC 1951's 3.2.6, made into the tables. */
static void build_fixed(lc_inflate_state *s) {
    uint8_t *l = s->lengths;
    uint32_t i = 0;
    for (; i < 144; i++) l[i] = 8;
    for (; i < 256; i++) l[i] = 9;
    for (; i < 280; i++) l[i] = 7;
    for (; i < 288; i++) l[i] = 8;
    for (; i < 320; i++) l[i] = 5;
    /* Both are complete codes, so neither fails. */
    (void)build_table(l, 288, LITERALS, s->literal_table, LITERAL_ROOT, s->literal_long,
                      s->literal_first, s->literal_count, s->literal_index);
    (void)build_table(l + 288, 32, DISTANCES, s->distance_table, DISTANCE_ROOT, s->distance_long,
                      s->distance_first, s->distance_count, s->distance_index);
    s->tables = TABLES_FIXED;
}

/* --- Bytes --- */

static inline uint64_t load_64(const uint8_t *p) {
    uint64_t v;
    __builtin_memcpy(&v, p, 8);
    return v;
}

static inline void copy_8(uint8_t *to, const uint8_t *from) {
    uint64_t v;
    __builtin_memcpy(&v, from, 8);
    __builtin_memcpy(to, &v, 8);
}

/*
 * Write the length bytes that start distance bytes back from out, which is
 * in this step's output from out_start, and return the end of what it
 * wrote. The bytes before out_start are the last of the window, which
 * ends before window[window_next]; the caller has checked that distance
 * reaches no further back than the output there is.
 */
static inline uint8_t *copy_match(uint8_t *out, const uint8_t *out_start, uint32_t length,
                                  uint32_t distance, const uint8_t *window, uint32_t window_next) {
    size_t here = (size_t)(out - out_start);
    if (distance > here) {
        uint32_t back = distance - (uint32_t)here;
        uint32_t from = (window_next - back) & (WINDOW_SIZE - 1);
        uint32_t n = back < length ? back : length;
        uint32_t first = WINDOW_SIZE - from < n ? WINDOW_SIZE - from : n;
        lc_bytes_copy(out, window + from, first);
        if (n > first) lc_bytes_copy(out + first, window, n - first);
        out += n;
        length -= n;
        if (length == 0) return out;
    }
    const uint8_t *from = out - distance;
    if (distance >= 8) {
        for (; length >= 8; length -= 8, out += 8, from += 8) copy_8(out, from);
    } else if (distance == 1) {
        uint64_t run = 0x0101010101010101u * *from;
        for (; length >= 8; length -= 8, out += 8) __builtin_memcpy(out, &run, 8);
        from = out - 1;
    }
    for (; length > 0; length--) *out++ = *from++;
    return out;
}

/* Keep the last of the n bytes of output at start in the window. */
static void keep_window(lc_inflate_state *s, const uint8_t *start, size_t n) {
    if (n == 0) return;
    if (n >= WINDOW_SIZE) {
        lc_bytes_copy(s->window, start + n - WINDOW_SIZE, WINDOW_SIZE);
        s->window_next = 0;
        return;
    }
    uint32_t next = s->window_next & (WINDOW_SIZE - 1);
    uint32_t first = WINDOW_SIZE - next < n ? WINDOW_SIZE - next : (uint32_t)n;
    lc_bytes_copy(s->window + next, start, first);
    if (n > first) lc_bytes_copy(s->window, start + first, n - first);
    s->window_next = (uint32_t)((next + n) & (WINDOW_SIZE - 1));
}

/* --- The interface --- */

void lc_inflate_start(lc_inflate_state *state, lc_inflate_format format) {
    state->input_total = 0;
    state->output_total = 0;
    state->error_offset = 0;
    state->bits = 0;
    state->member_output = 0;
    state->input_end = UINT64_MAX;
    state->bit_count = 0;
    state->error = 0;
    state->format = (uint32_t)format;
    state->final_block = 0;
    state->tables = TABLES_NONE;
    state->crc = 0;
    state->window_next = 0;
    state->length = 0;
    state->distance = 0;
    state->extra = 0;
    state->value = 0;
    state->have = 0;
    state->gzip_flags = 0;
    state->literal_codes = 0;
    state->distance_codes = 0;
    state->length_codes = 0;
    state->reserved = 0;
    if (format == LC_INFLATE_GZIP) {
        state->mode = MODE_HEADER;
    } else if (format == LC_INFLATE_RAW) {
        state->mode = MODE_BLOCK;
    } else {
        state->mode = MODE_ERROR;
        state->error = LC_ERR_INVAL;
    }
}

/* Take one more input byte into the bits, or go to need_input. */
#define PULL()                                                              \
    do {                                                                    \
        if (in == in_end) goto need_input;                                  \
        bits |= (uint64_t)*in++ << count;                                   \
        count += 8;                                                         \
    } while (0)

/* Hold at least n bits, or go to need_input. */
#define NEED(n)                                                             \
    do {                                                                    \
        while (count < (uint32_t)(n)) PULL();                               \
    } while (0)

/* Use up n bits. */
#define DROP(n)                                                             \
    do {                                                                    \
        uint32_t drop_ = (n);                                               \
        bits >>= drop_;                                                     \
        count -= drop_;                                                     \
    } while (0)

/* The next byte of a byte-aligned field into b: from the bits held, which
 * are then a whole number of bytes, or else from the input. */
#define TAKE_BYTE(b)                                                        \
    do {                                                                    \
        if (count >= 8) {                                                   \
            (b) = (uint32_t)(bits & 0xff);                                  \
            DROP(8);                                                        \
        } else {                                                            \
            if (in == in_end) goto need_input;                              \
            (b) = *in++;                                                    \
        }                                                                   \
    } while (0)

/* Add the byte b of a gzip header to its CRC. */
#define HEADER_CRC(b)                                                       \
    do {                                                                    \
        uint8_t byte_ = (uint8_t)(b);                                       \
        s->crc = lc_crc32_add(s->crc, &byte_, 1);                           \
    } while (0)

lc_result lc_inflate_step(lc_inflate_state *state, const void *input, size_t input_size,
                          bool last_input, void *output, size_t output_size,
                          size_t *consumed, size_t *produced) {
    lc_inflate_state *s = state;
    *consumed = 0;
    *produced = 0;
    if (s->mode == MODE_ERROR) return lc_err(s->error);
    if (s->mode == MODE_DONE) return lc_ok(LC_INFLATE_DONE);
    if (s->mode < MODE_HEADER || s->mode > MODE_ZEROS) return lc_err(LC_ERR_INVAL);
    /* The last mark is where the stream's input ends, kept for the steps
     * after this one; a later mark moves it. */
    if (last_input) s->input_end = s->input_total + input_size;

    const uint8_t *in = input;
    const uint8_t *const in_start = in;
    const uint8_t *const in_end = input_size ? in + input_size : in;
    uint8_t *out = output;
    uint8_t *const out_start = out;
    uint8_t *const out_end = output_size ? out + output_size : out;
    uint64_t bits = s->bits;
    uint32_t count = s->bit_count;
    const bool gzip = s->format == LC_INFLATE_GZIP;

    /* Where the output of the member in progress starts in this step's,
     * how much of it came before that, and how far back a match may then
     * reach before it: into the window, as far as the member's output
     * fills it. */
    uint8_t *member_start = out;
    uint64_t member_before = s->member_output;
    uint32_t member_window = member_before < WINDOW_SIZE ? (uint32_t)member_before : WINDOW_SIZE;
    /* The output not yet added to the member's CRC-32. */
    const uint8_t *crc_from = out;

    lc_result result;
    uint32_t b;

    for (;;) {
        switch (s->mode) {

        /* --- gzip's header --- */

        case MODE_HEADER:
            while (s->have < 10) {
                TAKE_BYTE(b);
                HEADER_CRC(b);
                if ((s->have == 0 && b != 31) || (s->have == 1 && b != 139) || (s->have == 2 && b != 8))
                    goto corrupt;
                if (s->have == 3) {
                    if (b & FRESERVED) goto corrupt;
                    s->gzip_flags = b;
                }
                s->have++;
            }
            s->have = 0;
            s->value = 0;
            s->mode = MODE_EXTRA_LENGTH;
            break;

        case MODE_EXTRA_LENGTH:
            if (s->gzip_flags & FEXTRA) {
                while (s->have < 2) {
                    TAKE_BYTE(b);
                    HEADER_CRC(b);
                    s->value |= b << (8 * s->have);
                    s->have++;
                }
                s->length = s->value;
            }
            s->mode = MODE_EXTRA;
            break;

        case MODE_EXTRA:
            if (s->gzip_flags & FEXTRA) {
                while (s->length > 0 && count >= 8) {
                    TAKE_BYTE(b);
                    HEADER_CRC(b);
                    s->length--;
                }
                if (s->length > 0) {
                    size_t n = (size_t)(in_end - in);
                    if (n > s->length) n = s->length;
                    /* Only past a byte: input may be NULL when its size is
                     * 0, and NULL + 0 is undefined before C2y. */
                    if (n > 0) {
                        s->crc = lc_crc32_add(s->crc, in, n);
                        in += n;
                        s->length -= (uint32_t)n;
                    }
                    if (s->length > 0) goto need_input;
                }
            }
            s->mode = MODE_NAME;
            break;

        case MODE_NAME:
        case MODE_COMMENT:
            if (s->gzip_flags & (s->mode == MODE_NAME ? FNAME : FCOMMENT)) {
                do {
                    TAKE_BYTE(b);
                    HEADER_CRC(b);
                } while (b != 0);
            }
            s->mode++;
            s->have = 0;
            s->value = 0;
            break;

        case MODE_HEADER_CRC:
            if (s->gzip_flags & FHCRC) {
                while (s->have < 2) {
                    TAKE_BYTE(b);
                    s->value |= b << (8 * s->have);
                    s->have++;
                }
                if (s->value != (s->crc & 0xffff)) goto corrupt;
            }
            s->crc = 0;
            s->final_block = 0;
            s->mode = MODE_BLOCK;
            break;

        /* --- Blocks --- */

        case MODE_BLOCK: {
            NEED(3);
            s->final_block = (uint32_t)(bits & 1);
            uint32_t type = (uint32_t)(bits >> 1) & 3;
            DROP(3);
            if (type == 0) {
                DROP(count & 7);
                s->have = 0;
                s->value = 0;
                s->mode = MODE_STORED_LENGTHS;
            } else if (type == 1) {
                if (s->tables != TABLES_FIXED) build_fixed(s);
                s->mode = MODE_SYMBOL;
            } else if (type == 2) {
                s->tables = TABLES_NONE;
                s->have = 0;
                s->mode = MODE_COUNTS;
            } else {
                goto corrupt;
            }
            break;
        }

        case MODE_STORED_LENGTHS:
            while (s->have < 4) {
                TAKE_BYTE(b);
                s->value |= b << (8 * s->have);
                s->have++;
            }
            if ((s->value & 0xffff) != (~s->value >> 16)) goto corrupt;
            s->length = s->value & 0xffff;
            s->mode = MODE_STORED;
            break;

        case MODE_STORED:
            while (s->length > 0 && count >= 8 && out < out_end) {
                *out++ = (uint8_t)bits;
                DROP(8);
                s->length--;
            }
            if (s->length > 0 && count < 8) {
                size_t n = (size_t)(in_end - in);
                if (n > s->length) n = s->length;
                if (n > (size_t)(out_end - out)) n = (size_t)(out_end - out);
                if (n > 0) {
                    lc_bytes_copy(out, in, n);
                    in += n;
                    out += n;
                    s->length -= (uint32_t)n;
                }
            }
            if (s->length > 0) {
                if (in == in_end && count < 8) goto need_input;
                result = lc_ok(LC_INFLATE_NEEDS_ROOM);
                goto leave;
            }
            s->mode = MODE_BLOCK_END;
            break;

        case MODE_COUNTS:
            if (s->have == 0) {
                NEED(5);
                s->literal_codes = (uint16_t)((bits & 31) + 257);
                DROP(5);
                if (s->literal_codes > 286) goto corrupt;
                s->have = 1;
            }
            if (s->have == 1) {
                NEED(5);
                s->distance_codes = (uint16_t)((bits & 31) + 1);
                DROP(5);
                if (s->distance_codes > 30) goto corrupt;
                s->have = 2;
            }
            NEED(4);
            s->length_codes = (uint16_t)((bits & 15) + 4);
            DROP(4);
            s->have = 0;
            s->mode = MODE_CODE_LENGTHS;
            break;

        case MODE_CODE_LENGTHS:
            while (s->have < s->length_codes) {
                NEED(3);
                s->lengths[length_order[s->have]] = (uint8_t)(bits & 7);
                DROP(3);
                s->have++;
            }
            for (uint32_t i = s->have; i < 19; i++) s->lengths[length_order[i]] = 0;
            /* The code-length code's table is distance_table's first 128
             * entries, until the distance code is built. */
            if (!build_table(s->lengths, 19, CODE_LENGTHS, s->distance_table, LENGTHS_ROOT,
                             NULL, NULL, NULL, NULL))
                goto corrupt;
            s->have = 0;
            s->mode = MODE_LENGTHS;
            break;

        case MODE_LENGTHS: {
            uint32_t total = (uint32_t)s->literal_codes + s->distance_codes;
            while (s->have < total) {
                uint32_t e;
                for (;;) {
                    e = s->distance_table[bits & ((1u << LENGTHS_ROOT) - 1)];
                    if (entry_bits(e) <= count) break;
                    PULL();
                }
                uint32_t symbol = entry_value(e);
                if (symbol < 16) {
                    DROP(entry_bits(e));
                    s->lengths[s->have++] = (uint8_t)symbol;
                    continue;
                }
                /* 16 repeats the length before 3 to 6 times, 17 a zero 3 to
                 * 10 times and 18 a zero 11 to 138 times: the code and its
                 * extra bits are one field. */
                uint32_t extra = symbol == 16 ? 2 : symbol == 17 ? 3 : 7;
                NEED(entry_bits(e) + extra);
                DROP(entry_bits(e));
                uint32_t repeat = (uint32_t)(bits & ((1u << extra) - 1)) + (symbol == 18 ? 11 : 3);
                DROP(extra);
                uint8_t fill = 0;
                if (symbol == 16) {
                    if (s->have == 0) goto corrupt;
                    fill = s->lengths[s->have - 1];
                }
                if (repeat > total - s->have) goto corrupt;
                while (repeat-- > 0) s->lengths[s->have++] = fill;
            }
            if (s->lengths[256] == 0) goto corrupt;
            if (!build_table(s->lengths, s->literal_codes, LITERALS, s->literal_table, LITERAL_ROOT,
                             s->literal_long, s->literal_first, s->literal_count, s->literal_index))
                goto corrupt;
            if (!build_table(s->lengths + s->literal_codes, s->distance_codes, DISTANCES,
                             s->distance_table, DISTANCE_ROOT, s->distance_long, s->distance_first,
                             s->distance_count, s->distance_index))
                goto corrupt;
            s->tables = TABLES_DYNAMIC;
            s->mode = MODE_SYMBOL;
            break;
        }

        /* --- Symbols --- */

        case MODE_SYMBOL: {
            if (in_end - in >= FAST_INPUT && out_end - out >= FAST_ROOM) {
                bool wrong = false;
                const uint32_t *literals = s->literal_table;
                const uint32_t *distances = s->distance_table;
                for (;;) {
                    if (in_end - in < FAST_INPUT || out_end - out < FAST_ROOM) break;
                    /* At least 56 bits: a length, its extra bits, a
                     * distance and its extra bits take 48 at most. */
                    bits |= load_64(in) << count;
                    in += (63 - count) >> 3;
                    count |= 56;
                    uint32_t e = literals[bits & ((1u << LITERAL_ROOT) - 1)];
                    if (entry_kind(e) == KIND_LITERAL) {
                        DROP(entry_bits(e));
                        *out++ = (uint8_t)entry_value(e);
                        e = literals[bits & ((1u << LITERAL_ROOT) - 1)];
                        if (entry_kind(e) == KIND_LITERAL) {
                            DROP(entry_bits(e));
                            *out++ = (uint8_t)entry_value(e);
                            continue;
                        }
                        if (count < 48) continue;
                    }
                    if (entry_kind(e) == KIND_LONG) e = literal_entry(s, bits);
                    if (entry_kind(e) == KIND_BASE) {
                        DROP(entry_bits(e));
                        uint32_t length = entry_value(e) + (uint32_t)(bits & ((1u << entry_extra(e)) - 1));
                        DROP(entry_extra(e));
                        e = distances[bits & ((1u << DISTANCE_ROOT) - 1)];
                        if (entry_kind(e) == KIND_LONG) e = distance_entry(s, bits);
                        DROP(entry_bits(e));
                        if (entry_kind(e) != KIND_BASE) {
                            wrong = true;
                            break;
                        }
                        uint32_t distance = entry_value(e) + (uint32_t)(bits & ((1u << entry_extra(e)) - 1));
                        DROP(entry_extra(e));
                        if (distance > member_window + (size_t)(out - member_start)) {
                            wrong = true;
                            break;
                        }
                        out = copy_match(out, out_start, length, distance, s->window, s->window_next);
                        continue;
                    }
                    if (entry_kind(e) == KIND_LITERAL) {
                        DROP(entry_bits(e));
                        *out++ = (uint8_t)entry_value(e);
                        continue;
                    }
                    DROP(entry_bits(e));
                    if (entry_kind(e) == KIND_END) {
                        s->mode = MODE_BLOCK_END;
                    } else {
                        wrong = true;
                    }
                    break;
                }
                /* Give back the whole bytes of the last load not used,
                 * which are this step's: bits held from a step before
                 * belong to the first symbol, which the loop used. */
                bits &= ((uint64_t)1 << count) - 1;
                size_t back = count >> 3;
                if (back > (size_t)(in - in_start)) back = (size_t)(in - in_start);
                in -= back;
                count -= (uint32_t)back * 8;
                bits &= ((uint64_t)1 << count) - 1;
                if (wrong) goto corrupt;
                if (s->mode != MODE_SYMBOL) break;
            }
            uint32_t e;
            for (;;) {
                e = literal_entry(s, bits);
                if (entry_bits(e) <= count) break;
                PULL();
            }
            uint32_t kind = entry_kind(e);
            if (kind == KIND_LITERAL) {
                if (out == out_end) {
                    result = lc_ok(LC_INFLATE_NEEDS_ROOM);
                    goto leave;
                }
                DROP(entry_bits(e));
                *out++ = (uint8_t)entry_value(e);
            } else if (kind == KIND_BASE) {
                DROP(entry_bits(e));
                s->length = entry_value(e);
                s->extra = entry_extra(e);
                s->mode = MODE_LENGTH_EXTRA;
            } else if (kind == KIND_END) {
                DROP(entry_bits(e));
                s->mode = MODE_BLOCK_END;
            } else {
                DROP(entry_bits(e));
                goto corrupt;
            }
            break;
        }

        case MODE_LENGTH_EXTRA:
            NEED(s->extra);
            s->length += (uint32_t)(bits & ((1u << s->extra) - 1));
            DROP(s->extra);
            s->mode = MODE_DISTANCE;
            break;

        case MODE_DISTANCE: {
            uint32_t e;
            for (;;) {
                e = distance_entry(s, bits);
                if (entry_bits(e) <= count) break;
                PULL();
            }
            DROP(entry_bits(e));
            if (entry_kind(e) != KIND_BASE) goto corrupt;
            s->distance = entry_value(e);
            s->extra = entry_extra(e);
            s->mode = MODE_DISTANCE_EXTRA;
            break;
        }

        case MODE_DISTANCE_EXTRA:
            NEED(s->extra);
            s->distance += (uint32_t)(bits & ((1u << s->extra) - 1));
            DROP(s->extra);
            if (s->distance > member_window + (size_t)(out - member_start)) goto corrupt;
            s->mode = MODE_COPY;
            break;

        case MODE_COPY: {
            size_t room = (size_t)(out_end - out);
            uint32_t n = room < s->length ? (uint32_t)room : s->length;
            if (n > 0) {
                out = copy_match(out, out_start, n, s->distance, s->window, s->window_next);
                s->length -= n;
            }
            if (s->length > 0) {
                result = lc_ok(LC_INFLATE_NEEDS_ROOM);
                goto leave;
            }
            s->mode = MODE_SYMBOL;
            break;
        }

        case MODE_BLOCK_END:
            if (!s->final_block) {
                s->mode = MODE_BLOCK;
                break;
            }
            /* The last block's last byte is used, but for its padding. No
             * whole byte is held here: the slow path reads a byte only
             * for a field that needs it, and the fast loop gives back the
             * whole bytes it loaded and did not use. So the input a raw
             * stream consumes ends with the byte of its last bit. */
            DROP(count & 7);
            if (!gzip) {
                s->mode = MODE_DONE;
                result = lc_ok(LC_INFLATE_DONE);
                goto leave;
            }
            if (out > crc_from) s->crc = lc_crc32_add(s->crc, crc_from, (size_t)(out - crc_from));
            crc_from = out;
            s->have = 0;
            s->value = 0;
            s->mode = MODE_TRAILER;
            break;

        /* --- gzip's trailer, and what follows it --- */

        case MODE_TRAILER:
            while (s->have < 8) {
                TAKE_BYTE(b);
                s->value |= b << (8 * (s->have & 3));
                s->have++;
                if (s->have == 4) {
                    if (s->value != s->crc) goto corrupt;
                    s->value = 0;
                }
            }
            if (s->value != (uint32_t)(member_before + (size_t)(out - member_start))) goto corrupt;
            s->mode = MODE_MEMBER_END;
            break;

        case MODE_MEMBER_END:
            if (count < 8 && in == in_end) {
                if (s->input_total + (uint64_t)(in - in_start) >= s->input_end) goto done;
                result = lc_ok(LC_INFLATE_NEEDS_INPUT);
                goto leave;
            }
            TAKE_BYTE(b);
            if (b == 31) {
                /* Another member: its output is a stream of its own. */
                member_start = out;
                member_before = 0;
                member_window = 0;
                s->crc = 0;
                HEADER_CRC(b);
                s->have = 1;
                s->gzip_flags = 0;
                s->mode = MODE_HEADER;
            } else if (b == 0) {
                s->mode = MODE_ZEROS;
            } else {
                goto corrupt;
            }
            break;

        case MODE_ZEROS:
            for (;;) {
                if (count < 8 && in == in_end) {
                    if (s->input_total + (uint64_t)(in - in_start) >= s->input_end) goto done;
                    result = lc_ok(LC_INFLATE_NEEDS_INPUT);
                    goto leave;
                }
                TAKE_BYTE(b);
                if (b != 0) goto corrupt;
            }

        default:
            /* No mode but these can be held: lc_inflate_step checked. */
            result = lc_err(LC_ERR_INVAL);
            goto leave;
        }
    }

need_input:
    /* Only here with every byte of input consumed: past the marked end of
     * the stream's input, more is an error. */
    if (s->input_total + (uint64_t)(in - in_start) >= s->input_end) {
        s->error_offset = s->input_total + (uint64_t)(in - in_start);
        goto failed;
    }
    result = lc_ok(LC_INFLATE_NEEDS_INPUT);
    goto leave;

corrupt: {
    /* The bits used so far, the last of them in the byte that ends the
     * field found wrong. */
    uint64_t used = (s->input_total + (uint64_t)(in - in_start)) * 8 - count;
    s->error_offset = used > 0 ? (used - 1) / 8 : 0;
    goto failed;
}

failed:
    s->mode = MODE_ERROR;
    s->error = LC_ERR_BADMSG;
    result = lc_err(LC_ERR_BADMSG);
    goto leave;

done:
    s->mode = MODE_DONE;
    result = lc_ok(LC_INFLATE_DONE);

leave:
    if (s->mode != MODE_ERROR) {
        if (gzip && out > crc_from) s->crc = lc_crc32_add(s->crc, crc_from, (size_t)(out - crc_from));
        keep_window(s, out_start, (size_t)(out - out_start));
    }
    s->member_output = member_before + (size_t)(out - member_start);
    s->bits = bits;
    s->bit_count = count;
    s->input_total += (uint64_t)(in - in_start);
    s->output_total += (uint64_t)(out - out_start);
    *consumed = (size_t)(in - in_start);
    *produced = (size_t)(out - out_start);
    return result;
}
