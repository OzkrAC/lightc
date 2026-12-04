#include <lightc/format.h>
#include <lightc/string.h>
#include <lightc/syscall.h>

/* The double's digits are found in 128-bit integers, which GCC and clang
 * have on both arches; __extension__ keeps -Wpedantic quiet about it. */
__extension__ typedef unsigned __int128 u128;

/* --- Internal helpers --- */

static void put(lc_format *fmt, char c) {
    if (fmt->used < fmt->capacity) {
        fmt->buffer[fmt->used] = c;
    } else {
        fmt->overflow = true;
    }
    fmt->used++;
}

static void put_bytes(lc_format *fmt, const char *str, size_t len) {
    for (size_t i = 0; i < len; i++) {
        put(fmt, str[i]);
    }
}

/* Render uint64 to a temp buffer, return pointer and length */
static const char *render_unsigned(uint64_t value, char *buf, size_t buf_size, size_t *out_len) {
    char *p = buf + buf_size;
    if (value == 0) {
        *--p = '0';
    } else {
        while (value > 0) {
            *--p = '0' + (value % 10);
            value /= 10;
        }
    }
    *out_len = (size_t)(buf + buf_size - p);
    return p;
}

static const char hex_chars[] = "0123456789abcdef";

static const char *render_hex(uint64_t value, char *buf, size_t buf_size, size_t *out_len) {
    char *p = buf + buf_size;
    if (value == 0) {
        *--p = '0';
    } else {
        while (value > 0) {
            *--p = hex_chars[value & 0xf];
            value >>= 4;
        }
    }
    *out_len = (size_t)(buf + buf_size - p);
    return p;
}

static const char *render_binary(uint64_t value, char *buf, size_t buf_size, size_t *out_len) {
    char *p = buf + buf_size;
    if (value == 0) {
        *--p = '0';
    } else {
        while (value > 0) {
            *--p = '0' + (value & 1);
            value >>= 1;
        }
    }
    *out_len = (size_t)(buf + buf_size - p);
    return p;
}

/* --- Start / Finish --- */

lc_format lc_format_start(char *buffer, size_t capacity) {
    lc_format fmt = {
        /* A zero-length buffer has no room even for the terminator; drop the
         * pointer so finish writes nothing (put never writes with capacity 0). */
        .buffer = capacity > 0 ? buffer : NULL,
        .capacity = capacity > 0 ? capacity - 1 : 0, /* reserve 1 for null */
        .used = 0,
        .overflow = false
    };
    return fmt;
}

size_t lc_format_finish(lc_format *fmt) {
    /* Null-terminate at the actual write position (clamped to capacity). With a
     * zero-length buffer there is nowhere to write it, so skip. */
    if (fmt->buffer != NULL) {
        size_t pos = fmt->used < fmt->capacity + 1 ? fmt->used : fmt->capacity;
        fmt->buffer[pos] = '\0';
    }
    return fmt->used;
}

size_t lc_format_length(const lc_format *fmt) {
    return fmt->used < fmt->capacity ? fmt->used : fmt->capacity;
}

bool lc_format_has_overflow(const lc_format *fmt) {
    return fmt->overflow;
}

/* --- Add content --- */

void lc_format_add_char(lc_format *fmt, char c) {
    put(fmt, c);
}

void lc_format_add_string(lc_format *fmt, const char *str, size_t length) {
    put_bytes(fmt, str, length);
}

void lc_format_add_text(lc_format *fmt, const char *str) {
    while (*str) {
        put(fmt, *str++);
    }
}

void lc_format_add_newline(lc_format *fmt) {
    put(fmt, '\n');
}

void lc_format_add_repeat(lc_format *fmt, char c, size_t count) {
    for (size_t i = 0; i < count; i++) {
        put(fmt, c);
    }
}

/* --- Numbers --- */

