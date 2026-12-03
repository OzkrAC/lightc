#!/bin/sh
# lightc — SHA-256 and CRC-32 against sha256sum and gzip
#
# Checks the digests of <lightc/digest.h> against the host's own tools, on
# every length of bytes from 0 to 130, which crosses two blocks of SHA-256
# and every place its padding can fall, and on four lengths around 1 MiB:
# 1 MiB less a byte, 1 MiB, 1 MiB and a byte, and 1 MiB and 56 bytes,
# whose padding takes a block of its own. The bytes are the first ones of
# the fixed pattern that build/digest-check -p writes.
#
#   - build/digest-check (tools/digest-check.c) hashes each length in one
#     piece and in pieces of odd lengths, five ways, and fails unless every
#     way gives the SHA-256 and the CRC-32 of the one piece, and the CRC-32
#     is also that of a byte-at-a-time loop of its own. It prints each.
#   - Each SHA-256 must be the one sha256sum prints for the same bytes.
#   - Each CRC-32 must be the one in the trailer of gzip's output for the
#     same bytes: its last eight bytes are the CRC-32 and the length modulo
#     2^32, each least significant byte first. The length must match too.
#   - nm of build/digest/only-crc32 (tools/digest-only.c), which calls only
#     lc_crc32_add, must list no symbol of SHA-256, and nm of
#     build/digest/only-sha256, which calls only lc_sha256 and
#     lc_sha256_hex, none of CRC-32, so a program that calls one links none
#     of the other's code or tables. Each must list the functions it
#     calls, and print its digest of "abc". Only those: the library links
#     with --gc-sections, so lc_sha256_start and the others that lc_sha256
#     inlines are gone from a release build that calls only lc_sha256.
#
# Usage, from any directory: sh ci/digest-check.sh [BUILDDIR]
# BUILDDIR is the build directory of the tree, build by default. Build the
# programs first, for the arch they are to run on:
#   ./configure release && ninja digest-check
# The data, the tools' outputs and a log of each difference go to
# BUILDDIR/digest/data/.
#
# DIGEST_RUN, when set, is a command put before each program, split at
# spaces: DIGEST_RUN=qemu-aarch64 runs the programs of an aarch64 build
# under qemu-user. NM is the nm that reads them, nm by default; any nm of
# binutils reads either arch's, or set NM=aarch64-linux-gnu-nm. In GitHub
# Actions (GITHUB_ACTIONS=true) each failure is also an error annotation.

