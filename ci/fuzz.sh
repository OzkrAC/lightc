#!/bin/sh
# ci/fuzz.sh — run the fuzz targets of the hosted lane.
#
# ./configure hosted builds the targets of tests/fuzz/ in build/fuzz/, with
# clang, ASan, UBSan and libFuzzer (see "The hosted lane" in configure).
# Each takes its corpus from tests/fuzz/corpus/WHAT/, WHAT being its name
# after the first underscore: format for diff_format.
#
# Usage, from anywhere:
#
#   sh ci/fuzz.sh targets
#       Print the targets, one a line: the hosted_target lines of configure.
#
#   sh ci/fuzz.sh check [build/fuzz/NAME...]
#       Run each target given, or every one, over the files of its corpus,
#       once each, as ninja hosted-test does, and print a line for each:
#       how many inputs it ran, or the first line of its failure and the
#       log's end. Exit 1 when one crashed, tripped ASan or UBSan, or
#       reported a difference from its oracle.
#
#   sh ci/fuzz.sh fuzz NAME SECONDS OUT [ARG...]
#       Fuzz build/fuzz/NAME for SECONDS with one worker, from its corpus
#       and the seeds of tests/fuzz/seeds.sh, into the directory OUT, which
#       it empties first: OUT/corpus gets the inputs it found, OUT/merged
#       its corpus with them, minimized with -merge=1, OUT/crashes/ any
#       input that failed, and OUT/fuzz.log the log, whose last lines and
#       totals it prints. Each ARG is a libFuzzer option, as -dict=FILE,
#       or a directory of more inputs to start from, as the merged corpus
#       of an earlier run, which the merge takes in too. When an input failed, it prints the failure's
#       first line, and in a GitHub Actions run an error annotation that
#       names the target, and exits 1.
#
#   sh ci/fuzz.sh merge NAME [DIR...]
#       Make the corpus of NAME again: its seeds, its corpus and the inputs
#       of each DIR, such as the merged corpus of a nightly run, minimized
#       with -merge=1 into tests/fuzz/corpus/WHAT/.
#
# A failure's first line is the first line of the log that is a target's
# "FUZZ-FAIL: ", a sanitizer's "ERROR: " or UBSan's "runtime error: ". In
# a GitHub Actions run, check and fuzz also give it as an error annotation
# that names the target. ASAN_OPTIONS and UBSAN_OPTIONS are the
# environment's, or else this script's: stack traces for UBSan, and leak
# checks. The sanitizers print a stack's source lines when they find
# llvm-symbolizer: on PATH, in ASAN_SYMBOLIZER_PATH, or else in the first
# /usr/lib/llvm-*/bin, where Ubuntu's LLVM puts it.
#
# To fuzz locally, build the lane, then fuzz a target, as for ten minutes,
# and fold what it found into the committed corpus:
#   ./configure hosted && ninja
#   sh ci/fuzz.sh fuzz diff_format 600 build/fuzz-run/diff_format
#   sh ci/fuzz.sh merge diff_format build/fuzz-run/diff_format/merged
# The nightly workflow's artifact of a target holds such a merged corpus.
#
# To add a target, as fuzz_inflate of a decompressor checked against zlib:
#   1. Write tests/fuzz/fuzz_inflate.c: LLVMFuzzerTestOneInput, which
#      reads its input with tests/fuzz/fuzz.h, runs lightc, compares it
#      with its oracle and calls fuzz_fail on a difference, and a comment at
#      its top that says what it compares and lists each difference it
#      allows, deliberate or a known defect by its id, each marked in the
#      code with its name. It includes the lightc headers it tests, never
#      <lightc/syscall.h>, whose names clash with glibc's.
#   2. Make its corpus, tests/fuzz/corpus/inflate/: a block of seeds in
#      tests/fuzz/seeds.sh, or a few files of the format, then fuzz it and
#      merge, as above, and commit what the merge leaves.
#   3. Add "hosted_target fuzz_inflate -lz" beside the hosted_target lines
#      of configure, with the link flags of what it compares with, and a
#      hosted_source line for each library source it needs that the lane
#      does not compile yet, as "hosted_source inflate".
#   4. When its oracle is a library the runner lacks, install its package
#      in the Install dependencies step of .github/workflows/fuzz.yml and
#      of the hosted job of .github/workflows/build.yml, as zlib1g-dev.
# ninja hosted-test and the nightly workflow then run it with the others.

set -u
CDPATH= cd -- "$(dirname -- "$0")/.." || exit 1
LC_ALL=C
export LC_ALL
: "${ASAN_OPTIONS:=detect_leaks=1}"
: "${UBSAN_OPTIONS:=print_stacktrace=1:halt_on_error=1}"
export ASAN_OPTIONS UBSAN_OPTIONS
if [ -z "${ASAN_SYMBOLIZER_PATH:-}" ] && ! command -v llvm-symbolizer > /dev/null 2>&1; then
    for symbolizer in /usr/lib/llvm-*/bin/llvm-symbolizer; do
        if [ -x "$symbolizer" ]; then
            ASAN_SYMBOLIZER_PATH=$symbolizer
            export ASAN_SYMBOLIZER_PATH
            break
        fi
    done
fi

targets() {
    sed -n 's/^[[:space:]]*hosted_target \([a-z][a-z0-9_]*\).*/\1/p' configure
}

# The first line of a failure in the log $1, or nothing.
first_line() {
    grep -m 1 -E 'FUZZ-FAIL: |ERROR: |runtime error: ' "$1"
}