void lc_format_add_unsigned(lc_format *fmt, uint64_t value) {
    char buf[20];
    size_t len;
    const char *p = render_unsigned(value, buf, sizeof(buf), &len);
    put_bytes(fmt, p, len);
}

void lc_format_add_signed(lc_format *fmt, int64_t value) {
    if (value < 0) {
        put(fmt, '-');
        /* Handle INT64_MIN safely */
        lc_format_add_unsigned(fmt, (uint64_t)(-(value + 1)) + 1);
    } else {
        lc_format_add_unsigned(fmt, (uint64_t)value);
    }
}

void lc_format_add_hex(lc_format *fmt, uint64_t value) {
    put(fmt, '0');
    put(fmt, 'x');
    char buf[16];
    size_t len;
    const char *p = render_hex(value, buf, sizeof(buf), &len);
    put_bytes(fmt, p, len);
}

void lc_format_add_hex_raw(lc_format *fmt, uint64_t value) {
    char buf[16];
    size_t len;
    const char *p = render_hex(value, buf, sizeof(buf), &len);
    put_bytes(fmt, p, len);
}

void lc_format_add_binary(lc_format *fmt, uint64_t value) {
    put(fmt, '0');
    put(fmt, 'b');
    char buf[64];
    size_t len;
    const char *p = render_binary(value, buf, sizeof(buf), &len);
    put_bytes(fmt, p, len);
}

void lc_format_add_byte_hex(lc_format *fmt, uint8_t value) {
    put(fmt, hex_chars[value >> 4]);
    put(fmt, hex_chars[value & 0xf]);
}

void lc_format_add_pointer(lc_format *fmt, const void *ptr) {
    lc_format_add_hex(fmt, (uint64_t)(uintptr_t)ptr);
}

void lc_format_add_bool(lc_format *fmt, bool value) {
    if (value) {
        put_bytes(fmt, "true", 4);
    } else {
        put_bytes(fmt, "false", 5);
    }
}

/* --- Padded numbers --- */

void lc_format_add_unsigned_padded(lc_format *fmt, uint64_t value,
                                   uint32_t width, char pad) {
    char buf[20];
    size_t len;
    const char *p = render_unsigned(value, buf, sizeof(buf), &len);

    if (len < width) {
        lc_format_add_repeat(fmt, pad, width - len);
    }
    put_bytes(fmt, p, len);
}

void lc_format_add_signed_padded(lc_format *fmt, int64_t value,
                                 uint32_t width, char pad) {
    /* Render to temp buffer first to know total length */
    char tmp[21]; /* sign + 20 digits */
    size_t tmp_len = 0;

    if (value < 0) {
        tmp[0] = '-';
        tmp_len = 1;
        char nbuf[20];
        size_t nlen;
        uint64_t uval = (uint64_t)(-(value + 1)) + 1;
        const char *p = render_unsigned(uval, nbuf, sizeof(nbuf), &nlen);
        for (size_t i = 0; i < nlen; i++) tmp[tmp_len++] = p[i];
    } else {
        char nbuf[20];
        size_t nlen;
        const char *p = render_unsigned((uint64_t)value, nbuf, sizeof(nbuf), &nlen);
        for (size_t i = 0; i < nlen; i++) tmp[tmp_len++] = p[i];
    }

    /* Zeros go after the sign, as printf's %06d puts them: "-00042" */
    if (tmp_len < width && pad == '0' && value < 0) {
        put(fmt, '-');
        lc_format_add_repeat(fmt, '0', width - tmp_len);
        put_bytes(fmt, tmp + 1, tmp_len - 1);
        return;
    }
    if (tmp_len < width) {
        lc_format_add_repeat(fmt, pad, width - tmp_len);
    }
    put_bytes(fmt, tmp, tmp_len);
}

void lc_format_add_hex_padded(lc_format *fmt, uint64_t value, uint32_t width) {
    char buf[16];
    size_t len;
    const char *p = render_hex(value, buf, sizeof(buf), &len);

    if (len < width) {
        lc_format_add_repeat(fmt, '0', width - len);
    }
    put_bytes(fmt, p, len);
}

