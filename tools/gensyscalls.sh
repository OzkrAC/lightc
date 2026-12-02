#!/bin/sh
# lightc — syscall and errno table generator
#
# Reads syscalls.def and writes what is generated from it:
#
#   include/lightc/arch/x86_64/syscall_nr.h   the whole file
#   include/lightc/arch/aarch64/syscall_nr.h  the whole file
#   include/lightc/syscall_table.h            the whole file
#   include/lightc/result.h                   the errno-enum and errno-names
#                                             regions
#   tests/abi_check.c                         the abi-syscalls,
#                                             abi-syscall-table and
#                                             abi-errnos regions
#
# A region is the lines between a line that starts with the comment
# "/* BEGIN GENERATED <region>" and the next one that starts with
# "/* END GENERATED <region>". This replaces those lines and keeps the rest of
# the file, which is written by hand. Each region must be there exactly once.
#
# A file whose content does not change is not rewritten, so ninja does not
# rebuild for it. When syscalls.def or a region marker is wrong, this names
# the line, writes no file and exits 1. It needs only a POSIX sh and awk.
#
# Usage, from any directory: sh tools/gensyscalls.sh
# Run it after editing syscalls.def and commit its output with the edit. CI
# runs the same command and fails when it changes any file.

set -eu

# CDPATH= keeps cd from looking up "tools/.." in the caller's CDPATH.
CDPATH= cd -- "$(dirname -- "$0")/.."

# Byte semantics for awk's length() and regular expressions in every locale.
LC_ALL=C
export LC_ALL

DEF=syscalls.def

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# The awk program reads syscalls.def first. With what=x86_64 or
# what=aarch64 it then prints that arch's syscall_nr.h, and with what=table
# syscall_table.h. With what=splice it copies a second file and fills in its
# regions, which must be exactly those named in "regions".
#
# A syscall line is in syscalls[] and in all[], and a number line only in
# all[], each in the order of syscalls.def: syscall_nr.h, and the lists of
# SYS_ names in abi_check.c, take syscalls[]; syscall_table.h and its lists
# in abi_check.c take all[].
GEN='
function fail(msg) {
    print msg | "cat 1>&2"
    failed = 1
    exit 1
}

function is_number(s) {
    return s ~ /^(0|[1-9][0-9]*)$/
}

function lc_name(e) {
    return "LC_ERR_" substr(e, 2)
}

# --- syscalls.def ---

