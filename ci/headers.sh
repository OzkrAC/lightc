#!/bin/sh
# lightc — public header check
#
# Compiles each public header alone, as the one #include of a translation
# unit of its own, so a header that uses something it does not include
# fails. Each header is compiled with -ffreestanding -Wall -Wextra -Werror:
#
#   - as C23 (-std=c2x on compilers older than GCC 14) with -Wpedantic;
#   - as C17 without -Wpedantic, with a compiler that takes C23's
#     [[attribute]] syntax in C17 as an extension, as GCC 14 and clang do.
#
# The headers use that syntax, so a C17 program needs such a compiler:
# GCC 13 rejects [[...]] before C23. A compiler that rejects it gets only
# the C23 compile, and the script says so.
#
# The headers are every *.h under include/, found when this runs, so a new
# header is checked too, also in a new directory. The syscall_nr.h files
# under include/lightc/arch/ are left out: each only defines the SYS_*
# numbers of one arch, so alone it would be an empty translation unit,
# which -Wpedantic rejects. <lightc/syscall.h> includes the one for the
# compiler's arch, so give a compiler for each arch to check both.
#
# An #include alone expands no macro, so the macros of <lightc/format.h>
# get a translation unit of their own, compiled the same ways:
# LC_FORMAT, LC_FORMAT_ADD and LC_PRINT_LINE with an argument of each type
# their table names, and with 32 arguments, the most they take, must
# compile; a struct argument and 33 arguments must not, and the
# compiler's message must say why ("incompatible type" with the struct's
# name, and "at most 32 arguments").
#
# Usage, from any directory: sh ci/headers.sh [CC...]
# CC defaults to gcc. It exits 1 if any compile failed, after trying every
# header with every compiler.

set -eu

# CDPATH= keeps cd from looking up "ci/.." in the caller's CDPATH.
CDPATH= cd -- "$(dirname -- "$0")/.."