/* --- Padded strings --- */

void lc_format_add_string_left(lc_format *fmt, const char *str, size_t length,
                               uint32_t width, char pad) {
    put_bytes(fmt, str, length);
    if (length < width) {
        lc_format_add_repeat(fmt, pad, width - length);
    }
}

void lc_format_add_string_right(lc_format *fmt, const char *str, size_t length,
                                uint32_t width, char pad) {
    if (length < width) {
        lc_format_add_repeat(fmt, pad, width - length);
    }
    put_bytes(fmt, str, length);
}

/* --- Floating-point --- */

static const uint64_t pow10_table[] = {
    1ULL,                    /* 0 */
    10ULL,                   /* 1 */
    100ULL,                  /* 2 */
    1000ULL,                 /* 3 */
    10000ULL,                /* 4 */
    100000ULL,               /* 5 */
    1000000ULL,              /* 6 */
    10000000ULL,             /* 7 */
    100000000ULL,            /* 8 */
    1000000000ULL,           /* 9 */
    10000000000ULL,          /* 10 */
    100000000000ULL,         /* 11 */
    1000000000000ULL,        /* 12 */
    10000000000000ULL,       /* 13 */
    100000000000000ULL,      /* 14 */
    1000000000000000ULL,     /* 15 */
    10000000000000000ULL,    /* 16 */
    100000000000000000ULL,   /* 17 */
    1000000000000000000ULL,  /* 18 */
};

/* Print the exact integer value of a finite double >= 2^64. Such values have no
 * fractional bits, so the integer is significand << (E-52) — up to ~1024 bits.
 * Build it as a little-endian binary big-integer and emit decimal digits by
 * repeated division by 10. */
static void put_huge_double_int(lc_format *fmt, uint64_t significand, int shift) {
    uint8_t mag[128] = {0};                 /* little-endian binary, up to 1024 bits */
    int nbytes = (shift + 53 + 7) / 8;
    if (nbytes > (int)sizeof(mag)) nbytes = (int)sizeof(mag);
    for (int i = 0; i < 53; i++) {
        if (significand & (1ULL << i)) {
            int bitpos = shift + i;
            int byi = bitpos >> 3;
            if (byi < nbytes) mag[byi] |= (uint8_t)(1u << (bitpos & 7));
        }
    }
    char dec[400];
    int dlen = 0;
    int hi = nbytes;
    while (hi > 0 && mag[hi - 1] == 0) hi--;
    if (hi == 0) { put(fmt, '0'); return; }
    while (hi > 0) {
        uint32_t rem = 0;
        for (int i = hi - 1; i >= 0; i--) {
            uint32_t cur = (rem << 8) | mag[i];
            mag[i] = (uint8_t)(cur / 10);
            rem = cur % 10;
        }
        dec[dlen++] = (char)('0' + rem);
        while (hi > 0 && mag[hi - 1] == 0) hi--;
    }
    for (int i = dlen - 1; i >= 0; i--) put(fmt, dec[i]);
}

