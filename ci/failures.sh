#!/bin/sh
# ci/failures.sh — a CI job's failures, as error annotations.
#
# A job's log can be read only when signed in, but the annotations of its
# check run can be read by anyone, through the web page and the API. So for
# each program that failed in the given logs of tests/run.sh, such as
# build/test.log, this prints a GitHub Actions error annotation holding what
# its failed tests printed: each failed test from its RUN line to the next
# test, and each FAIL line printed outside a test, as the examples print
# theirs. A program that failed with no failed test, as one killed by a
# signal or out of time, gets its last lines and the reason tests/run.sh's
# summary gives. A program that failed to compile, before any ran, gets the
# lines ninja printed after FAILED:, but for the compiler's warnings. Each
# of these names the log it is from. A FILE.diff, as the qemu job's skip
# comparisons write, is given whole when it is not empty.
#
# CI_LABEL, such as "debug, gcc 14", goes in each title. GitHub keeps at most
# 10 error annotations of a step, so past 9 the tenth names the programs
# left over, and each message is cut at 4000 bytes. It always exits 0, so it
# never fails the job.
#
# Usage: CI_LABEL=LABEL sh ci/failures.sh FILE...

# Keep the files given that exist: an unmatched glob stays as it is.
n=$#
while [ "$n" -gt 0 ]; do
    file=$1
    shift
    [ -f "$file" ] && set -- "$@" "$file"
    n=$((n - 1))
done
[ $# -gt 0 ] || exit 0

awk -v label="${CI_LABEL:-}" '
    function esc(s) {
        gsub(/%/, "%25", s); gsub(/\r/, "%0D", s); gsub(/\n/, "%0A", s)
        return s
    }
    function esc_title(s) {
        s = esc(s); gsub(/:/, "%3A", s); gsub(/,/, "%2C", s)
        return s
    }
    function add(title, text) {
        if (length(text) > 4000) text = substr(text, 1, 4000) "\n[cut at 4000 bytes]"
        n++
        titles[n] = title
        texts[n] = text
    }
    # The block of the test that is running ends: kept when it failed.
    function end_block() {
        if (in_block && block_failed) failed_text = failed_text block
        in_block = 0; block = ""; block_failed = 0
    }
    # The section of a program ends: what it printed of its failures.
    function end_section() {
        if (prog == "") return
        end_block()
        tail = ""
        first = lines > 15 ? lines - 15 : 0
        for (i = first; i < lines; i++) tail = tail last[i % 15] "\n"
        sections++
        sec_name[sections] = prog
        sec_failed[sections] = failed_text
        sec_tail[sections] = tail
        prog = ""; failed_text = ""; lines = 0
    }
    # A file ends: an annotation for each program that failed in it.
    function end_file() {
        if (is_diff) {
            if (diff_text != "") add(file " (" label ")", diff_text)
            diff_text = ""
            return
        }
        end_section()
        for (s = 1; s <= sections; s++) {
            name = sec_name[s]
            base = name; sub(/.*\//, "", base)
            if (!(base in why) && sec_failed[s] == "") continue
            title = name " failed"
            if (label != "") title = title " (" label ")"
            if (base in why) title = title ": " why[base]
            text = sec_failed[s]
            if (text == "") text = "No test printed a failure. Its last lines:\n" sec_tail[s]
            add(title, "In " file ":\n" text)
            delete why[base]
        }
        # A failed program the summary names that printed no section.
        for (base in why) add(base " failed" (label != "" ? " (" label ")" : "") ": " why[base], "It printed no section in " file ".")
        for (base in why) delete why[base]
        if (build_err != "") add("the build failed" (label != "" ? " (" label ")" : ""), "In " file ":\n" build_err)
        sections = 0; in_summary = 0; in_failed = 0; build_err = ""; in_err = 0
    }
    FNR == 1 {
        if (file != "") end_file()
        file = FILENAME
        is_diff = FILENAME ~ /\.diff$/
    }
    is_diff { diff_text = diff_text $0 "\n"; next }
    # tests/run.sh: each program starts with "--- build/NAME ---", and the
    # summary of the run starts with its Suites line.
    /^--- build\/[^ ]+ ---$/ {
        end_section()
        prog = $2; sub(/^build\//, "", prog)
        in_summary = 0; in_failed = 0; in_err = 0
        next
    }
    # Before the programs run, ninja builds them: a step that failed to
    # compile one prints FAILED: and the lines of the compiler. Its
    # warnings are left out, each with the lines up to the next diagnostic
    # that is not a note, so that the errors fit.
    prog == "" && !in_summary {
        if ($0 ~ /^FAILED: /) {
            build_err = build_err $0 "\n"; in_err = 1; err_lines = 0; in_warning = 0
            next
        }
        if (in_err) {
            if ($0 ~ /^\[[0-9]+\/[0-9]+\] / || $0 ~ /^ninja: /) { in_err = 0; next }
            if ($0 ~ /: warning: /) in_warning = 1
            else if ($0 ~ /: (fatal )?error: / || $0 ~ /^In file included from / ||
                     $0 ~ /: In function / || $0 ~ /^[0-9]+ (warning|error)s? /) in_warning = 0
            if (!in_warning && err_lines < 40) { build_err = build_err $0 "\n"; err_lines++ }
        }
        next
    }
    /^Suites: [0-9]+ run/ { end_section(); in_summary = 1; next }
    in_summary {
        if ($0 == "Failed:") { in_failed = 1; next }
        if ($0 ~ /^[A-Z]/ || $0 ~ /^=/) { in_failed = 0; next }
        if (in_failed && $0 ~ /^  [^ ]+: /) {
            line = $0; sub(/^  /, "", line)
            base = line; sub(/: .*/, "", base)
            reason = line; sub(/^[^:]*: /, "", reason)
            why[base] = reason
        }
        next
    }
    prog != "" {
        last[lines % 15] = $0; lines++
        if ($0 ~ /^RUN  /) {
            end_block()
            in_block = 1; block = $0 "\n"
            next
        }
        # test.h ends a program with its totals, after a line of =.
        if ($0 ~ /^=+$/) { end_block(); next }
        # A failed check prints "FILE:LINE: FAIL: ...", and FAIL stands
        # alone, so RELOC_FAILED, which a test may print, is no failure.
        if (in_block) {
            block = block $0 "\n"
            if ($0 ~ /(^|[ \t])FAIL([: ]|$)/) block_failed = 1
        } else if ($0 ~ /(^|[ \t])FAIL([: ]|$)/ && $0 !~ /^RESULT: FAIL$/) {
            failed_text = failed_text $0 "\n"
        }
    }
    END {
        if (file != "") end_file()
        shown = n > 10 ? 9 : n
        for (i = 1; i <= shown; i++) print "::error title=" esc_title(titles[i]) "::" esc(texts[i])
        if (n > 10) {
            rest = ""
            for (i = 10; i <= n; i++) rest = rest titles[i] "\n"
            print "::error title=" esc_title((n - 9) " more failures") "::" esc(rest)
        }
    }' "$@"
exit 0
