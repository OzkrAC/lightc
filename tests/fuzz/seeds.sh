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