FNR == NR {
    where = FILENAME ":" FNR
    sub(/#.*/, "")
    if (NF == 0) next
    if ($1 == "syscall" || $1 == "number") {
        if ($1 == "syscall" && NF != 5) fail(where ": expected syscall NAME X86_64 AARCH64 ARGS")
        if ($1 == "number" && NF != 4) fail(where ": expected number NAME X86_64 AARCH64")
        name = $2
        # One name starts with _: _sysctl, 156 on x86_64.
        if (name !~ /^_?[a-z][a-z0-9_]*$/) fail(where ": " name " is not a syscall name")
        if (name in kind) fail(where ": syscall " name " is listed twice")
        for (i = 1; i <= 2; i++) {
            arch = arches[i]
            nr = $(i + 2)
            if (nr != "-") {
                if (!is_number(nr)) fail(where ": the " arch " number of " name " is " nr ", not a number or -")
                if ((arch, nr) in owner) fail(where ": " name " has the " arch " number " nr " of " owner[arch, nr])
                owner[arch, nr] = name
            }
            number[arch, name] = nr
        }
        if ($3 == "-" && $4 == "-") fail(where ": " name " has a number on neither arch")
        kind[name] = $1
        all[++nall] = name
        if ($1 == "syscall") {
            if ($5 !~ /^[0-6]$/) fail(where ": " name " takes " $5 " arguments, not 0 to 6")
            args[name] = $5
            syscalls[++nsyscalls] = name
        }
    } else if ($1 == "errno") {
        if (NF < 3) fail(where ": expected errno NAME VALUE DESCRIPTION or errno NAME OTHER")
        name = $2
        if (name !~ /^E[A-Z0-9]+$/) fail(where ": " name " is not an errno name")
        if (name in value) fail(where ": errno " name " is listed twice")
        v = $3
        if (is_number(v)) {
            if (v + 0 < 1 || v + 0 > 4095) fail(where ": " name " is " v ", not 1 to 4095")
            if (v in canonical) fail(where ": " name " has the value of " canonical[v] ": write errno " name " " canonical[v])
            if (NF < 4) fail(where ": errno " name " has no description")
            desc = $4
            for (i = 5; i <= NF; i++) desc = desc " " $i
            if (index(desc, "/*") || index(desc, "*/")) fail(where ": the description of " name " contains /* or */")
            canonical[v] = name
            other[name] = ""
        } else if (v ~ /^E[A-Z0-9]+$/) {
            if (!(v in value) || other[v] != "") fail(where ": " name " names " v ", which is not an errno with a value above it")
            if (NF != 3) fail(where ": errno " name " " v " takes no description")
            desc = "same as " v
            other[name] = v
            v = value[v]
        } else {
            fail(where ": the value of " name " is " v ", not a number or an errno name")
        }
        value[name] = v
        text[name] = desc
        errnos[++nerrnos] = name
        if (length(lc_name(name)) > width) width = length(lc_name(name))
    } else {
        fail(where ": a line starts with syscall, number or errno, not " $1)
    }
    next
}

# --- Generated text ---

# "a", "a or b", "a, b or c" for the n strings in words[1..n].
function or_list(n, words,    i, s) {
    s = words[1]
    for (i = 2; i <= n; i++) s = s (i == n ? " or " : ", ") words[i]
    return s
}

function emit_syscall_nr(arch,    guard, i, s, nr, w, max, at, missing, nmissing, fmt, n) {
    guard = "LIGHTC_SYSCALL_NR_" toupper(arch) "_H"
    w = 0
    max = -1
    nmissing = 0
    for (i = 1; i <= nsyscalls; i++) {
        s = syscalls[i]
        nr = number[arch, s]
        if (nr == "-") {
            missing[++nmissing] = "SYS_" s
            continue
        }
        at[nr] = s
        if (nr + 0 > max) max = nr + 0
        if (length(s) > w) w = length(s)
    }
    print "#ifndef " guard
    print "#define " guard
    print ""
    print "/*"
    print " * " arch " syscall numbers, from " source[arch] ","
    print " * in number order, each with the number of arguments it takes."
    if (nmissing > 0) print " * " arch " has no syscall for " or_list(nmissing, missing) "."
    print " *"
    print " * Generated from syscalls.def by tools/gensyscalls.sh: edit syscalls.def,"
    print " * not this file, then run sh tools/gensyscalls.sh."
    print " */"
    print ""
    fmt = "#define SYS_%-" w "s %-4s /* %s */\n"
    for (n = 0; n <= max; n++)
        if (n in at)
            printf fmt, at[n], n, args[at[n]] (args[at[n]] == 1 ? " arg" : " args")
    print ""
    print "#endif /* " guard " */"
}

# The number of syscall s on arch, as syscall_table.h gives it.
function table_number(arch, s) {
    return number[arch, s] == "-" ? "(-1)" : number[arch, s]
}

# The numbers of every syscall, of both kinds of line, by name: its x86_64
# number, then its aarch64 number. The shell writes the text around them.
function emit_syscall_table(    i, j, s, n, sorted, w, fmt) {
    # An insertion sort, as POSIX awk has none. LC_ALL=C makes the order
    # that of the bytes.
    n = 0
    w = 0
    for (i = 1; i <= nall; i++) {
        s = all[i]
        for (j = n; j >= 1 && sorted[j] > s; j--) sorted[j + 1] = sorted[j]
        sorted[j + 1] = s
        n++
        if (length(s) > w) w = length(s)
    }
    fmt = "#define %-" (length("LC_SYS_AARCH64_") + w) "s %s\n"
    for (i = 1; i <= n; i++) {
        s = sorted[i]
        printf fmt, "LC_SYS_X86_64_" s, table_number("x86_64", s)
        printf fmt, "LC_SYS_AARCH64_" s, table_number("aarch64", s)
    }
}

function emit_errno_enum(    i, e, fmt) {
    fmt = "    %-" width "s = %-4s /* %s: %s */\n"
    for (i = 1; i <= nerrnos; i++) {
        e = errnos[i]
        printf fmt, lc_name(e), value[e] ",", e, text[e]
    }
}

function emit_errno_names(    i, e, fmt) {
    fmt = "    case %-" (width + 1) "s return \"%s\";\n"
    for (i = 1; i <= nerrnos; i++) {
        e = errnos[i]
        if (other[e] == "") printf fmt, lc_name(e) ":", e
    }
}

# Prints "#define MACRO(X)" and X(item) for items[1..n], continued over
# lines of at most 75 columns with the backslashes in column 77.
function emit_list(macro, n, items,    i, line) {
    line = "#define " macro "(X)"
    for (i = 1; i <= n; i++) {
        if (i == 1 || length(line " X(" items[i] ")") > 75) {
            printf "%-76s\\\n", line
            line = "   "
        }
        line = line " X(" items[i] ")"
    }
    print line
}

function emit_abi_syscalls(    i, s, both, nboth, only, nonly, j, arch, lacking) {
    nboth = 0
    for (i = 1; i <= nsyscalls; i++) {
        s = syscalls[i]
        if (number["x86_64", s] != "-" && number["aarch64", s] != "-") both[++nboth] = s
    }
    emit_list("SYSCALLS", nboth, both)
    for (j = 1; j <= 2; j++) {
        arch = arches[j]
        lacking = arches[3 - j]
        nonly = 0
        for (i = 1; i <= nsyscalls; i++) {
            s = syscalls[i]
            if (number[lacking, s] == "-") only[++nonly] = s
        }
        emit_list("SYSCALLS_" toupper(arch) "_ONLY", nonly, only)
    }
}

# TABLE_<ARCH> lists the syscalls, of both kinds of line, that the arch
# numbers, and TABLE_<ARCH>_NONE those it does not, which an #error checks
# the arch has no __NR_ for.
function emit_abi_table(    i, j, s, arch, n, names) {
    for (j = 1; j <= 2; j++) {
        arch = arches[j]
        n = 0
        for (i = 1; i <= nall; i++)
            if (number[arch, all[i]] != "-") names[++n] = all[i]
        emit_list("TABLE_" toupper(arch), n, names)
    }
    for (j = 1; j <= 2; j++) {
        arch = arches[j]
        n = 0
        for (i = 1; i <= nall; i++)
            if (number[arch, all[i]] == "-") names[++n] = all[i]
        emit_list("TABLE_" toupper(arch) "_NONE", n, names)
    }
    for (j = 1; j <= 2; j++) {
        arch = arches[j]
        for (i = 1; i <= nall; i++) {
            s = all[i]
            if (number[arch, s] != "-") continue
            print "#if defined(__" arch "__) && defined(__NR_" s ")"
            print "#error \"syscalls.def gives " s " no " arch " number, but " arch " has __NR_" s "\""
            print "#endif"
        }
    }
}

function emit_abi_errnos(    i, names) {
    for (i = 1; i <= nerrnos; i++) names[i] = substr(errnos[i], 2)
    emit_list("ERRNOS", nerrnos, names)
}

function emit(region) {
    if (region == "errno-enum") emit_errno_enum()
    else if (region == "errno-names") emit_errno_names()
    else if (region == "abi-syscalls") emit_abi_syscalls()
    else if (region == "abi-syscall-table") emit_abi_table()
    else if (region == "abi-errnos") emit_abi_errnos()
}

# --- The file with regions ---

# The region a "/* KIND GENERATED region" line names, "?" when it names none,
# or "" for any other line.
function marker(kind,    s) {
    s = $0
    if (!sub("^[ \t]*/[*] " kind " GENERATED ", "", s)) return ""
    if (!match(s, /^[a-z][a-z-]*/)) return "?"
    return substr(s, 1, RLENGTH)
}

BEGIN {
    failed = 0
    nsyscalls = 0
    nall = 0
    nerrnos = 0
    width = 0
    inside = ""
    arches[1] = "x86_64"
    arches[2] = "aarch64"
    source["x86_64"] = "arch/x86/entry/syscalls/syscall_64.tbl"
    source["aarch64"] = "include/uapi/asm-generic/unistd.h"
    nwanted = split(regions, list, " ")
    for (i = 1; i <= nwanted; i++) wanted[list[i]] = 1
}

{
    where = FILENAME ":" FNR
    starts = marker("BEGIN")
    ends = marker("END")
    if (inside != "") {
        if (starts != "") fail(where ": a region starts inside region " inside)
        if (ends == "") next
        if (ends != inside) fail(where ": this ends region " ends ", not region " inside)
        print
        inside = ""
        next
    }
    if (ends != "") fail(where ": region " ends " ends here but did not start")
    print
    if (starts == "") next
    if (!(starts in wanted)) fail(where ": this file has no region named " starts)
    if (starts in seen) fail(where ": region " starts " is here a second time")
    seen[starts] = 1
    inside = starts
    emit(starts)
}

END {
    if (failed) exit 1
    if (what == "x86_64" || what == "aarch64") {
        emit_syscall_nr(what)
        exit 0
    }
    if (what == "table") {
        emit_syscall_table()
        exit 0
    }
    if (inside != "") fail(FILENAME ": region " inside " does not end")
    for (i = 1; i <= nwanted; i++)
        if (!(list[i] in seen)) fail(FILENAME ": region " list[i] " is missing")
}
'

# generate OUTPUT WHAT [REGIONS]: writes what OUTPUT will hold to $work.
generate() {
    new="$work/$(echo "$1" | tr / _)"
    if [ "$2" = splice ]; then
        awk -v what=splice -v regions="$3" "$GEN" "$DEF" "$1" > "$new"
    elif [ "$2" = table ]; then
        {
            table_head
            awk -v what=table "$GEN" "$DEF"
            printf '\n#endif /* LIGHTC_SYSCALL_TABLE_H */\n'
        } > "$new"
    else
        awk -v what="$2" "$GEN" "$DEF" > "$new"
    fi
}

# The text of syscall_table.h before its numbers.
table_head() {
    cat <<'EOF'
#ifndef LIGHTC_SYSCALL_TABLE_H
#define LIGHTC_SYSCALL_TABLE_H

/*
 * The syscall numbers of x86_64 and of aarch64, for seccomp filters.
 *
 * LC_SYS_X86_64_<name> and LC_SYS_AARCH64_<name> are the numbers of
 * syscall <name> on x86_64 and on aarch64, or (-1) where that arch has no
 * such syscall, for each syscall of syscalls.def: those lightc makes, whose
 * SYS_<name> in <lightc/syscall.h> is the number on the arch it is built
 * for, and those it only numbers, for filters, which have no SYS_ name.
 * Both arches' numbers are here on either arch, so a program built for one
 * can write a filter for the other, or a test check one, where the
 * kernel's headers give only their own arch's. tests/abi_check.c compares
 * each number with that arch's __NR_<name>, and checks that the arch has no
 * __NR_<name> for each (-1).
 *
 * <name> is the kernel's, as in __NR_<name>, which is not always the C
 * library's: fstatat is newfstatat on both arches, and pread is pread64.
 * The calls that aarch64 has only in a newer form, such as open (openat),
 * stat and lstat (newfstatat), and fork and vfork (clone), and those of
 * x86_64 alone, such as arch_prctl, are (-1) on aarch64; syscalls.def names
 * the call that does the work of each. The calls of the 32-bit ABIs, such
 * as fstatat64 and clock_gettime64, are on neither arch, and are not here.
 *
 * AUDIT_ARCH_X86_64 and AUDIT_ARCH_AARCH64 are the arch a filter reads in
 * seccomp_data.arch. They are spelled as <linux/audit.h> spells them, and
 * EM_X86_64, EM_AARCH64, __AUDIT_ARCH_64BIT and __AUDIT_ARCH_LE, which they
 * are made of, as <linux/elf-em.h> and <linux/audit.h> spell those, so this
 * header and those may be included in either order: a second definition
 * with the same tokens is no redefinition. One of these names that a
 * program defines itself, spelled otherwise, is a redefinition the compiler
 * warns of.
 *
 * A filter checks the arch first, then the numbers of that arch, which a
 * table of rows can pick for the arch it is built for, as lightbox's do:
 *
 *   #if defined(TARGET_AARCH64)
 *   #define TARGET_ARCH AUDIT_ARCH_AARCH64
 *   #define NR(name) LC_SYS_AARCH64_##name
 *   #else
 *   #define TARGET_ARCH AUDIT_ARCH_X86_64
 *   #define NR(name) LC_SYS_X86_64_##name
 *   #endif
 *
 *   #define DENY(X) X(ptrace, LC_ERR_PERM) X(clone3, LC_ERR_NOSYS)
 *   #define ROW(name, err) { NR(name), err },
 *   static const struct { int32_t nr; uint16_t err; } deny[] = { DENY(ROW) };
 *
 * A row of a call the target lacks would hold -1, which is no call's
 * number, so a filter keeps such calls in a list of their own, as lightbox
 * keeps those of x86_64 alone, or checks that it has none:
 *
 *   #define ON_TARGET(name, err) _Static_assert(NR(name) >= 0, #name);
 *   DENY(ON_TARGET)
 *
 * This header includes nothing, lightc's or the kernel's, and refers to
 * nothing in the library, so a test or a filter generator, built with a C
 * library or without one, can include it alone. So it is the one lightc
 * header that does not define the LC_HAS_ macros of <lightc/version.h>.
 *
 * Generated from syscalls.def by tools/gensyscalls.sh: edit syscalls.def,
 * not this file, then run sh tools/gensyscalls.sh.
 */

/* The arches, as the kernel's headers define them. */
#define EM_X86_64 62
#define EM_AARCH64 183
#define __AUDIT_ARCH_64BIT 0x80000000
#define __AUDIT_ARCH_LE 0x40000000
#define AUDIT_ARCH_X86_64 (EM_X86_64|__AUDIT_ARCH_64BIT|__AUDIT_ARCH_LE)
#define AUDIT_ARCH_AARCH64 (EM_AARCH64|__AUDIT_ARCH_64BIT|__AUDIT_ARCH_LE)

_Static_assert(AUDIT_ARCH_X86_64 == 0xc000003eU && AUDIT_ARCH_AARCH64 == 0xc00000b7U,
               "AUDIT_ARCH_X86_64 or AUDIT_ARCH_AARCH64 is not the kernel's value");

/* Each syscall, by name: its number on x86_64, then on aarch64. */
EOF
}

generate include/lightc/arch/x86_64/syscall_nr.h x86_64
generate include/lightc/arch/aarch64/syscall_nr.h aarch64
generate include/lightc/syscall_table.h table
generate include/lightc/result.h splice "errno-enum errno-names"
generate tests/abi_check.c splice "abi-syscalls abi-syscall-table abi-errnos"

# Every output was generated, so now replace the ones that changed.
for out in include/lightc/arch/x86_64/syscall_nr.h \
           include/lightc/arch/aarch64/syscall_nr.h \
           include/lightc/syscall_table.h \
           include/lightc/result.h \
           tests/abi_check.c; do
    new="$work/$(echo "$out" | tr / _)"
    if ! cmp -s "$new" "$out"; then
        cat "$new" > "$out"
        echo "updated $out"
    fi
done
