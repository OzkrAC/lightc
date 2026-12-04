#!/bin/sh
# lightc — the nightly sweep of the math functions, the compiler helpers
# and the decimal parsers
#
# .github/workflows/nightly.yml runs build/math-sweep on an x86_64 runner
# and on a native aarch64 one, each through the first form below, then
# compares the hashes the two wrote with the second. The tool checks each
# function of <lightc/math.h> against the host's libm, within its bound, on
# all 2^32 floats for a float function of one argument and on its samples
# for the others, each helper of src/compiler_rt.c against the CPU's
# conversion instructions, bit for bit, and lc_parse_f64 and lc_parse_f32
# against the host's strtod and strtof on random texts, bit for bit:
# tools/math-sweep.c says how. Its hash of a function's results is the
# same on any machine that gives the same results, every NaN counted as
# one, and an oracle's results do not enter it, so the two arches must
# give the same hash for each: lightc's math and its parsers give the same
# bits on both.
#
# Usage:
#   sh ci/math-sweep.sh sweep DIR [OPTION...] [NAME...]
#       Runs the tool with the OPTIONs and NAMEs it takes, and writes into
#       DIR sweep.log, all it printed, which also goes to the output as it
#       comes, and hashes.txt: a line "arch ARCH", a line "inputs ..." with
#       the inputs its options chose, then "NAME INPUTS HASH" for each
#       function, helper and parser, in the tool's order. Fails when the
#       tool does, as it does when a function is beyond its bound or breaks
#       its rule, or a helper's or a parser's bits differ from its
#       oracle's; when the tool did not finish or swept nothing; and, given
#       no NAME, when a function, helper or parser that the tool's -l lists
#       has no line. Build the tool first, for the arch it runs on:
#       ./configure release && ninja math-sweep. Give -t the CPUs to use:
#       the tool starts a thread per online CPU.
#   sh ci/math-sweep.sh compare FILE1 FILE2
#       Compares two hash files that "sweep" wrote, as on x86_64 and on
#       aarch64, and fails, naming each, on a function whose hash or count
#       of inputs differs, or that one file has and the other not, and when
#       the two sweeps took other inputs.
#
# MATH_SWEEP is the command that runs the tool, split at spaces,
# build/math-sweep of this tree by default:
# "qemu-aarch64 -L /usr/aarch64-linux-gnu x/math-sweep" runs one built for
# aarch64 under qemu-user. In GitHub Actions (GITHUB_ACTIONS=true) each
# failure is also an error annotation, which anyone can read where the
# job's log needs a sign-in, and an instruction that the CPU lacks, so
# that the reference stands for it, a warning annotation; "sweep" also
# writes the tool's lines to the job's summary (GITHUB_STEP_SUMMARY).

set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
MATH_SWEEP=${MATH_SWEEP:-$root/build/math-sweep}

fail() {
    echo "math-sweep.sh: $*" >&2
    [ "${GITHUB_ACTIONS:-}" = true ] && echo "::error title=math-sweep::$*"
    exit 1
}

usage() {
    echo "usage: sh ci/math-sweep.sh sweep DIR [OPTION...] [NAME...]" >&2
    echo "       sh ci/math-sweep.sh compare FILE1 FILE2" >&2
    exit 2
}

# An annotation's message: each newline and % escaped, as GitHub reads it.
escape() {
    awk 'BEGIN { ORS = "" } { gsub(/%/, "%25"); gsub(/\r/, "%0D"); if (NR > 1) print "%0A"; print }'
}