void lc_format_add_double_precision(lc_format *fmt, double value, uint32_t precision) {
    /* Type-pun to inspect bits */
    uint64_t bits;
    __builtin_memcpy(&bits, &value, 8);

    uint32_t sign = (uint32_t)(bits >> 63);
    uint32_t exponent = (uint32_t)((bits >> 52) & 0x7FF);
    uint64_t mantissa = bits & 0x000FFFFFFFFFFFFFULL;

    /* Handle special cases */
    if (exponent == 0x7FF) {
        if (mantissa != 0) {
            put_bytes(fmt, "nan", 3);
        } else if (sign) {
            put_bytes(fmt, "-inf", 4);
        } else {
            put_bytes(fmt, "inf", 3);
        }
        return;
    }

    /* Handle negative zero */
    if (sign && exponent == 0 && mantissa == 0) {
        put(fmt, '-');
        put(fmt, '0');
        if (precision > 0) {
            put(fmt, '.');
            for (uint32_t i = 0; i < precision; i++) {
                put(fmt, '0');
            }
        }
        return;
    }

    /* Handle sign */
    if (sign) {
        put(fmt, '-');
        value = -value;
    }

    /* Clamp precision to table size */
    if (precision > 18) {
        precision = 18;
    }

    /* Values >= 2^64 overflow uint64_t but are finite integers (no fractional
     * bits at that magnitude) — print the exact integer rather than "inf". */
    if (value >= 18446744073709551616.0) {
        uint64_t sig = (1ULL << 52) | mantissa;   /* implicit leading 1 (normal) */
        int E = (int)exponent - 1023;              /* unbiased exponent; >= 64 here */
        put_huge_double_int(fmt, sig, E - 52);
        if (precision > 0) {
            put(fmt, '.');
            for (uint32_t i = 0; i < precision; i++) put(fmt, '0');
        }
        return;
    }

    /*
     * value < 2^64 here, and is significand * 2^e exactly: the 53 bits of
     * a normal double, or the 52 of a subnormal one. Its whole part is
     * int_part, and its fraction frac_bits / 2^shift. The digits after the
     * point are frac_bits * 10^precision / 2^shift, rounded to the nearest
     * and a tie to the even digit, as printf rounds them, and they are
     * found in integers: frac_bits < 2^53 and 10^18 < 2^60, so the product
     * fits 128 bits, and the rounding is decided on the exact value, not on
     * a double that is itself rounded. A fraction of more than 113 bits is
     * below half a unit of the last digit, and so is dropped. At precision
     * 0 the tie goes to an even int_part.
     */
    uint64_t significand = exponent == 0 ? mantissa : (mantissa | (1ULL << 52));
    int e = exponent == 0 ? -1074 : (int)exponent - 1075;
    uint64_t int_part = 0, frac_bits = 0;
    uint32_t shift = 0;
    if (e >= 0) {
        int_part = significand << e;        /* e <= 11, as value < 2^64 */
    } else {
        shift = (uint32_t)-e;
        if (shift < 64) {
            int_part = significand >> shift;
            frac_bits = significand & ((1ULL << shift) - 1);
        } else {
            frac_bits = significand;
        }
    }

    uint64_t pow10 = pow10_table[precision];
    uint64_t frac_int = 0;
    if (frac_bits != 0 && shift <= 113) {
        /* The product's two words, and every shift below of one word, as
         * GCC at -Os calls libgcc's __ashlti3 and __lshrti3 for a variable
         * shift of two, and lightc links no libgcc. 1 <= shift <= 113, and
         * product >> shift < 10^precision fits one word. The rest, product
         * mod 2^shift, is above half when bit shift - 1 is set and a bit
         * below it is, and is half when only that bit is. */
        u128 product = (u128)frac_bits * pow10;
        uint64_t p_hi = (uint64_t)(product >> 64), p_lo = (uint64_t)product;
        uint32_t b = shift - 1;
        bool half_bit, below;
        if (shift >= 64) {
            frac_int = p_hi >> (shift - 64);
        } else {
            frac_int = (p_lo >> shift) | (p_hi << (64 - shift));
        }
        if (b >= 64) {
            half_bit = (p_hi >> (b - 64)) & 1;
            below = p_lo != 0 || (p_hi & ((1ULL << (b - 64)) - 1)) != 0;
        } else {
            half_bit = (p_lo >> b) & 1;
            below = (p_lo & ((1ULL << b) - 1)) != 0;
        }
        uint64_t last = precision > 0 ? frac_int : int_part;
        if (half_bit && (below || (last & 1))) {
            if (precision > 0) frac_int++;
            else int_part++;
        }
    }

    /* A fraction that rounds up to a whole unit, as 0.9999999 does at
     * precision 6. int_part < 2^53 when there is a fraction, so it does not
     * wrap. */
    if (precision > 0 && frac_int >= pow10) {
        int_part++;
        frac_int = 0;
    }

    if (precision == 0) {
        char buf[20];
        size_t len;
        const char *p = render_unsigned(int_part, buf, sizeof(buf), &len);
        put_bytes(fmt, p, len);
        return;
    }

    /* Render integer part */
    char ibuf[20];
    size_t ilen;
    const char *ip = render_unsigned(int_part, ibuf, sizeof(ibuf), &ilen);
    put_bytes(fmt, ip, ilen);

    /* Decimal point */
    put(fmt, '.');

    /* Render fractional part, zero-padded to precision digits */
    char fbuf[20];
    size_t flen;
    const char *fp = render_unsigned(frac_int, fbuf, sizeof(fbuf), &flen);

    /* Leading zeros */
    if (flen < precision) {
        for (uint32_t i = 0; i < precision - (uint32_t)flen; i++) {
            put(fmt, '0');
        }
    }
    put_bytes(fmt, fp, flen);
}