[ $# -gt 0 ] || set -- gcc

headers=$(find include -name '*.h' ! -path 'include/lightc/arch/*/syscall_nr.h' | LC_ALL=C sort)
count=$(printf '%s\n' "$headers" | grep -c . || true)
if [ "$count" -eq 0 ]; then
    echo "FAIL: no headers under include/"
    exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# The macros of <lightc/format.h>, used with each type of their table.
cat > "$work/format_macros.c" <<'EOF_FORMAT'
#include <lightc/format.h>

enum format_colour { FORMAT_RED = -1, FORMAT_GREEN };

lc_result format_each_type(char *buf, size_t size, int fd, const char *text,
                           char *name, bool b, char c, signed char sc,
                           short s, int i, long l, long long ll,
                           unsigned char uc, unsigned short us,
                           unsigned int ui, unsigned long ul,
                           unsigned long long ull, float f, double d,
                           const void *p, int *ip, volatile int *vp,
                           enum format_colour colour, int64_t i64,
                           size_t z, uint8_t u8);
lc_result format_each_type(char *buf, size_t size, int fd, const char *text,
                           char *name, bool b, char c, signed char sc,
                           short s, int i, long l, long long ll,
                           unsigned char uc, unsigned short us,
                           unsigned int ui, unsigned long ul,
                           unsigned long long ull, float f, double d,
                           const void *p, int *ip, volatile int *vp,
                           enum format_colour colour, int64_t i64,
                           size_t z, uint8_t u8) {
    char array[8] = "array";
    const char const_array[] = "const";
    lc_format fmt = lc_format_start(buf, size);
    LC_FORMAT_ADD(&fmt, "text ", text, name, array, const_array);
    (void)lc_format_finish(&fmt);
    (void)LC_PRINT_LINE(fd, "pid ", i, " exited with ", l, ": ", b);
    (void)LC_FORMAT(buf, size, c, sc, s, i, l, ll, uc, us, ui, ul, ull,
                    f, d, p, ip, vp, colour, FORMAT_GREEN, i64, z, u8,
                    true, (char)'x', 'x', 1.5, NULL);
    return LC_FORMAT(buf, size, "a", 1, "b", 2, "c", 3, "d", 4,
                     "e", 5, "f", 6, "g", 7, "h", 8, "i", 9, "j", 10,
                     "k", 11, "l", 12, "m", 13, "n", 14, "o", 15, "p", 16);
}

#if defined(FORMAT_STRUCT)
struct point { int x, y; };
lc_result format_a_struct(char *buf, size_t size, struct point at);
lc_result format_a_struct(char *buf, size_t size, struct point at) {
    return LC_FORMAT(buf, size, "at ", at);
}
#elif defined(FORMAT_33)
lc_result format_33(char *buf, size_t size);
lc_result format_33(char *buf, size_t size) {
    return LC_FORMAT(buf, size, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
                     14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
                     27, 28, 29, 30, 31, 32, 33);
}
#endif
EOF_FORMAT

status=0
for cc in "$@"; do
    # The same test as configure's.
    if $cc -std=c23 -x c -E /dev/null >/dev/null 2>&1; then
        c23=-std=c23
    else
        c23=-std=c2x
    fi
    # Does $cc take [[attribute]] syntax in C17?
    printf '[[gnu::const]] int probe(void);\n' > "$work/probe.c"
    if $cc -std=c17 -ffreestanding -Wall -Wextra -Werror \
            -c "$work/probe.c" -o "$work/probe.o" >/dev/null 2>&1; then
        c17=-std=c17 compiles=2
    else
        c17= compiles=1
        echo "$cc: rejects [[attributes]] in C17, so it compiles the headers as C23 only"
    fi
    failed=0
    for header in $headers; do
        printf '#include <%s>\n' "${header#include/}" > "$work/tu.c"
        for std in "$c23 -Wpedantic" "$c17"; do
            if [ -z "$std" ]; then
                continue
            fi
            # $cc and $std are split into words, as configure splits CC.
            if ! $cc $std -ffreestanding -Wall -Wextra -Werror -Iinclude \
                    -c "$work/tu.c" -o "$work/tu.o" > "$work/out" 2>&1; then
                echo "FAIL: $cc $std: $header"
                cat "$work/out"
                failed=$((failed + 1))
            fi
        done
    done
    if [ "$failed" -eq 0 ]; then
        echo "$cc: all $count headers compile alone as $c23 -Wpedantic${c17:+ and as $c17}"
    else
        echo "$cc: $failed of $((count * compiles)) compiles of $count headers failed"
        status=1
    fi

    # The macros of <lightc/format.h>: each type compiles, and a struct and
    # 33 arguments fail with their message.
    macros_failed=0
    for std in "$c23 -Wpedantic" "$c17"; do
        if [ -z "$std" ]; then
            continue
        fi
        if ! $cc $std -ffreestanding -Wall -Wextra -Werror -Iinclude \
                -c "$work/format_macros.c" -o "$work/tu.o" > "$work/out" 2>&1; then
            echo "FAIL: $cc $std: the macros of <lightc/format.h> do not compile"
            cat "$work/out"
            macros_failed=$((macros_failed + 1))
        fi
        for bad in "FORMAT_STRUCT:incompatible type:struct point" \
                   "FORMAT_33:at most 32 arguments:"; do
            define=${bad%%:*}
            rest=${bad#*:}
            want=${rest%%:*}
            also=${rest#*:}
            if $cc $std -ffreestanding -Wall -Wextra -Werror -Iinclude -D"$define" \
                    -c "$work/format_macros.c" -o "$work/tu.o" > "$work/out" 2>&1; then
                echo "FAIL: $cc $std: <lightc/format.h> compiles with $define"
                macros_failed=$((macros_failed + 1))
            elif ! grep -q "$want" "$work/out" || ! grep -q "$also" "$work/out"; then
                echo "FAIL: $cc $std: with $define, no \"$want\"${also:+ and \"$also\"} in:"
                cat "$work/out"
                macros_failed=$((macros_failed + 1))
            fi
        done
    done
    if [ "$macros_failed" -eq 0 ]; then
        echo "$cc: the macros of <lightc/format.h> compile with each type of their table, and not with a struct or 33 arguments"
    else
        status=1
    fi
done
exit "$status"