sweep() {
    [ $# -ge 1 ] || usage
    dir=$1
    shift
    # The NAMEs among the arguments: what is not an option, nor the value
    # of -t, -n, -e, -s or -h.
    names=0
    value=no
    for arg in "$@"; do
        if [ "$value" = yes ]; then
            value=no
            continue
        fi
        case $arg in
            -l*|-c*) fail "sweep takes the options of a sweep, not $arg" ;;
            -[tnesh]) value=yes ;;
            -*) ;;
            *) names=$((names + 1)) ;;
        esac
    done

    mkdir -p "$dir"
    log=$dir/sweep.log
    hashes=$dir/hashes.txt
    rm -f "$hashes"
    # The tool's output goes to the log and on, and its status to a file,
    # as sh has no pipefail.
    { status=0; $MATH_SWEEP "$@" 2>&1 || status=$?; echo "$status" > "$dir/status"; } | tee "$log"
    status=$(cat "$dir/status")
    rm -f "$dir/status"

    arch=$(sed -n 's/^math-sweep: [0-9]* compiler helpers on \([^,]*\),.*/\1/p' "$log" | head -n 1)
    [ -n "$arch" ] || arch=$(uname -m)
    awk -v arch="$arch" '
        NR == 1 && /^math-sweep: [0-9]+ functions, / {
            inputs = $0
            sub(/^math-sweep: [0-9]+ functions, [0-9]+ threads, /, "", inputs)
            sub(/, against glibc .*$/, "", inputs)
            print "arch " arch
            print "inputs " inputs
            next
        }
        /^[^ ]+ +[0-9]+ inputs  [0-9]+ mismatches/ {
            hash = ""
            for (i = 3; i < NF; i++) if ($i == "hash") hash = $(i + 1)
            if (hash != "") print $1, $2, hash
        }' "$log" > "$hashes"

    finished=yes
    grep -Eq '^(PASS|FAIL): [0-9]+ functions' "$log" || finished=no
    swept=$(awk 'NF == 3 && $1 != "arch" && $1 != "inputs"' "$hashes" | wc -l | tr -d ' ')
    missing=""
    if [ "$names" -eq 0 ]; then
        missing=$($MATH_SWEEP -l | awk 'FNR == NR { if (NF == 3) seen[$1] = 1; next } !($1 in seen) { print $1 }' "$hashes" -)
    fi

    if [ "${GITHUB_ACTIONS:-}" = true ]; then
        # Each function or helper with a mismatch, with the lines the tool
        # printed of its first mismatches, which come before its own line;
        # and each instruction that the CPU lacks.
        awk -v arch="$arch" '
            function esc(s) { gsub(/%/, "%25", s); gsub(/\n/, "%0A", s); return s }
            /^math-sweep: no .* on this CPU/ {
                print "::warning title=math-sweep oracle (" arch ")::" esc($0)
                next
            }
            /^  / { detail = detail $0 "\n"; next }
            /^[^ ]+ +[0-9]+ inputs  [0-9]+ mismatches/ {
                bad = 0
                for (i = 3; i <= NF; i++) {
                    if ($i ~ /^mismatches/ && $(i - 1) + 0 > 0) bad = 1
                    if ($i ~ /^lc_/ && $(i + 1) + 0 > 0) bad = 1
                    if ($i == "differs" && $(i + 1) + 0 > 0) bad = 1
                    if ($i == "not" && $(i + 1) == "the" && $(i + 2) == "bits" && $(i - 1) + 0 > 0) bad = 1
                }
                if (bad && errors < 10) {
                    errors++
                    print "::error title=math-sweep " $1 " (" arch ")::" esc(detail $0)
                }
                detail = ""
            }' "$log"
        if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
            {
                echo "### math-sweep on $arch"
                echo
                echo '```'
                grep -v '^  ' "$log" || true
                echo '```'
            } >> "$GITHUB_STEP_SUMMARY"
        fi
    fi

    [ "$finished" = yes ] || fail "build/math-sweep did not finish (exit status $status): $log has what it printed"
    [ "$swept" -gt 0 ] || fail "build/math-sweep swept nothing: $log has what it printed"
    if [ -n "$missing" ]; then
        # Unquoted, so that echo joins the names with spaces.
        fail "no line for $(echo $missing): $log has what the tool printed"
    fi
    if [ "$status" -ne 0 ]; then
        echo "math-sweep.sh: a function or helper failed on $arch: its line above has the mismatches, and the lines before it the first of them" >&2
        exit 1
    fi
    echo "math-sweep.sh: $swept functions and helpers passed on $arch; their hashes are in $hashes"
}

compare() {
    [ $# -eq 2 ] || usage
    for file in "$1" "$2"; do
        [ -f "$file" ] || fail "no $file: did its sweep finish? Its job's log says."
    done
    # A line for each difference, then one that sums them up; awk's status
    # is 1 when there was any.
    if out=$(awk '
        FNR == 1 { file++ }
        $1 == "arch" { arch[file] = $2; next }
        $1 == "inputs" { line = $0; sub(/^inputs /, "", line); inputs[file] = line; next }
        NF == 3 {
            if (file == 1) { a[$1] = $2 " inputs, hash " $3; order[++n] = $1 }
            else { b[$1] = $2 " inputs, hash " $3; if (!($1 in a)) order[++n] = $1 }
        }
        END {
            one = arch[1] != "" ? arch[1] : "the first"
            two = arch[2] != "" ? arch[2] : "the second"
            if (one == two) { one = one " (first)"; two = two " (second)" }
            if (inputs[1] != inputs[2]) {
                print "the two sweeps took other inputs: " one ": " inputs[1] "; " two ": " inputs[2]
                bad++
            }
            for (i = 1; i <= n; i++) {
                k = order[i]
                if (!(k in a)) { print k ": only " two " swept it"; bad++ }
                else if (!(k in b)) { print k ": only " one " swept it"; bad++ }
                else if (a[k] != b[k]) { print k ": " one " " a[k] "; " two " " b[k]; bad++ }
                else same++
            }
            if (bad) {
                print "math-sweep.sh: " bad (bad == 1 ? " difference" : " differences") " between " one " and " two ", and " same + 0 " hashes the same"
                exit 1
            }
            print "math-sweep.sh: every one of the " same + 0 " hashes is the same on " one " and " two
        }' "$1" "$2"); then
        printf '%s\n' "$out"
        return 0
    fi
    printf '%s\n' "$out" >&2
    if [ "${GITHUB_ACTIONS:-}" = true ]; then
        printf '%s\n' "$out" | sed '$d' | head -n 10 | while IFS= read -r line; do
            echo "::error title=math-sweep hash::$(printf '%s\n' "$line" | escape)"
        done
    fi
    exit 1
}

[ $# -ge 1 ] || usage
command=$1
shift
case $command in
    sweep) sweep "$@" ;;
    compare) compare "$@" ;;
    *) usage ;;
esac