# In a GitHub Actions run, an error annotation: title $1, message $2. A
# message escapes %, CR and LF; the titles here have none of the
# characters a title escapes too.
annotate() {
    if [ "${GITHUB_ACTIONS:-}" = true ]; then
        msg=$(printf '%s' "$2" | sed -e 's/%/%25/g' -e 's/\r/%0D/g')
        echo "::error title=$1::$msg"
    fi
}

# A target's name from a name or a path to its binary.
name_of() {
    basename -- "$1"
}

corpus_of() {
    name=$(name_of "$1")
    echo "tests/fuzz/corpus/${name#*_}"
}

check() {
    [ $# -gt 0 ] || set -- $(targets | sed 's|^|build/fuzz/|')
    failed=0
    for bin in "$@"; do
        name=$(name_of "$bin")
        corpus=$(corpus_of "$bin")
        log=build/fuzz/$name.check.log
        echo "--- $bin ---"
        if [ ! -x "$bin" ]; then
            echo "FAIL: $bin is not built: run ./configure hosted and ninja"
            failed=1
            continue
        fi
        files=$(find "$corpus" -type f ! -name '.*' 2>/dev/null | sort)
        count=$(printf '%s\n' "$files" | grep -c .)
        if [ "$count" -eq 0 ]; then
            echo "FAIL: $corpus has no inputs"
            failed=1
            continue
        fi
        # The names are libFuzzer's, hex digests, so they split as words.
        # shellcheck disable=SC2086
        "$bin" -timeout=30 $files > "$log" 2>&1
        status=$?
        if [ "$status" -eq 0 ]; then
            echo "PASS: $count inputs of $corpus"
        else
            line=$(first_line "$log")
            line=${line:-it exited with status $status, and no sanitizer said why}
            echo "FAIL: $line"
            tail -n 40 "$log"
            annotate "fuzz target $name failed over its corpus" "$line"
            failed=1
        fi
    done
    echo
    if [ "$failed" -ne 0 ]; then
        echo "The fuzz targets: a target failed over its corpus."
        return 1
    fi
    echo "The fuzz targets: every input of every corpus passed."
}

fuzz() {
    [ $# -ge 3 ] || { echo "usage: sh ci/fuzz.sh fuzz NAME SECONDS OUT [ARG...]" >&2; return 2; }
    name=$1 seconds=$2 out=$3
    shift 3
    bin=build/fuzz/$name
    corpus=$(corpus_of "$name")
    [ -x "$bin" ] || { echo "$bin is not built: run ./configure hosted and ninja" >&2; return 2; }
    rm -rf "$out"
    mkdir -p "$out/corpus" "$out/crashes" "$out/merged" "$out/seeds"
    sh tests/fuzz/seeds.sh "$out/seeds"
    seeds=$out/seeds/${name#*_}
    mkdir -p "$seeds"
    echo "Fuzzing $name for $seconds s, from $corpus and its seeds, into $out"
    # libFuzzer takes its options from anywhere among its arguments, and
    # writes what it finds to the first directory.
    "$bin" -max_total_time="$seconds" -timeout=30 -print_final_stats=1 \
        -artifact_prefix="$out/crashes/" "$out/corpus" "$corpus" "$seeds" "$@" > "$out/fuzz.log" 2>&1
    status=$?
    tail -n 25 "$out/fuzz.log"
    "$bin" -merge=1 "$out/merged" "$corpus" "$out/corpus" "$@" > "$out/merge.log" 2>&1 ||
        echo "The merge failed: see $out/merge.log"
    echo "$name: $(find "$out/corpus" -type f | grep -c .) new inputs; the merged corpus holds $(find "$out/merged" -type f | grep -c .), against $(find "$corpus" -type f | grep -c .) in $corpus"
    if [ "$status" -ne 0 ]; then
        line=$(first_line "$out/fuzz.log")
        [ -n "$line" ] || line="libFuzzer exited with status $status"
        echo "$name failed: $line"
        echo "Its inputs: $(ls "$out/crashes" | tr '\n' ' ')"
        annotate "fuzz $name found a failure" "$line"
        return 1
    fi
}

merge() {
    [ $# -ge 1 ] || { echo "usage: sh ci/fuzz.sh merge NAME [DIR...]" >&2; return 2; }
    name=$1
    shift
    bin=build/fuzz/$name
    corpus=$(corpus_of "$name")
    [ -x "$bin" ] || { echo "$bin is not built: run ./configure hosted and ninja" >&2; return 2; }
    work=$(mktemp -d "${TMPDIR:-/tmp}/fuzz-merge.XXXXXX") || return 1
    sh tests/fuzz/seeds.sh "$work/seeds"
    mkdir -p "$work/new" "$work/seeds/${name#*_}" "$corpus"
    if ! "$bin" -merge=1 "$work/new" "$work/seeds/${name#*_}" "$corpus" "$@" > "$work/merge.log" 2>&1; then
        tail -n 40 "$work/merge.log"
        echo "The merge failed: an input crashed, or a directory is missing."
        rm -rf "$work"
        return 1
    fi
    find "$corpus" -type f -exec rm -f {} +
    cp "$work/new"/* "$corpus"/
    echo "$corpus: $(find "$corpus" -type f | grep -c .) inputs, $(cat "$corpus"/* | wc -c) bytes"
    rm -rf "$work"
}

command=${1:-}
[ $# -gt 0 ] && shift
case "$command" in
    targets) targets ;;
    check)   check "$@" ;;
    fuzz)    fuzz "$@" ;;
    merge)   merge "$@" ;;
    *)
        echo "usage: sh ci/fuzz.sh targets | check [build/fuzz/NAME...] | fuzz NAME SECONDS OUT [ARG...] | merge NAME [DIR...]" >&2
        exit 2
        ;;
esac
