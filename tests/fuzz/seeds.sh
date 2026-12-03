#!/bin/sh
# tests/fuzz/seeds.sh — write the hand-made seed inputs of the fuzz targets.
#
# Usage: sh tests/fuzz/seeds.sh DIR
#
# Writes DIR/WHAT/SEED for each target, WHAT being the name of its corpus,
# as format for diff_format: a few inputs of the form the comment at the
# top of the target gives, that reach each of its operations and the
# cases that matter, such as the ties of rounding, the ends of a year and
# lines cut short. The committed corpus, tests/fuzz/corpus/WHAT/, is these
# seeds and what fuzzing found, minimized with libFuzzer's -merge=1:
# `sh ci/fuzz.sh merge NAME DIR...` makes it again from them, itself and
# the directories given. A target that joins the lane adds a block here,
# or none when it starts from a corpus of files, as of a format's samples.

set -eu
[ $# -eq 1 ] || { echo "usage: sh tests/fuzz/seeds.sh DIR" >&2; exit 2; }
out=$1

# b N...: the bytes of the numbers given, 0 to 255.
b() {
    for v in "$@"; do
        printf "\\$(printf '%03o' "$v")"
    done
}
# u16 N, u32 N: a number, little-endian.
u16() { b $(($1 & 255)) $(($1 >> 8 & 255)); }
u32() { b $(($1 & 255)) $(($1 >> 8 & 255)) $(($1 >> 16 & 255)) $(($1 >> 24 & 255)); }
# u64 LO HI: a 64-bit number from its two 32-bit halves.
u64() { u32 "$1"; u32 "$2"; }
# t TEXT: the text's bytes.
t() { printf '%s' "$1"; }
# piece TEXT: fuzz_readline's WRITE of the text, of up to 255 bytes.
piece() { b 0 ${#1}; t "$1"; }

# seed WHAT NAME: the file of seed NAME of corpus WHAT, made empty.
seed() {
    mkdir -p "$out/$1"
    file="$out/$1/$2"
    : > "$file"
}

# --- diff_format: a buffer size, then operations (see diff_format.c) ---
#
# Kinds: 0 signed, 1 unsigned, 2 hex, 3 hex_raw, 4 binary, 5 byte_hex,
# 6 pointer, 7 bool, 8 unsigned_padded, 9 signed_padded, 10 hex_padded,
# 11 string_left, 12 string_right, 13 string, 14 text, 15 char, 16 double,
# 17 double_precision, 18 newline. An integer is a spec byte, whose low
# bits modulo 9 count its bytes and whose bit 4 makes it negative, then
# its bytes; a double is a spec byte, odd for an integer times 2 to the
# minus (spec >> 1) % 70, even for its 64 bits.

seed format every-kind
{
    u16 200
    b 0 1 42                        # signed 42
    b 0 17 214                      # signed -42
    b 1 0                           # unsigned 0
    b 2 1 255                       # hex 0xff
    b 3 8; u64 0xffffffff 0xffffffff   # hex_raw UINT64_MAX
    b 4 1 5                         # binary 0b101
    b 5 1 171                       # byte_hex ab
    b 6 0                           # pointer NULL
    b 6 2 52 18                     # pointer 0x1234
    b 7 1 1                         # bool true
    b 8 1; u16 6; b 1 42            # unsigned_padded 42, width 6, zeros
    b 9 1; u16 6; b 17 214          # signed_padded -42, width 6, zeros
    b 9 0; u16 6; b 17 214          # signed_padded -42, width 6, spaces
    b 10; u16 16; b 2 205 171       # hex_padded 0xabcd, width 16
    b 11; u16 10; b 3; t abc        # string_left "abc", width 10
    b 12; u16 10; b 3; t abc        # string_right "abc", width 10
    b 13 5; t hello                 # string "hello"
    b 14 5; t world                 # text "world"
    b 15 1 120                      # char 'x'
    b 15 0                          # char NUL
    b 16 0; u64 0x9999999a 0x3fb99999   # double 0.1
    b 17 2 7 1 1                    # double_precision 1/8 at 2: a tie
    b 18                            # newline
} >> "$file"

seed format doubles
{
    u16 0
    b 17 0 0; u64 0 0x40040000          # 2.5 at 0: "2"
    b 17 0 0; u64 0 0x400c0000          # 3.5 at 0: "4"
    b 17 0 0; u64 0 0x3fe00000          # 0.5 at 0: "0"
    b 17 6 0; u64 0xca501acb 0x3fefffff # 0.9999999 at 6: carries
    b 17 6 0; u64 0xf39085f5 0x3feffffe # 0.9999995 at 6
    b 17 6 0; u64 0x8800759c 0x7e37e43c # 1e300: all its digits
    b 17 0 0; u64 0xffffffff 0x7fefffff # DBL_MAX
    b 17 39 0; u64 1 0                  # the least subnormal, at 39
    b 17 18 0; u64 0x8b70e62b 0x00001268   # a subnormal, at 18
    b 17 6 0; u64 0 0x80000000          # -0.0
    b 17 6 0; u64 0 0xfff80000          # a NaN whose sign is set
    b 17 3 0; u64 0 0x7ff00000          # inf
    b 17 3 0; u64 0 0xfff00000          # -inf
    b 17 18 0; u64 0x9999999a 0x3fb99999   # 0.1 at 18
    b 17 19 0; u64 0x9999999a 0x3fb99999   # 0.1 at 19 (FMT-frac-digits)
    b 17 39 0; u64 0x9fbe76c9 0x40fe240c   # 123456.789 at 39
    b 16 0; u64 0 0x43f00000            # 2^64
    b 16 0; u64 0x60913d00 0x43e158e4   # 1e19
    b 17 7 0; u64 0 0x3f800000          # 0.0078125 at 7
    b 17 6 0; u64 0 0x3f800000          # 0.0078125 at 6: a tie
    b 17 1 3 1 3                        # 3/2 at 1
    b 17 3 25 1 9                       # 9/2^12 at 3
} >> "$file"

seed format cut
{
    u16 5
    b 14 11; t 'hello world'
    b 8 0; u16 1024; b 0
    b 0 8; u64 0 0x80000000         # INT64_MIN
} >> "$file"

seed format wide
{
    u16 1023
    b 9 1; u16 25; b 8; u64 0 0x80000000   # INT64_MIN, width 25, zeros
    b 11; u16 1024; b 0                    # "" in 1024 spaces
    b 16 0; u64 0xffffffff 0xffefffff      # -DBL_MAX
} >> "$file"

# --- diff_time: operations (see diff_time.c) ---
#
# Kinds: 0 FROM_UNIX (a shift, 8 bytes, a buffer size modulo 41), 1 TO_UNIX
# (a year of 4 bytes, then the month, day, hour, minute and second, a byte
# each, modulo their ranges), 2 WIDE (a year and a day of 4 bytes, a month
# byte, an hour of 3 bytes, a minute of 3 and a second of 4).

seed time epochs
{
    b 0 0; u64 0 0; b 40                       # the epoch
    b 0 0; u64 0xffffffff 0xffffffff; b 40     # -1
    b 0 0; u64 1773610200 0; b 40              # 2026-03-15 21:30:00
    b 0 0; u64 951782400 0; b 40               # 2000-02-29
    b 0 0; u64 0x886e0900 0xfffffff1; b 40     # 0001-01-01
    b 0 0; u64 0x868b8400 0xfffffff1; b 40     # 0000-01-01
    b 0 0; u64 0x84aa5080 0xfffffff1; b 40     # -0001-01-01
    b 0 0; u64 0xfff4417f 0x3a; b 40           # 9999-12-31 23:59:59
    b 0 0; u64 0xfff44180 0x3a; b 40           # 10000-01-01
    b 0 8; u64 0xffffffff 0x7fffffff; b 40     # far ahead, near INT32_MAX years
    b 0 0; u64 0 0x80000000; b 40              # INT64_MIN, outside the range
    b 0 0; u64 1773610200 0; b 5               # cut to 4 bytes
    b 0 0; u64 1773610200 0; b 0               # a buffer of 0 bytes
    b 0 0; u64 1773610200 0; b 1               # room for the NUL alone
} >> "$file"

seed time fields
{
    b 1; u32 2026; b 1 27 23 59 60             # 2026-02-28 23:59:60
    b 1; u32 2024; b 1 30 0 0 0                # 2024-02-31: March 2
    b 1; u32 0xffffffff; b 0 0 0 0 0           # -0001-01-01
    b 1; u32 0x7fffffff; b 11 30 23 59 59      # the last second of INT32_MAX
    b 1; u32 0x80000000; b 0 0 0 0 0           # INT32_MIN: past timegm's range
    b 2; u32 1970; b 0; u32 0xffffffff; b 255 255 3 255 255 127 255 255 255 15   # day -1, the time 0
    b 2; u32 2000; b 5; u32 400; b 255 255 7 255 255 255 255 255 255 31   # far past each range
} >> "$file"

# --- model_hashmap: operations (see model_hashmap.c) ---
#
# Kinds: 0 SET (a key, a value byte, NULL when 0 modulo 8), 1 GET,
# 2 CONTAINS, 3 REMOVE (a key each), 4 ITERATE (a byte, where to stop),
# 5 ITERATE_REMOVE (8 bytes, which keys to remove), 6 FILL (a base and a
# count), 7 CLEAR. A key is a byte, odd for "k" and a byte's number, even
# for (byte >> 1) % 17 bytes of the input.

seed hashmap basics
{
    b 0 1 1 1          # SET k1
    b 0 1 2 8          # SET k2 to NULL
    b 0 6; t abc; b 1  # SET "abc"
    b 1 1 1            # GET k1
    b 1 1 2            # GET k2: NULL, but there
    b 2 1 2            # CONTAINS k2
    b 2 1 3            # CONTAINS k3
    b 0 1 1 1          # SET k1 again
    b 3 1 1            # REMOVE k1
    b 3 1 1            # REMOVE k1 again
    b 1 6; t abc       # GET "abc"
    b 0 0 1            # SET ""
    b 1 0              # GET ""
    b 4 0              # ITERATE
    b 7                # CLEAR
    b 1 1 2            # GET k2 after CLEAR
} >> "$file"

seed hashmap growth
{
    b 6 0 200          # FILL f0 to f199
    b 4 0              # ITERATE
    b 4 5              # ITERATE, stopping after 5
    b 3 1 7            # REMOVE k7, not there
    b 6 100 200        # FILL f100 to f299, half of them again
    b 5; u64 0x55555555 0x55555555   # ITERATE_REMOVE every other one
    b 4 0
    b 5; u64 0xffffffff 0xffffffff   # ITERATE_REMOVE all
    b 4 0
    b 7
} >> "$file"

seed hashmap churn
{
    i=0
    while [ $i -lt 64 ]; do
        b 0 1 $i 1
        b 3 1 $(((i * 7) % 64))
        i=$((i + 1))
    done
    b 4 0
} >> "$file"

# --- fuzz_readline: a mode, a buffer size, operations (see fuzz_readline.c) ---
#
# Mode: 0 a pipe, 1 a memfd. Kinds: 0 WRITE (a length byte, then the
# bytes), 1 READ_LINE (a byte: 255 for 4096 bytes, else modulo 81),
# 2 READ_BYTE, 3 READ_BYTES (2 bytes modulo 301), 4 IS_END, 5 CLOSE.

seed readline pipe-pieces
{
    b 0; u16 4
    piece 'hello
world
'
    b 1 80 1 80 1 80               # two lines, then LC_ERR_AGAIN
    piece partial
    b 1 80                         # "partial", cut short
    piece ' line
'
    b 1 80                         # " line"
    piece abcdefghij
    b 2 2                          # two bytes
    b 3; u16 5                     # five
    b 3; u16 300                   # the rest, then LC_ERR_AGAIN
    b 4 5                          # IS_END, CLOSE
    b 1 80 4
} >> "$file"

seed readline file-long-lines
{
    b 1; u16 7
    piece 'a line longer than the buffer of 8 bytes
'
    b 1 8                          # cut to 7 bytes, the rest skipped
    piece 'x
'
    b 1 1                          # a buffer of 1 byte: an empty line
    b 1 0                          # a buffer of 0 bytes
    piece 'tail!'
    b 1 3 1 3 1 3                  # then the end of the file, which lasts
    piece late
    b 1 80 4
} >> "$file"

seed readline default-buffer
{
    b 0; u16 0
    piece '
'
    piece '
'
    b 1 255 1 255
    piece no-newline
    b 5
    b 1 255 1 255
} >> "$file"

# --- fuzz_inflate: a shape, a seed, a stream (see fuzz_inflate.c) ---
#
# The shape's bit 0 is the format, 0 raw DEFLATE and 1 gzip; bits 1 to 3
# and 4 to 6 the classes of the input pieces and of the room, from 0 for
# pieces of 0 to 1 byte to 7 for all of it; bit 7 the late mark. The seed
# is 8 bytes. The streams are written a field at a time, as RFC 1951 packs
# them: bits V N puts the N bits of V, the lowest first; huff C N the code
# C of N bits, its highest bit first; bits_end pads the last byte with
# zeros. fixed S puts the fixed code of the literal/length symbol S,
# literals TEXT each byte of the text as a fixed literal. A dynamic block
# is written by hand: its counts, its code-length code's lengths in RFC
# 1951's order (16 17 18 0 8 7 9 6 10 5 11 4 12 3 13 2 14 1 15), and the
# lengths of its codes in that code, which the comments give.

bit_word=0 bit_count=0
bits() {
    bit_word=$((bit_word | ($1 << bit_count)))
    bit_count=$((bit_count + $2))
    while [ $bit_count -ge 8 ]; do
        b $((bit_word & 255))
        bit_word=$((bit_word >> 8))
        bit_count=$((bit_count - 8))
    done
}
huff() {
    huff_reversed=0 huff_bit=0
    while [ $huff_bit -lt "$2" ]; do
        huff_reversed=$(((huff_reversed << 1) | (($1 >> huff_bit) & 1)))
        huff_bit=$((huff_bit + 1))
    done
    bits $huff_reversed "$2"
}
bits_end() {
    if [ $bit_count -gt 0 ]; then b $((bit_word & 255)); fi
    bit_word=0 bit_count=0
}
fixed() {
    if [ "$1" -lt 144 ]; then huff $((48 + $1)) 8
    elif [ "$1" -lt 256 ]; then huff $((400 + $1 - 144)) 9
    elif [ "$1" -lt 280 ]; then huff $(($1 - 256)) 7
    else huff $((192 + $1 - 280)) 8
    fi
}
# The byte values of TEXT, one a word.
byte_values() { printf '%s' "$1" | od -An -tu1; }
literals() {
    for v in $(byte_values "$1"); do fixed "$v"; done
}
# fixed_block FINAL TEXT: a fixed block of the text's literals.
fixed_block() {
    bits "$1" 1; bits 1 2
    literals "$2"
    fixed 256
}
# stored FINAL TEXT: a stored block of the text, from a byte's start.
stored() {
    bits "$1" 1; bits 0 2; bits_end
    u16 ${#2}; u16 $((65535 - ${#2})); t "$2"
}
# crc_add N...: the CRC-32 of the bytes given, after crc's, into crc.
crc_add() {
    crc=$((crc ^ 0xffffffff))
    for v in "$@"; do
        crc=$((crc ^ v)) crc_bit=0
        while [ $crc_bit -lt 8 ]; do
            if [ $((crc & 1)) -eq 1 ]; then crc=$(((crc >> 1) ^ 0xedb88320)); else crc=$((crc >> 1)); fi
            crc_bit=$((crc_bit + 1))
        done
    done
    crc=$((crc ^ 0xffffffff))
}
# member KIND TEXT: a gzip member of the text, in one fixed or stored block.
member() {
    b 31 139 8 0 0 0 0 0 0 3
    if [ "$1" = fixed ]; then fixed_block 1 "$2"; bits_end; else stored 1 "$2"; fi
    crc=0; crc_add $(byte_values "$2")
    u32 $crc; u32 ${#2}
}
# inflate_seed NAME SHAPE: a seed of fuzz_inflate, its shape and a seed of
# its own written, the stream to follow.
inflate_seed() {
    seed inflate "$1"
    { b "$2"; u64 $((0x5eed0000 + ${#1})) 0x9e3779b9; } >> "$file"
}

inflate_seed raw-stored 0x00
{
    stored 0 'lightc '
    stored 1 'stored'
} >> "$file"

inflate_seed raw-fixed 0x92
{
    bits 1 1; bits 1 2
    literals abc
    fixed 263; huff 2 5             # length 9, distance 3: abcabcabc
    literals x
    fixed 285; huff 0 5             # length 258, distance 1
    fixed 256
    bits_end
} >> "$file"

# A dynamic block: HLIT 258, HDIST 2, HCLEN 18; the code-length code gives
# 2 one bit and 1 and 18 two; the literal/length code gives a, b, 256 and
# 257 two bits each, and the distance code distances 1 and 2 one each.
inflate_seed raw-dynamic 0x24
{
    bits 1 1; bits 2 2
    bits 1 5; bits 1 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7             # 97 zeros
    huff 0 1; huff 0 1              # a and b: 2
    huff 3 2; bits 127 7            # 138 zeros
    huff 3 2; bits 8 7              # 19 zeros
    huff 0 1; huff 0 1              # 256 and 257: 2
    huff 2 2; huff 2 2              # distances 1 and 2: 1
    huff 0 2; huff 1 2              # ab
    huff 3 2; huff 1 1              # length 3, distance 2: aba
    huff 3 2; huff 0 1              # length 3, distance 1: aaa
    huff 2 2                        # the end of the block
    bits_end
} >> "$file"

# The incomplete distance code RFC 1951 allows: one code of one bit, for
# distance 1. HDIST is 1 and its length 1; the rest as raw-dynamic.
inflate_seed raw-one-distance 0x36
{
    bits 1 1; bits 2 2
    bits 1 5; bits 0 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1; huff 0 1
    huff 2 2                        # distance 1: 1
    huff 0 2; huff 1 2              # ab
    huff 3 2; huff 0 1              # length 3, distance 1: bbb
    huff 3 2; huff 1 1              # length 3 and the code of no distance: an error
    bits_end
} >> "$file"

# The other incomplete code RFC 1951 allows: a distance code of no symbol,
# after which a match is an error. HDIST is 1 and its length 0; the
# code-length code gives 2 one bit and 0 and 18 two.
inflate_seed raw-no-distance 0x58
{
    bits 0 1; bits 2 2
    bits 1 5; bits 0 5; bits 12 4
    for v in 0 0 2 2 0 0 0 0 0 0 0 0 0 0 0 1; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1; huff 0 1
    huff 2 2                        # distance 1: 0
    huff 0 2; huff 1 2; huff 0 2; huff 1 2   # abab
    huff 2 2                        # the end of the block
    fixed_block 1 'after'
    bits_end
} >> "$file"

inflate_seed raw-no-distance-match 0x00
{
    bits 1 1; bits 2 2
    bits 1 5; bits 0 5; bits 12 4
    for v in 0 0 2 2 0 0 0 0 0 0 0 0 0 0 0 1; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1; huff 0 1
    huff 2 2
    huff 0 2; huff 1 2
    huff 3 2                        # length 3, and no distance code: an error
    bits 0 8
    bits_end
} >> "$file"

# A literal/length code of one symbol of one bit, the end of the block:
# HLIT 257, HDIST 1, HCLEN 18; the code-length code gives 1 and 18 one bit
# each; 256 zeros, 256 and distance 1 one bit each.
inflate_seed raw-one-literal 0xe6
{
    bits 0 1; bits 2 2
    bits 0 5; bits 0 5; bits 14 4
    for v in 0 0 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 1; do bits $v 3; done
    huff 1 1; bits 127 7            # 138 zeros
    huff 1 1; bits 107 7            # 118 zeros
    huff 0 1; huff 0 1              # 256 and distance 1: 1
    huff 0 1                        # the end of the block
    fixed_block 1 x
    bits_end
} >> "$file"

inflate_seed raw-one-literal-other-bit 0x12
{
    bits 1 1; bits 2 2
    bits 0 5; bits 0 5; bits 14 4
    for v in 0 0 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 1; do bits $v 3; done
    huff 1 1; bits 127 7; huff 1 1; bits 107 7; huff 0 1; huff 0 1
    huff 1 1                        # the code of no symbol: an error
    bits_end
} >> "$file"

# 32768 bytes, then a match of the farthest distance, 32768, and one that
# reaches before the start.
inflate_seed raw-far 0x7e
{
    bits 1 1; bits 1 2
    literals a
    matches=0
    while [ $matches -lt 127 ]; do fixed 285; huff 0 5; matches=$((matches + 1)); done   # 32766 more
    literals b
    fixed 257; huff 29 5; bits 8191 13      # length 3, distance 32768
    fixed 256
    bits_end
} >> "$file"

inflate_seed raw-too-far 0x40
{
    bits 1 1; bits 1 2
    literals ab
    fixed 257; huff 2 5             # length 3, distance 3: before the start
    fixed 256
    bits_end
} >> "$file"

# The same, with room and input to spare, so that the inner loop, which
# needs 8 bytes of input and 259 of room, finds the distance too far.
inflate_seed raw-too-far-fast 0x7e
{
    bits 1 1; bits 1 2
    literals ab
    fixed 257; huff 2 5
    fixed 256
    bits_end
    t 'padding past the end'
} >> "$file"

# Dynamic blocks that are corrupt, each as raw-dynamic but for one field.
# HDIST 31: distances 1 and 2, then 29 zeros.
inflate_seed raw-hdist-31 0x00
{
    bits 1 1; bits 2 2
    bits 1 5; bits 30 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1; huff 0 1
    huff 2 2; huff 2 2
    huff 3 2; bits 18 7             # 29 zeros
    huff 0 2; huff 1 2; huff 2 2
    bits_end
} >> "$file"

# HLIT 287: 29 zeros more.
inflate_seed raw-hlit-287 0x00
{
    bits 1 1; bits 2 2
    bits 30 5; bits 1 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1; huff 0 1
    huff 3 2; bits 18 7             # 29 zeros
    huff 2 2; huff 2 2
    huff 0 2; huff 1 2; huff 2 2
    bits_end
} >> "$file"

# An incomplete literal/length code: a, b and 256 of two bits each.
inflate_seed raw-incomplete 0x00
{
    bits 1 1; bits 2 2
    bits 0 5; bits 1 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1
    huff 2 2; huff 2 2
    huff 0 2; huff 1 2; huff 2 2    # ab and the end of the block
    bits_end
} >> "$file"

# An over-subscribed literal/length code: a, b and 256 of one bit each.
inflate_seed raw-over-subscribed 0x00
{
    bits 1 1; bits 2 2
    bits 0 5; bits 0 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 2 0 1; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 8 7; huff 0 1
    huff 0 1
    huff 0 1; huff 1 1; huff 0 1
    bits_end
} >> "$file"

# A code-length repeat of the length before, first: the code-length code
# gives 16 one bit and 2 and 18 two.
inflate_seed raw-repeat-first 0x00
{
    bits 1 1; bits 2 2
    bits 1 5; bits 1 5; bits 12 4
    for v in 1 0 2 0 0 0 0 0 0 0 0 0 0 0 0 2; do bits $v 3; done
    huff 0 1; bits 0 2
    bits_end
} >> "$file"

# Zeros repeated past the last length: 99 lengths, then 276 zeros of 260.
inflate_seed raw-repeat-past 0x00
{
    bits 1 1; bits 2 2
    bits 1 5; bits 1 5; bits 14 4
    for v in 0 0 2 0 0 0 0 0 0 0 0 0 0 0 0 1 0 2; do bits $v 3; done
    huff 3 2; bits 86 7; huff 0 1; huff 0 1
    huff 3 2; bits 127 7; huff 3 2; bits 127 7
    bits_end
} >> "$file"

inflate_seed raw-corrupt 0x00
{
    stored 0 ok
    bits 1 1; bits 3 2              # block type 3
    bits_end
} >> "$file"

inflate_seed raw-bad-lengths 0x00
{
    bits 1 1; bits 0 2; bits_end
    u16 5; u16 5; t short           # NLEN is not LEN's complement
} >> "$file"

inflate_seed raw-undefined-code 0x00
{
    bits 1 1; bits 1 2
    literals a
    fixed 286                       # a literal/length code DEFLATE does not define
    bits_end
} >> "$file"

# Raw DEFLATE ends with its last block; what follows is the caller's.
inflate_seed raw-then-more 0x8e
{
    fixed_block 1 'the end'
    bits_end
    t 'and what follows'
} >> "$file"

inflate_seed gzip-member 0x01
{
    member fixed 'hello, gzip'
} >> "$file"

inflate_seed gzip-members 0x93
{
    member fixed 'one member, '
    member stored 'and another'
    member fixed ''
} >> "$file"

inflate_seed gzip-zeros 0xa5
{
    member stored 'zeros follow'
    b 0 0 0 0
} >> "$file"

inflate_seed gzip-zeros-then-more 0x07
{
    member fixed 'zeros, then'
    b 0 0 1
} >> "$file"

inflate_seed gzip-garbage 0x29
{
    member fixed 'garbage follows'
    t 'garbage'
} >> "$file"

inflate_seed gzip-reserved-flag 0x01
{
    b 31 139 8 32 0 0 0 0 0 3       # FLG's bit 5, reserved
    stored 1 reserved
    crc=0; crc_add $(byte_values reserved)
    u32 $crc; u32 8
} >> "$file"

inflate_seed gzip-cut 0x8b
{
    member fixed 'a member cut short'
} >> "$file"
head -c -3 "$file" > "$file.cut" && mv "$file.cut" "$file"

# FTEXT, FHCRC, FEXTRA with a subfield, FNAME and FCOMMENT, and the header
# CRC, the low 16 bits of the CRC-32 of the header's bytes.
inflate_seed gzip-fields 0x5d
{
    header='31 139 8 31 0 0 0 0 0 255 6 0 65 66 2 0 120 121'
    header="$header $(byte_values name) 0 $(byte_values note) 0"
    b $header
    crc=0; crc_add $header
    u16 $((crc & 65535))
    stored 1 fields
    crc=0; crc_add $(byte_values fields)
    u32 $crc; u32 6
} >> "$file"

# The second member's match reaches back into the first's output: an
# error, as each member is a stream of its own.
inflate_seed gzip-reach-back 0x31
{
    member fixed abc
    b 31 139 8 0 0 0 0 0 0 3
    bits 1 1; bits 1 2
    fixed 257; huff 2 5             # length 3, distance 3
    fixed 256
    bits_end
    crc=0; crc_add $(byte_values abc)
    u32 $crc; u32 3
} >> "$file"

# The same, in one piece with room to spare: the inner loop finds it.
inflate_seed gzip-reach-back-fast 0x7f
{
    member fixed abc
    b 31 139 8 0 0 0 0 0 0 3
    bits 1 1; bits 1 2
    fixed 257; huff 2 5
    fixed 256
    bits_end
    crc=0; crc_add $(byte_values abc)
    u32 $crc; u32 3
} >> "$file"

# The fixtures of tests/test_inflate.c, each with a shape of its own.
fixtures=$(dirname -- "$0")/../fixtures/deflate
fixture=0
for path in "$fixtures"/*.gz "$fixtures"/*.deflate; do
    name=$(basename -- "$path")
    format=0
    case "$name" in *.gz) format=1 ;; esac
    inflate_seed "fixture-$name" $((format | (fixture % 8) << 1 | (fixture * 3 % 8) << 4 | (fixture % 2) << 7))
    cat "$path" >> "$file"
    fixture=$((fixture + 1))
done