set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${1:-$root/build}
case $build in
    /*) ;;
    *) build=$(pwd)/$build ;;
esac
run=${DIGEST_RUN:-}
nm=${NM:-nm}

fail() {
    echo "digest-check.sh: $*" >&2
    [ "${GITHUB_ACTIONS:-}" = true ] && echo "::error title=digest-check::$*"
    exit 1
}

for tool in sha256sum gzip od tail head awk "$nm"; do
    command -v "$tool" >/dev/null 2>&1 || fail "no $tool on PATH"
done
for program in digest-check digest/only-crc32 digest/only-sha256; do
    [ -x "$build/$program" ] || fail "no $build/$program: run ninja digest-check first"
done

dir=$build/digest/data
rm -rf "$dir"
mkdir -p "$dir"

# --- The bytes ---

longest=1048632
lengths=$(awk 'BEGIN { for (n = 0; n <= 130; n++) print n; print 1048575; print 1048576; print 1048577; print 1048632 }')
$run "$build/digest-check" -p "$longest" > "$dir/pattern" || fail "digest-check -p $longest failed"
size=$(wc -c < "$dir/pattern" | tr -d ' ')
[ "$size" -eq "$longest" ] || fail "digest-check -p $longest wrote $size bytes"
files=""
for n in $lengths; do
    head -c "$n" "$dir/pattern" > "$dir/$n.bin"
    files="$files $dir/$n.bin"
done

# --- lightc's digests, each in one piece and in pieces of odd lengths ---

# Unquoted, so that the names split at the spaces: no path has a space.
# shellcheck disable=SC2086
if ! $run "$build/digest-check" $files > "$dir/lightc.txt" 2> "$dir/lightc.err"; then
    cat "$dir/lightc.err" >&2
    fail "build/digest-check found pieces that disagree with the one piece: $dir/lightc.err has each"
fi

# --- The host's: sha256sum's, and the CRC-32 and length of gzip's trailer ---

# shellcheck disable=SC2086
sha256sum $files > "$dir/sha256sum.txt"
: > "$dir/gzip.txt"
for n in $lengths; do
    # od prints the eight bytes in hex, separated by spaces.
    trailer=$(gzip -c -n < "$dir/$n.bin" | tail -c 8 | od -An -tx1 -v | tr -s ' \n' '  ')
    echo "$trailer $dir/$n.bin" >> "$dir/gzip.txt"
done

# --- The comparison ---

# lightc.txt: "SHA256 CRC32 LENGTH PATH"; sha256sum.txt: "SHA256  PATH";
# gzip.txt: "B0 B1 B2 B3 S0 S1 S2 S3 PATH", the CRC-32 and the length
# modulo 2^32, least significant byte first. Every path must be in each.
if ! awk -v files="$files" '
    function hex8(v,    s, i, d) {
        s = ""
        for (i = 0; i < 8; i++) {
            d = v % 16
            s = substr("0123456789abcdef", d + 1, 1) s
            v = (v - d) / 16
        }
        return s
    }
    FILENAME ~ /lightc\.txt$/ { sha[$4] = $1; crc[$4] = $2; len[$4] = $3; next }
    FILENAME ~ /sha256sum\.txt$/ { path = $2; sub(/^\*/, "", path); host_sha[path] = $1; next }
    FILENAME ~ /gzip\.txt$/ {
        host_crc[$9] = $4 $3 $2 $1
        host_len[$9] = $8 $7 $6 $5
        next
    }
    END {
        n = split(files, list, " ")
        checked = 0
        for (i = 1; i <= n; i++) {
            p = list[i]
            if (!(p in sha)) { print p ": build/digest-check printed no line"; bad++; continue }
            if (!(p in host_sha)) { print p ": sha256sum printed no line"; bad++; continue }
            if (!(p in host_crc)) { print p ": no gzip trailer"; bad++; continue }
            if (sha[p] != host_sha[p]) {
                print p ": SHA-256 " sha[p] ", sha256sum " host_sha[p]
                bad++
            }
            if (crc[p] != host_crc[p]) {
                print p ": CRC-32 " crc[p] ", gzip " host_crc[p]
                bad++
            }
            if (hex8(len[p] % 4294967296) != host_len[p]) {
                print p ": " len[p] " bytes, gzip " host_len[p] " in hex modulo 2^32"
                bad++
            }
            checked++
        }
        if (bad) exit 1
        if (checked != n || n == 0) { print "checked " checked " of " n " lengths"; exit 1 }
    }' "$dir/lightc.txt" "$dir/sha256sum.txt" "$dir/gzip.txt" > "$dir/differences.txt"; then
    cat "$dir/differences.txt" >&2
    fail "$(grep -c . "$dir/differences.txt") differences from sha256sum and gzip: $dir/differences.txt has each"
fi
count=$(echo "$lengths" | grep -c .)

# --- Separate objects: one digest links none of the other ---

symbols() {
    "$nm" "$1" > "$dir/$2.nm" 2> "$dir/$2.nm.err" || fail "$nm cannot read $1: $(cat "$dir/$2.nm.err")"
}
symbols "$build/digest/only-crc32" only-crc32
symbols "$build/digest/only-sha256" only-sha256
for symbol in lc_crc32_add crc32_table; do
    grep -q " $symbol\$" "$dir/only-crc32.nm" || fail "nm lists no $symbol in build/digest/only-crc32: is it stripped?"
done
for symbol in lc_sha256 lc_sha256_hex; do
    grep -q " $symbol\$" "$dir/only-sha256.nm" || fail "nm lists no $symbol in build/digest/only-sha256: is it stripped?"
done
if grep -i sha256 "$dir/only-crc32.nm" >&2; then
    fail "build/digest/only-crc32 calls only lc_crc32_add, and links the SHA-256 symbols above"
fi
if grep -i crc32 "$dir/only-sha256.nm" >&2; then
    fail "build/digest/only-sha256 calls only lc_sha256 and lc_sha256_hex, and links the CRC-32 symbols above"
fi
abc_crc=$($run "$build/digest/only-crc32") || fail "build/digest/only-crc32 failed"
abc_sha=$($run "$build/digest/only-sha256") || fail "build/digest/only-sha256 failed"
[ "$abc_crc" = 352441c2 ] || fail "build/digest/only-crc32 gives $abc_crc for \"abc\", not 352441c2"
[ "$abc_sha" = ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad ] ||
    fail "build/digest/only-sha256 gives $abc_sha for \"abc\""

echo "digest-check.sh: $count lengths, 0 to 130 bytes and 4 around 1 MiB, each in one piece and in pieces of odd lengths: every SHA-256 is sha256sum's and every CRC-32 and length gzip's"
echo "digest-check.sh: a program that calls only lc_crc32_add links no SHA-256 symbol, and one that calls only lc_sha256 and lc_sha256_hex no CRC-32 symbol"