void lc_format_add_double(lc_format *fmt, double value) {
    lc_format_add_double_precision(fmt, value, 6);
}

/* --- One call: LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE --- */

void lc_format_add_args(lc_format *fmt, const lc_format_arg *args) {
    for (; args->kind != LC_FORMAT_ARG_END; args++) {
        uint64_t value = args->value;
        switch (args->kind) {
        case LC_FORMAT_ARG_TEXT: {
            const char *text = (const char *)(uintptr_t)value;
            lc_format_add_text(fmt, text != NULL ? text : "(null)");
            break;
        }
        case LC_FORMAT_ARG_SIGNED:
            lc_format_add_signed(fmt, (int64_t)value);
            break;
        case LC_FORMAT_ARG_UNSIGNED:
            lc_format_add_unsigned(fmt, value);
            break;
        case LC_FORMAT_ARG_BOOL:
            lc_format_add_bool(fmt, value != 0);
            break;
        case LC_FORMAT_ARG_CHAR:
            lc_format_add_char(fmt, (char)(unsigned char)value);
            break;
        case LC_FORMAT_ARG_DOUBLE: {
            double d;
            __builtin_memcpy(&d, &value, sizeof d);
            lc_format_add_double(fmt, d);
            break;
        }
        case LC_FORMAT_ARG_POINTER:
            lc_format_add_hex(fmt, value);
            break;
        default:
            break;      /* a kind this library does not know adds nothing */
        }
    }
}

lc_result lc_format_args(char *buffer, size_t size, const lc_format_arg *args) {
    lc_format fmt = lc_format_start(buffer, size);
    lc_format_add_args(&fmt, args);
    size_t whole = lc_format_finish(&fmt);
    /* The text and its NUL need whole + 1 bytes: a size of 0 holds neither. */
    return (lc_result){
        .value = (int64_t)lc_format_length(&fmt),
        .error = whole >= size ? LC_ERR_NAMETOOLONG : LC_OK,
    };
}

lc_result lc_format_print_line(int32_t fd, const lc_format_arg *args) {
    /* The text takes at most LC_PRINT_LINE_MAX - 1 bytes, as lc_format keeps
     * one for a NUL, and the newline goes in that byte instead. */
    char line[LC_PRINT_LINE_MAX];
    lc_format fmt = lc_format_start(line, sizeof line);
    lc_format_add_args(&fmt, args);
    size_t length = lc_format_length(&fmt);
    bool cut = lc_format_has_overflow(&fmt);
    if (cut) {
        lc_bytes_copy(line + length - 3, "...", 3);
    }
    line[length++] = '\n';

    lc_sysret written = lc_kernel_write_all(fd, line, length);
    if (written < 0) return lc_err((int32_t)-written);
    return (lc_result){ .value = written, .error = cut ? LC_ERR_NAMETOOLONG : LC_OK };
}
