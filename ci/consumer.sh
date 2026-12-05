#!/bin/sh
# lightc — pkg-config consumer check
#
# Installs the configured build into a temporary DESTDIR and builds programs
# the way an outside project would, with only the flags from the installed
# lightc.pc:
#
#   - examples/hello.c, built in one step and with separate compile and link
#     steps, must be a static EXEC with no INTERP, or a static PIE (DYN)
#     where the Libs pass -static-pie, must pass ci/elfcheck.sh
#     (GNU_STACK RW, no PT_TLS, no RWX header, text and data on pages of
#     their own), and must run and exit 0;
#   - a program with a thread_local variable must compile, then fail to link
#     with the linker script's "lightc: thread_local" message, as must one
#     with a constructor or a destructor, with the script's message for it;
#   - the ABI guard of <lightc/version.h> and the installed <lightc/config.h>:
#     hello must fail to link against a liblightc.a whose ABI tag is another
#     minor version's, naming the tag it lacks; tests/regress/ARENA-abi-lcstats.c,
#     which flips NDEBUG, must build and pass; a -DLC_STATS other than the
#     library's must stop at config.h's #error; and a -fPIC plugin compiled
#     with the installed headers must load and run, as must one compiled
#     with -fPIC before the Cflags that reads a variable of its own, which
#     must hold no .lightc_abi and no reference to the ABI tag, as the
#     Cflags must give neither -fPIE nor -fPIC;
#   - the stack protector: the Cflags must give no stack protector flag,
#     so that a program gets its compiler's default; a -fPIC plugin with a
#     function built with -fstack-protector-strong, which imports
#     __stack_chk_fail, and on aarch64 __stack_chk_guard, must load and
#     run, and an overrun of an array in it must end its host by SIGABRT
#     with __stack_chk_fail's line on fd 2; a program with a
#     __stack_chk_fail of its own must run, and call its own on an
#     overrun, when linked with -Wl,-u,lc_tcb_bootstrap_main, and without
#     it die by SIGSEGV on x86_64, as the docs say;
#   - a call to a deprecated function, lc_socket_create, must warn, with the
#     message that names its replacement, and still build;
#   - a program that tests #if LC_HAS_SOCKET_OPEN and keeps its own copy
#     of the call otherwise, for an older lightc, must see the macro through
#     <lightc/socket.h> alone, as 20001, the number of 0.2.0-rc1 that it
#     keeps for good, and build with -Wundef -Werror, take the branch that
#     calls lc_socket_open, and run; one that includes <lightc/version.h>
#     alone must see it too;
#   - the Cflags must give -fno-math-errno, and tests/test_math_builtins.c,
#     which calls each math builtin that GCC may turn into a call to a
#     standard name such as floorf, must link and pass at -O0 and -O2, with
#     those Cflags and with -fmath-errno after them;
#   - a program that forks and clones but never allocates must link no
#     heap.o for lc_kernel_fork and lc_kernel_clone, which reach the heap's
#     fork hooks through weak references: the installed process.o must name
#     each hook, the thread module's lc_thread_fork_child among them, the
#     heap's lc_heap_thread_exit and lc_heap_clone_child, and the control
#     block's lc_tcb_clone_child as a weak reference (nm type w),
#     and the program's link map must have neither heap.o nor thread.o,
#     and tcb.o only where process.o calls __stack_chk_fail, as it does
#     when the library is built with the stack protector. It must run and
#     exit 0.
#   - a program that forks, clones and execs but never uses the lifecycle
#     must link no lifecycle.o, on every arch: process.o must name the
#     lifecycle's fork hook and the signals its shutdown setup blocked as
#     weak references (nm type w). lifecycle.o must name the thread
#     module's count of live threads as one too, so that a program that
#     uses lc_atexit, lc_lifecycle_shutdown_fd and lc_exit_by_signal but
#     no thread links no thread.o; it must run its exit handler and end by
#     the SIGTERM it reads from its fd.
#   - --gc-sections, which Libs pass: hello's link map must hold no
#     heap.o, thread.o or memory.o of liblightc.a, and hello keep nothing
#     of thread_asm.o, as _start reaches the heap's and the startup data's
#     setup through weak references. Its main has an array, which the
#     stack protector instruments: built with -fno-stack-protector it must
#     link no tcb.o either, and run under a seccomp filter that kills it on
#     any system call but execve, write and exit_group; built with
#     -fstack-protector-strong, and with the Cflags where the compiler
#     defaults to it, it must link tcb.o, for __stack_chk_fail, and run
#     under that filter with, on x86_64, the arch_prctl(ARCH_SET_FS) of
#     tcb.o's hook added, and no other call, and on x86_64 be killed
#     under the filter without it. hello must
#     keep its .lightc_abi, and fail to link against the other minor
#     version's liblightc.a with lightc-tiny.ld too; a program with a
#     thread_local variable that nothing refers to must still fail to link
#     with the linker script's message; one that reaches each function of
#     the library's assembly objects must define each and run;
#     tests/test_start.c, built as the suite that reads the startup data
#     and never allocates and as the one that allocates, must pass, the
#     first linking memory.o and no heap.o or thread.o, and tcb.o only for
#     the stack protector, the second heap.o and tcb.o; and in each
#     program built here, nm must show each
#     startup hook defined where a symbol of its object is, or of an object
#     that reads the thread pointer, for tcb.o's.
#   - the intrinsics headers, <immintrin.h>, <x86intrin.h> and <cpuid.h> on
#     x86_64 and <arm_neon.h> on aarch64, with each compiler of
#     INTRINSICS_CC: ninja install must put lightc's mm_malloc.h in the
#     Cflags' compat directory, and no mm_malloc.h in include/; a program
#     that uses them must compile with -Wall -Wextra -Wpedantic -Werror,
#     -nostdinc, the compiler's own include directory by -isystem and the
#     Cflags, in either order, then link with Libs and run, adding floats
#     with _mm_add_ps or vaddq_f32 (and, on x86_64, with an AVX2 and FMA
#     kernel where lc_cpu_features has them); with the Cflags alone, every
#     header it reaches must be the compiler's or the install's; and a call
#     of _mm_malloc or _mm_free must fail to compile, in either order, with
#     the messages of lightc's mm_malloc.h.
#   - a static PIE: the Libs must be lightc.pc's libs_pie or libs_nopie,
#     and libs_pie must pass -static-pie and -e _start_pie; hello built
#     with Cflags, cflags_pie and libs_pie, and with ldscript_tiny_pie in
#     place of ldscript_pie, must be a DYN with the DF_1_PIE flag, no
#     INTERP, no text relocation and no relocation but R_*_RELATIVE, which
#     _start_pie applies, enter at _start_pie, keep its build ID in the
#     first page, pass ci/elfcheck.sh and run; with either PIE script it
#     must keep its .lightc_abi and fail to link against another minor
#     version's library, and thread_local, a constructor or a destructor
#     must fail the link with the script's message; a program with a table
#     of function pointers must hold its run's addresses, also linked
#     with libs_pie and a script of its own that enters at _start; a
#     static PIE linked with lightc.ld or lightc-tiny.ld, or against a
#     liblightc.a with no start_pie.o, must fail to link with the script's
#     message, and a static executable that enters at _start_pie must fail
#     to link, naming _DYNAMIC; two runs of hello must load at different
#     bases, which a tracer reads from each run's auxiliary vector; and
#     under the seccomp filter of execve, write and exit_group, the program
#     with pointers must still exit 0, as its relocation makes no system
#     call.
#
# Usage, from a configured tree (the built programs are run, so CC must
# target this machine; it defaults to gcc):
#   ./configure release && sh ci/consumer.sh
# INTRINSICS_CC lists the compilers of the intrinsics check, a command of
# one word each, which must target this machine too. It defaults to CC and,
# when one is installed and CC is not it, clang.

set -eu

# CDPATH= keeps cd from looking up "ci/.." in the caller's CDPATH.
CDPATH= cd -- "$(dirname -- "$0")/.."

CC=${CC:-gcc}

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

[ -f build.ninja ] || fail "no build.ninja; run ./configure first"
command -v pkg-config >/dev/null || fail "pkg-config not found"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# --- Install ---

DESTDIR="$work/dest" ninja install
pc=$(find "$work/dest" -path '*/lib/pkgconfig/lightc.pc')
[ -n "$pc" ] || fail "ninja install wrote no lib/pkgconfig/lightc.pc"
prefix=${pc%/lib/pkgconfig/lightc.pc}

# PKG_CONFIG_SYSROOT_DIR would rewrite -I and -L but not -T, so point prefix
# at the DESTDIR copy instead. pkg-config searches PKG_CONFIG_PATH before
# PKG_CONFIG_LIBDIR, so unsetting the one and pointing the other at the
# DESTDIR keeps any other lightc.pc out of the search.
unset PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR
PKG_CONFIG_LIBDIR=${pc%/lightc.pc}
export PKG_CONFIG_LIBDIR
cflags=$(pkg-config --define-variable=prefix="$prefix" --cflags lightc)
libs=$(pkg-config --define-variable=prefix="$prefix" --libs lightc)
echo "cflags: $cflags"
echo "libs:   $libs"

# The Cflags give no code model, neither -fPIE nor -fPIC, so that a
# plugin's -fPIC holds wherever it is in the flags. A static PIE is
# compiled with lightc.pc's cflags_pie, -fPIE, too, which a compiler that
# does not make PIE code by default needs: pc_cflags keep the Cflags
# alone, and pie_cflags add cflags_pie.
pc_cflags=$cflags
for flag in $pc_cflags; do
    case $flag in
        -fPIE|-fpie|-fPIC|-fpic|-fno-PIE|-fno-pie|-fno-PIC|-fno-pic)
            fail "the Cflags give $flag, which would undo a plugin's -fPIC before them" ;;
    esac
done
cflags_pie=$(pkg-config --define-variable=prefix="$prefix" --variable=cflags_pie lightc)
[ "$cflags_pie" = -fPIE ] || fail "lightc.pc's cflags_pie are '$cflags_pie', not -fPIE"
# Nor a stack protector flag: a program gets its compiler's default, or
# what it gives, as liblightc.a's tcb.o seeds the canary and defines
# __stack_chk_fail, and on aarch64 __stack_chk_guard.
for flag in $pc_cflags; do
    case $flag in
        -fstack-protector*|-fno-stack-protector*)
            fail "the Cflags give $flag, which would undo the compiler's default stack protector or a program's own" ;;
    esac
done
pie_cflags="$pc_cflags $cflags_pie"

# The kind of program the Libs link: lightc.pc's ${libs_pie} or
# ${libs_nopie}, after configure's PIE_DEFAULT. A program linked with
# -static-pie is a DYN, and one linked with -static an EXEC. Where the
# Libs link a PIE, every program here is compiled with cflags_pie.
case " $libs " in
    *" -static-pie "*) libs_type=DYN; cflags=$pie_cflags ;;
    *) libs_type=EXEC ;;
esac

# Every path the flags name must exist in the DESTDIR install, so nothing
# is silently taken from an earlier install under the real prefix.
for flag in $cflags $libs; do
    case $flag in
        -I*|-L*|-T*)
            path=${flag#-?}
            case $path in
                "$prefix"/*) ;;
                *) fail "$flag is outside $prefix" ;;
            esac
            [ -e "$path" ] || fail "$flag: no such file or directory"
            ;;
    esac
done

# --- hello: static EXEC, no INTERP, a build ID, passes ci/elfcheck.sh, exits 0 ---

# ci/elfcheck.sh checks the program headers: GNU_STACK, TLS, RWX and the
# pages of the segments. It checks a PIE as it checks an EXEC, so the ELF
# type and the INTERP header, which mark a binary built some other way
# than lightc.pc says, are checked here. So is the build ID that Libs ask
# for: a SHA-1 in a PT_NOTE that lies in the file's first page, which a
# core dump keeps, so a crash report can be matched to the build.
check_hello() {
    exe=$1
    want_type=${2:-$libs_type}
    elf_type=$(readelf -h "$exe" | awk '$1 == "Type:" { print $2 }')
    [ "$elf_type" = "$want_type" ] || fail "$exe: ELF type is ${elf_type:-unknown}, want $want_type"
    if readelf -lW "$exe" | grep -q '^ *INTERP '; then
        fail "$exe has a PT_INTERP header"
    fi
    readelf -nW "$exe" | grep -Eq 'Build ID: [0-9a-f]{40}$' ||
        fail "$exe has no SHA-1 build ID"
    # The NOTE header's offset and size, in hex; awk may not read hex, so
    # the shell adds them.
    note=$(readelf -lW "$exe" | awk '$1 == "NOTE" { print $2, $5; exit }')
    [ -n "$note" ] || fail "$exe has no PT_NOTE header"
    note_end=$((${note% *} + ${note#* }))
    [ "$note_end" -le 4096 ] ||
        fail "$exe: its build ID note ends at byte $note_end, past the file's first 4 KiB"
    sh ci/elfcheck.sh "$exe" || fail "$exe did not pass ci/elfcheck.sh"

    status=0
    out=$("$exe") || status=$?
    [ "$status" -eq 0 ] || fail "$exe exited with status $status"
    case $out in
        "hello from lightc"*) ;;
        *) fail "$exe printed '$out'" ;;
    esac
    echo "ok: $exe"
}

# $cflags and $libs are unquoted on purpose: each is a list of words.
$CC $cflags examples/hello.c $libs -o "$work/hello" ||
    fail "hello did not build in one step"
check_hello "$work/hello"

$CC $cflags -c examples/hello.c -o "$work/hello-split.o" ||
    fail "hello did not compile with Cflags alone"
$CC "$work/hello-split.o" $libs -o "$work/hello-split" ||
    fail "hello did not link with Libs alone"
check_hello "$work/hello-split"

# --- thread_local: compiles, then the link fails with lightc's ASSERT ---

# thread_local is a keyword from C23 on (-std=c2x in GCC 13), not in GCC's
# default before GCC 15 (gnu17), so this program gets the -std configure picks.
if $CC -std=c23 -x c -E /dev/null >/dev/null 2>&1; then
    cstd=-std=c23
else
    cstd=-std=c2x
fi

cat > "$work/tls.c" << 'EOF'
#include <lightc/syscall.h>

static thread_local int counter = 5;

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    return ++counter == 6 ? 0 : 1;
}
EOF

$CC $cstd $cflags -c "$work/tls.c" -o "$work/tls.o" ||
    fail "the thread_local program did not compile"
if $CC "$work/tls.o" $libs -o "$work/tls" 2> "$work/tls.log"; then
    fail "the thread_local program linked"
fi
if ! grep -q 'lightc: thread_local is not supported' "$work/tls.log"; then
    cat "$work/tls.log" >&2
    fail "the thread_local link failed without lightc's message"
fi
echo "ok: thread_local program fails to link:"
grep 'lightc: thread_local' "$work/tls.log"

# A constructor or a destructor: nothing would run it, so the link fails.
for kind in constructor destructor; do
    cat > "$work/$kind.c" << EOF
#include <lightc/syscall.h>

static int ran;
__attribute__(($kind)) static void hook(void) { ran = 1; }

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    return ran;
}
EOF
    $CC $cstd $cflags -c "$work/$kind.c" -o "$work/$kind.o" ||
        fail "the $kind program did not compile"
    if $CC "$work/$kind.o" $libs -o "$work/$kind" 2> "$work/$kind.log"; then
        fail "the $kind program linked"
    fi
    if ! grep -q "lightc: ${kind}s are not supported" "$work/$kind.log"; then
        cat "$work/$kind.log" >&2
        fail "the $kind program's link failed without lightc's message"
    fi
    echo "ok: a $kind fails to link: $(grep -o "lightc: ${kind}s are not supported" "$work/$kind.log")"
done

# --- The ABI tag: another minor version's library does not link ---

version=$(pkg-config --modversion lightc)
major=${version%%.*}
minor=${version#*.}
minor=${minor%%.*}
tag="lc_abi_${major}_${minor}"
lib=$(find "$prefix" -name liblightc.a)
[ -n "$lib" ] || fail "no liblightc.a under $prefix"
# A copy of the library whose version.o defines the tag of minor version 999.
cp "$lib" "$work/other.a"
"${AR:-ar}" d "$work/other.a" version.o || fail "the installed liblightc.a has no version.o"
printf '__asm__(".globl lc_abi_%s_999\\n\\t.set lc_abi_%s_999, 0");\n' "$major" "$major" > "$work/other_version.c"
$CC -c "$work/other_version.c" -o "$work/version.o" || fail "the other version.o did not compile"
"${AR:-ar}" r "$work/other.a" "$work/version.o" 2>/dev/null
other_libs=$(printf '%s\n' $libs | sed "s|^-llightc\$|$work/other.a|")
if $CC "$work/hello-split.o" $other_libs -o "$work/hello-other" 2> "$work/other.log"; then
    fail "hello linked against a liblightc.a of another minor version"
fi
grep -q "undefined reference to .$tag'" "$work/other.log" || {
    cat "$work/other.log" >&2
    fail "the link against another minor version failed without naming $tag"
}
echo "ok: hello does not link against a liblightc.a of minor version 999 ($tag missing)"

# --- A program built with the other NDEBUG agrees on lc_arena ---

# It flips NDEBUG against its flags, which have none here.
$CC $cflags -Itests tests/regress/ARENA-abi-lcstats.c $libs -o "$work/arena" ||
    fail "ARENA-abi-lcstats did not build against the install"
"$work/arena" > "$work/arena.log" || {
    cat "$work/arena.log" >&2
    fail "ARENA-abi-lcstats failed against the install"
}
echo "ok: ARENA-abi-lcstats passes against the install"

# --- config.h: a -DLC_STATS other than the library's stops the build ---

config=$(find "$prefix" -path '*/include/lightc/config.h')
[ -n "$config" ] || fail "ninja install wrote no include/lightc/config.h"
stats=$(awk '$1 == "#define" && $2 == "LC_STATS" { print $3 }' "$config")
case $stats in
    0) other=1 ;;
    1) other=0 ;;
    *) fail "$config does not define LC_STATS as 0 or 1" ;;
esac
if $CC $cflags -DLC_STATS=$other -c examples/hello.c -o "$work/stats.o" 2> "$work/stats.log"; then
    fail "-DLC_STATS=$other compiled against an install built with LC_STATS=$stats"
fi
grep -q "lightc: this install was built with LC_STATS=$stats" "$work/stats.log" || {
    cat "$work/stats.log" >&2
    fail "-DLC_STATS=$other failed without config.h's message"
}
$CC $cflags -DLC_STATS=$stats -c examples/hello.c -o "$work/stats.o" ||
    fail "-DLC_STATS=$stats, the library's own, did not compile"
echo "ok: -DLC_STATS=$other stops at config.h, and -DLC_STATS=$stats builds"

# --- A -fPIC plugin compiled with lightc's headers loads ---

# A plugin is linked with no liblightc.a, so it uses only the headers'
# inline functions.
cat > "$work/plugin.c" << 'EOF'
#include <lightc/result.h>
#include <lightc/socket.h>

int plugin_swap(int value) {
    lc_result r = lc_ok(lc_network_to_host_16((uint16_t)value));
    return lc_is_ok(r) ? (int)r.value : -1;
}
EOF
cat > "$work/host.c" << 'EOF'
#include <lightc/library.h>

int main(int argc, char **argv, char **envp) {
    (void)envp;
    if (argc < 2) return 2;
    lc_result_ptr lib = lc_library_open(argv[1]);
    if (lc_ptr_is_err(lib)) return 3;
    lc_result_ptr sym = lc_library_find_symbol(lib.value, "plugin_swap");
    if (lc_ptr_is_err(sym)) return 4;
    int (*swap)(int);
    __builtin_memcpy(&swap, &sym.value, sizeof swap);
    int n = swap(0x0102);
    lc_library_close(lib.value);
    return n == 0x0201 ? 0 : 5;
}
EOF
$CC $cflags -fPIC -shared -nostdlib "$work/plugin.c" -o "$work/plugin.so" ||
    fail "the plugin did not build with the installed headers"
$CC $cflags "$work/host.c" $libs -o "$work/host" || fail "the plugin's host did not build"
status=0
"$work/host" "$work/plugin.so" || status=$?
[ "$status" -eq 0 ] || fail "the plugin did not load and run: status $status"
echo "ok: a -fPIC plugin built with the installed headers loads"

# -fPIC before the Cflags holds as well as after them, as they give no
# code model: the plugin reads a variable of its own, whose GOT entry an
# -fPIE after the -fPIC would turn into a PC-relative reference that a
# shared object may not hold, failing its link. A plugin compiled with
# -fPIC and no -fPIE carries no reference to the ABI tag of
# <lightc/version.h>, which it could not resolve: no .lightc_abi section
# and no undefined lc_abi_ symbol.
cat > "$work/plugin-pic.c" << 'EOF'
#include <lightc/result.h>
#include <lightc/socket.h>

int plugin_offset;

int plugin_swap(int value) {
    lc_result r = lc_ok(lc_network_to_host_16((uint16_t)value));
    return lc_is_ok(r) ? (int)r.value + plugin_offset : -1;
}
EOF
$CC -fPIC $pc_cflags -shared -nostdlib "$work/plugin-pic.c" -o "$work/plugin-pic.so" ||
    fail "the plugin compiled with -fPIC before the Cflags did not build"
if readelf -SW "$work/plugin-pic.so" | grep -q ' \.lightc_abi '; then
    fail "the plugin compiled with -fPIC before the Cflags has a .lightc_abi section"
fi
if nm -u "$work/plugin-pic.so" | grep -q 'lc_abi_'; then
    fail "the plugin compiled with -fPIC before the Cflags refers to the ABI tag: $(nm -u "$work/plugin-pic.so" | grep lc_abi_)"
fi
status=0
"$work/host" "$work/plugin-pic.so" || status=$?
[ "$status" -eq 0 ] || fail "the plugin compiled with -fPIC before the Cflags did not load and run: status $status"
echo "ok: a plugin compiled with -fPIC before the Cflags links, holds no ABI tag reference and loads"

# A plugin with a function built with the stack protector, as a plugin
# built with the Cflags is wherever the compiler defaults to it: it
# imports __stack_chk_fail, and on aarch64 __stack_chk_guard, which
# lc_library_open gives the host's own, so it loads and runs. Its function
# writes `length` bytes into an array of 16 of its frame, through a
# pointer the compiler cannot bound: past 16 it overruns the array, over
# the canary's copy, and the host then ends by SIGABRT, 134 from the
# shell, with __stack_chk_fail's line on fd 2. The host makes itself not
# dumpable, so that the death dumps no core.
cat > "$work/plugin-ssp.c" << 'EOF'
int plugin_fill(unsigned char byte, unsigned long length) {
    unsigned char array[16];
    unsigned char *p = array;
    __asm__ volatile("" : "+r"(p) : : "memory");
    for (unsigned long i = 0; i < length; i++) p[i] = byte;
    __asm__ volatile("" : : "r"(p) : "memory");
    int sum = 0;
    for (unsigned long i = 0; i < sizeof array; i++) sum += array[i];
    return sum;
}
EOF
cat > "$work/host-ssp.c" << 'EOF'
#include <lightc/library.h>
#include <lightc/syscall.h>

int main(int argc, char **argv, char **envp) {
    (void)envp;
    if (argc < 3) return 2;
    lc_result_ptr lib = lc_library_open(argv[1]);
    if (lc_ptr_is_err(lib)) return 3;
    lc_result_ptr sym = lc_library_find_symbol(lib.value, "plugin_fill");
    if (lc_ptr_is_err(sym)) return 4;
    int (*fill)(unsigned char, unsigned long);
    __builtin_memcpy(&fill, &sym.value, sizeof fill);
    unsigned long length = 0;
    for (const char *d = argv[2]; *d >= '0' && *d <= '9'; d++) length = length * 10 + (unsigned long)(*d - '0');
    if (lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0) return 5;
    int sum = fill(1, length);
    lc_library_close(lib.value);
    return sum == 16 ? 0 : 6;
}
EOF
$CC $cflags -fPIC -shared -nostdlib -fstack-protector-strong "$work/plugin-ssp.c" -o "$work/plugin-ssp.so" ||
    fail "the plugin built with the stack protector did not build"
nm -u "$work/plugin-ssp.so" | awk '$NF == "__stack_chk_fail" { found = 1 } END { exit !found }' ||
    fail "the plugin built with -fstack-protector-strong imports no __stack_chk_fail: $(nm -u "$work/plugin-ssp.so" | tr '\n' ' ')"
$CC $cflags "$work/host-ssp.c" $libs -o "$work/host-ssp" || fail "the host of the plugin with the stack protector did not build"
status=0
"$work/host-ssp" "$work/plugin-ssp.so" 16 || status=$?
[ "$status" -eq 0 ] || fail "the plugin built with the stack protector did not load and run: status $status"
status=0
"$work/host-ssp" "$work/plugin-ssp.so" 64 2> "$work/host-ssp.err" || status=$?
[ "$status" -eq 134 ] || fail "an overrun in the plugin built with the stack protector ended its host with status $status, not 134 (SIGABRT)"
grep -q '^lightc: __stack_chk_fail: the stack protector found a smashed stack$' "$work/host-ssp.err" || {
    cat "$work/host-ssp.err" >&2
    fail "an overrun in the plugin built with the stack protector did not write __stack_chk_fail's line"
}
echo "ok: a plugin built with the stack protector imports __stack_chk_fail, loads, runs, and its overrun ends the host by SIGABRT"

# A program with a __stack_chk_fail of its own, as one built with the
# stack protector had to define before lightc did, and a function built
# with it. Its definition takes the place of lightc's and satisfies every
# reference to it, so the program links tcb.o only for another of its
# symbols, and this one, which neither allocates nor starts a thread,
# links none: _start runs no hook. Linked with -Wl,-u,lc_tcb_bootstrap_main,
# as src/tcb.c and the docs tell such a program to be, it links tcb.o and
# its hook, runs, and an overrun calls its own __stack_chk_fail, which
# exits 77. Linked without, on x86_64 its first function built with the
# stack protector reads %fs:0x28 with no thread pointer and dies by
# SIGSEGV, 139 from the shell, as the docs say; on aarch64 lightc's
# __stack_chk_guard, which the function reads, links tcb.o all the same.
# Where the link links tcb.o for another object, as a mode's own objects
# may, it runs there too: the link map says which this is.
cat > "$work/own-chk.c" << 'EOF'
#include <lightc/syscall.h>

void __stack_chk_fail(void) { lc_kernel_exit(77); }

__attribute__((noinline)) static int fill(unsigned long length) {
    unsigned char array[16];
    unsigned char *p = array;
    __asm__ volatile("" : "+r"(p) : : "memory");
    for (unsigned long i = 0; i < length; i++) p[i] = 1;
    __asm__ volatile("" : : "r"(p) : "memory");
    int sum = 0;
    for (unsigned long i = 0; i < sizeof array; i++) sum += array[i];
    return sum;
}

int main(int argc, char **argv, char **envp) {
    (void)argv; (void)envp;
    return fill(argc > 1 ? 64 : 16) == 16 ? 0 : 6;
}
EOF
$CC $cflags -fstack-protector-strong "$work/own-chk.c" $libs -Wl,-u,lc_tcb_bootstrap_main -o "$work/own-chk-u" ||
    fail "the program with its own __stack_chk_fail did not build with -Wl,-u,lc_tcb_bootstrap_main"
$CC $cflags -fstack-protector-strong "$work/own-chk.c" $libs -Wl,-Map,"$work/own-chk.map" -o "$work/own-chk" ||
    fail "the program with its own __stack_chk_fail did not build"
status=0
"$work/own-chk-u" || status=$?
[ "$status" -eq 0 ] || fail "the program with its own __stack_chk_fail, linked with -Wl,-u,lc_tcb_bootstrap_main, ended with status $status, not 0"
status=0
"$work/own-chk-u" overrun || status=$?
[ "$status" -eq 77 ] || fail "an overrun in the program with its own __stack_chk_fail ended it with status $status, not its own 77"
if grep -q 'liblightc\.a(tcb\.o)' "$work/own-chk.map"; then
    own_tcb="links tcb.o"
    own_status=0
else
    case $($CC -dumpmachine) in
        x86_64*) ;;
        *) fail "the program with its own __stack_chk_fail links no tcb.o, though its code reads lightc's __stack_chk_guard" ;;
    esac
    own_tcb="links no tcb.o"
    own_status=139
fi
status=0
(ulimit -c 0; exec "$work/own-chk") > /dev/null 2>&1 || status=$?
[ "$status" -eq "$own_status" ] ||
    fail "the program with its own __stack_chk_fail, linked without -Wl,-u,lc_tcb_bootstrap_main, $own_tcb and ended with status $status, not $own_status, which the docs say"
echo "ok: a program with its own __stack_chk_fail runs, and calls its own, when linked with -Wl,-u,lc_tcb_bootstrap_main, and without it $own_tcb and ends with status $own_status"

# --- A deprecated function warns, and still builds ---

cat > "$work/deprecated.c" << 'EOF'
#include <lightc/socket.h>
int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    lc_result r = lc_socket_create(LC_SOCK_STREAM);
    if (r.error == 0) lc_socket_close((int32_t)r.value);
    return 0;
}
EOF
$CC $cflags "$work/deprecated.c" $libs -o "$work/deprecated" 2> "$work/deprecated.log" ||
    { cat "$work/deprecated.log"; fail "a call to lc_socket_create did not build"; }
grep -q "lc_socket_create.*deprecated.*lc_socket_open" "$work/deprecated.log" || {
    cat "$work/deprecated.log"
    fail "a call to lc_socket_create gave no deprecation warning naming lc_socket_open"
}
"$work/deprecated" || fail "the program that calls lc_socket_create did not run"
echo "ok: a call to lc_socket_create warns that it is deprecated, and builds"

# --- A feature macro: LC_HAS_SOCKET_OPEN picks lightc's call over a copy ---

# The copy stands for a program's own, kept for an older lightc: the branch
# is taken by the macro, so a lightc without lc_socket_open would build the
# copy instead.
cat > "$work/feature.c" << 'EOF'
#include <lightc/socket.h>

#if LC_HAS_SOCKET_OPEN
static lc_result open_socket(int32_t family, int32_t type) {
    return lc_socket_open(family, type, 0);
}
static const int used_lightc = 1;
#else
#include <lightc/syscall.h>
static lc_result open_socket(int32_t family, int32_t type) {
    /* 02000000: SOCK_CLOEXEC */
    return lc_result_from_sysret(lc_syscall3(SYS_socket, family, type | 02000000, 0));
}
static const int used_lightc = 0;
#endif

_Static_assert(LC_HAS_SOCKET_OPEN == 20001, "LC_HAS_SOCKET_OPEN is not 20001, 0.2.0-rc1");

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    if (!used_lightc) return 2;
    lc_result r = open_socket(LC_AF_UNIX, LC_SOCK_STREAM);
    if (r.error) return 1;
    lc_socket_close((int32_t)r.value);
    return 0;
}
EOF
$CC $cstd $cflags -Wundef -Werror "$work/feature.c" $libs -o "$work/feature" 2> "$work/feature.log" ||
    { cat "$work/feature.log"; fail "a program that tests #if LC_HAS_SOCKET_OPEN did not build with the installed headers"; }
status=0
"$work/feature" || status=$?
[ "$status" -eq 0 ] || fail "the program that tests #if LC_HAS_SOCKET_OPEN exited with status $status"
cat > "$work/feature_version.c" << 'EOF'
#include <lightc/version.h>
#ifndef LC_HAS_SOCKET_OPEN
#error "<lightc/version.h> alone does not define LC_HAS_SOCKET_OPEN"
#endif
EOF
$CC $cstd $cflags -c "$work/feature_version.c" -o "$work/feature_version.o" ||
    fail "the installed <lightc/version.h> alone does not define LC_HAS_SOCKET_OPEN"
echo "ok: #if LC_HAS_SOCKET_OPEN, 20001, takes lc_socket_open over a copy with the installed headers, and runs"

# --- Math: -fno-math-errno, and each builtin GCC may call links ---

# GCC calls floorf for __builtin_floorf where the target has no rounding
# instruction, sqrtf for a negative argument of __builtin_sqrtf under
# -fmath-errno, and so on; liblightc.a defines those names (decision N-a).
case " $cflags " in
    *" -fno-math-errno "*) ;;
    *) fail "the Cflags lack -fno-math-errno" ;;
esac
for level in -O0 -O2; do
    for errno in "" -fmath-errno; do
        how="$level${errno:+ $errno}"
        $CC $cstd $cflags $level $errno -Itests tests/test_math_builtins.c $libs -o "$work/math" ||
            fail "test_math_builtins did not build at $how"
        "$work/math" > "$work/math.log" 2>&1 || {
            cat "$work/math.log" >&2
            fail "test_math_builtins failed at $how"
        }
    done
done
echo "ok: each math builtin links and gives its result at -O0 and -O2, with and without -fno-math-errno"

# --- A program that forks and clones but never allocates links no heap.o ---

cat > "$work/forker.c" << 'EOF'
#include <lightc/syscall.h>

static int child(void *arg) {
    (void)arg;
    return 3;
}

static unsigned char stack[16384];

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    int32_t status = 0;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(5);
    if (pid < 0 || lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid || status != 5 << 8)
        return 1;
    pid = lc_kernel_clone(SIGCHLD, stack + sizeof stack, child, 0);
    if (pid < 0 || lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid || status != 3 << 8)
        return 2;
    return 0;
}
EOF
$CC $cflags "$work/forker.c" $libs -Wl,-Map,"$work/forker.map" -o "$work/forker" ||
    fail "the program that forks and clones did not build"
# The archive members of the link, one per line: the member, then what it
# was linked for. ld breaks a line after a long member name.
awk '/^Archive member included/ { on = 1; next }
     on && /^$/ { if (n) exit; next }
     on && /^[^ \t]/ { if (n) print line; line = $0; n++; next }
     on { line = line " " $0 }
     END { if (n) print line }' "$work/forker.map" | tr -s ' \t' ' ' > "$work/forker.members"
# The line of member $1, not those of the members linked for it.
member() {
    grep "^[^ ]*liblightc\.a($1) " "$work/forker.members" || true
}
[ -n "$(member process.o)" ] || fail "the program that forks and clones links no process.o"
# _start reaches the setup of main's control block through a weak
# reference too, so on every arch the map shows what process.o refers to.
if [ -n "$(member heap.o)$(member thread.o)" ]; then
    cat "$work/forker.members" >&2
    fail "a program that forks and clones but never allocates links heap.o or thread.o"
fi
# tcb.o only for the stack protector: process.o, built with it as the
# library is, calls __stack_chk_fail, which tcb.o defines, and then the
# program keeps it. Where process.o calls none, the program links no tcb.o.
nm_tool=${NM:-$($CC -print-prog-name=nm)}
process_ssp=$("$nm_tool" "$lib" 2>/dev/null | awk '/^process\.o:$/ { on = 1; next }
                                                /^[^ ].*:$/ { on = 0 }
                                                on && $1 == "U" && $2 == "__stack_chk_fail" { print "yes"; exit }')
if [ "$process_ssp" = yes ]; then
    [ -n "$(member tcb.o)" ] || fail "a program that forks and clones links no tcb.o, though process.o calls __stack_chk_fail"
    "$nm_tool" "$work/forker" | awk '$NF == "__stack_chk_fail" && $(NF - 1) ~ /^[TW]$/ { found = 1 } END { exit !found }' ||
        fail "a program that forks and clones links tcb.o but keeps no __stack_chk_fail, so something else took it"
    echo "ok: a program that forks and clones but never allocates links neither heap.o nor thread.o, and tcb.o for process.o's stack protector"
else
    if [ -n "$(member tcb.o)" ]; then
        cat "$work/forker.members" >&2
        fail "a program that forks and clones but never allocates links tcb.o, though process.o calls no __stack_chk_fail"
    fi
    echo "ok: a program that forks and clones but never allocates links neither heap.o nor thread.o nor tcb.o"
fi
# process.o names the heap's fork hooks, its release of a thread's heap
# state and its state for a child of lc_kernel_clone as weak references
# (nm type w), which pull in no heap.o; a strong one (U) would. The same
# for the thread module's fork hook, which would pull in thread.o, and the
# control block's block for such a child, which would pull in tcb.o.
nm_tool=${NM:-$($CC -print-prog-name=nm)}
"$nm_tool" "$lib" > "$work/lib.nm" 2>/dev/null || fail "$nm_tool cannot read $lib"
for hook in lc_heap_fork_prepare lc_heap_fork_parent lc_heap_fork_child lc_heap_thread_exit lc_heap_clone_child \
            lc_thread_fork_child lc_tcb_clone_child; do
    type=$(awk -v hook="$hook" '/^process\.o:$/ { on = 1; next }
                                /^[^ ].*:$/ { on = 0 }
                                on && $NF == hook { print $(NF - 1) }' "$work/lib.nm")
    [ "$type" = w ] || fail "process.o refers to $hook as '${type:-nothing}', not as a weak reference (w)"
done
echo "ok: process.o refers to the fork hooks of the heap and the thread module, and to lc_heap_thread_exit, lc_heap_clone_child and lc_tcb_clone_child, by weak references"
"$work/forker" || fail "the program that forks and clones exited with status $?"
echo "ok: the program that forks and clones runs"

# --- The lifecycle: forks and execs link none, and it links no thread.o ---

# The archive members of the link map $1, one per line, as for forker above.
link_members() {
    awk '/^Archive member included/ { on = 1; next }
         on && /^$/ { if (n) exit; next }
         on && /^[^ \t]/ { if (n) print line; line = $0; n++; next }
         on { line = line " " $0 }
         END { if (n) print line }' "$1" | tr -s ' \t' ' '
}

# Whether the members in the file $1 have liblightc.a's member $2.
has_member() {
    grep -q "^[^ ]*liblightc\.a($2) " "$1"
}

cat > "$work/execer.c" << 'EOF'
#include <lightc/syscall.h>

static int child(void *arg) {
    (void)arg;
    return 3;
}

static unsigned char stack[16384];

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    char *args[] = { "/nonexistent-lightc", 0 };
    int32_t status = 0;
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(lc_kernel_execute(args[0], args, envp) == -2 ? 5 : 6);
    if (pid < 0 || lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid || status != 5 << 8)
        return 1;
    pid = lc_kernel_clone(SIGCHLD, stack + sizeof stack, child, 0);
    if (pid < 0 || lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid || status != 3 << 8)
        return 2;
    return 0;
}
EOF
$CC $cflags "$work/execer.c" $libs -Wl,-Map,"$work/execer.map" -o "$work/execer" ||
    fail "the program that forks and execs did not build"
link_members "$work/execer.map" > "$work/execer.members"
has_member "$work/execer.members" process.o || fail "the program that forks and execs links no process.o"
if has_member "$work/execer.members" lifecycle.o; then
    cat "$work/execer.members" >&2
    fail "a program that forks and execs but never uses the lifecycle links lifecycle.o"
fi
echo "ok: a program that forks, clones and execs but never uses the lifecycle links no lifecycle.o"
for ref in process.o:lc_lifecycle_fork_child process.o:lc_lifecycle_blocked_signals \
           lifecycle.o:lc_thread_live_count; do
    object=${ref%%:*}
    symbol=${ref#*:}
    type=$(awk -v object="$object:" -v symbol="$symbol" '$0 == object { on = 1; next }
                                                       /^[^ ].*:$/ { on = 0 }
                                                       on && $NF == symbol { print $(NF - 1) }' "$work/lib.nm")
    [ "$type" = w ] || fail "$object refers to $symbol as '${type:-nothing}', not as a weak reference (w)"
done
echo "ok: process.o refers to the lifecycle's fork hook and blocked signals, and lifecycle.o to the live-thread count, by weak references"
"$work/execer" || fail "the program that forks and execs exited with status $?"
echo "ok: the program that forks, clones and execs runs"

cat > "$work/stopper.c" << 'EOF'
#include <lightc/lifecycle.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>

static void handler(void) {
    (void)lc_kernel_write_bytes(1, "handled\n", 8);
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    if (lc_atexit(handler).error) return 1;
    lc_result fd = lc_lifecycle_shutdown_fd(0);
    if (fd.error) return 2;
    if (lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM) != 0) return 3;
    lc_signal_info info;
    lc_result got = lc_signal_fd_read((int32_t)fd.value, &info, 1);
    if (got.error || got.value != 1) return 4;
    lc_exit_by_signal((int)info.signal);
}
EOF
$CC $cflags "$work/stopper.c" $libs -Wl,-Map,"$work/stopper.map" -o "$work/stopper" ||
    fail "the program that reads its shutdown fd did not build"
link_members "$work/stopper.map" > "$work/stopper.members"
has_member "$work/stopper.members" lifecycle.o || fail "the program that reads its shutdown fd links no lifecycle.o"
if has_member "$work/stopper.members" thread.o; then
    cat "$work/stopper.members" >&2
    fail "a program that uses the lifecycle but no thread links thread.o"
fi
echo "ok: a program that uses lc_atexit, lc_lifecycle_shutdown_fd and lc_exit_by_signal links no thread.o"
status=0
out=$("$work/stopper") || status=$?
[ "$status" -eq 143 ] || fail "the program that reads its shutdown fd ended with status $status, not 143 (SIGTERM)"
[ "$out" = handled ] || fail "the program that reads its shutdown fd printed '$out', not its exit handler's 'handled'"
echo "ok: it runs its exit handler and ends by the SIGTERM it read"

# --- --gc-sections: what a program keeps, and what it drops ---

# Libs link with --gc-sections, and liblightc.a puts each function and each
# variable in a section of its own, so a program keeps what _start reaches
# and nothing else. _start reaches the setup of main's control block and
# thread pointer and the keeping of the startup data through weak
# references (arch/x86_64/start.S), so hello, which only writes, links
# neither: no tcb.o, so no heap.o or thread.o, and no memory.o; and it keeps nothing of
# thread_asm.o. The link map lists the archive members the link took,
# before --gc-sections dropped what nothing reached: in the faultinject
# build fault.o, which defines lc_syscallN there, names thread_asm.o's and
# clone_asm.o's entry points, so the link takes both and then keeps none
# of their code. So for thread_asm.o the check is of what hello defines.
case " $libs " in
    *" -Wl,--gc-sections "*) ;;
    *) fail "the Libs lack -Wl,--gc-sections" ;;
esac

# The global symbols that the installed object $1 defines, one a line.
object_symbols() {
    awk -v object="$1:" '$0 == object { on = 1; next }
                         /^[^ ].*:$/ { on = 0 }
                         on && NF == 3 && $2 ~ /^[A-Z]$/ && $2 != "U" { print $3 }' "$work/lib.nm" | sort -u
}
# The symbols that the program $1 defines, one a line.
program_symbols() {
    "$nm_tool" "$1" | awk 'NF == 3 && $2 != "U" && $2 != "w" && $2 != "v" { print $3 }' | sort -u
}
# The global symbols of the installed object $1 that the program $2 keeps.
kept_of() {
    object_symbols "$1" > "$work/kept.object"
    program_symbols "$2" > "$work/kept.program"
    comm -12 "$work/kept.object" "$work/kept.program"
}

# hello's main has an array, msg, which -fstack-protector-strong
# instruments: then it calls __stack_chk_fail, which links tcb.o, whose
# hook seeds the canary before main. hello is built three ways: with the
# Cflags alone, so with the compiler's default, which most distributions'
# GCC make -fstack-protector-strong and clang may not; with
# -fno-stack-protector, so that nothing it reaches is built with the
# stack protector, as the library functions it calls, inline system calls,
# are not; and with -fstack-protector-strong. Each links no heap.o,
# thread.o or memory.o, and keeps nothing of thread_asm.o; the first links
# tcb.o where its main calls __stack_chk_fail, the second none, and the
# third does.
# Checks the program $1, whose link map is $2, built with the stack
# protector where $3 is yes.
check_hello_links() {
    link_members "$2" > "$2.members"
    for object in heap.o thread.o memory.o; do
        if has_member "$2.members" "$object"; then
            cat "$2.members" >&2
            fail "$1 links $object"
        fi
    done
    if [ "$3" = yes ]; then
        has_member "$2.members" tcb.o || fail "$1, whose main is built with the stack protector, links no tcb.o"
    elif has_member "$2.members" tcb.o; then
        cat "$2.members" >&2
        fail "$1, built with nothing of the stack protector, links tcb.o"
    fi
    [ -z "$(kept_of thread_asm.o "$1")" ] || fail "$1 keeps $(kept_of thread_asm.o "$1") of thread_asm.o"
    echo "ok: $1 links no heap.o, thread.o or memory.o, $([ "$3" = yes ] && echo "tcb.o for the stack protector" || echo "no tcb.o"), and keeps nothing of thread_asm.o; its members:" \
        $(sed 's/^[^(]*(\([^)]*\)).*/\1/' "$2.members")
}
$CC $cflags -c examples/hello.c -o "$work/hello-cflags.o" || fail "hello did not compile with the Cflags"
if "$nm_tool" -u "$work/hello-cflags.o" | awk '$NF == "__stack_chk_fail" { found = 1 } END { exit !found }'; then
    hello_ssp=yes
else
    hello_ssp=no
fi
echo "hello built with the Cflags is built with the stack protector: $hello_ssp"
$CC $cflags examples/hello.c $libs -Wl,-Map,"$work/hello.map" -o "$work/hello-map" ||
    fail "hello did not build with a link map"
check_hello_links "$work/hello-map" "$work/hello.map" "$hello_ssp"
$CC $cflags -fno-stack-protector examples/hello.c $libs -Wl,-Map,"$work/hello-nossp.map" -o "$work/hello-nossp" ||
    fail "hello did not build with -fno-stack-protector"
check_hello_links "$work/hello-nossp" "$work/hello-nossp.map" no
$CC $cflags -fstack-protector-strong examples/hello.c $libs -Wl,-Map,"$work/hello-ssp.map" -o "$work/hello-ssp" ||
    fail "hello did not build with -fstack-protector-strong"
check_hello_links "$work/hello-ssp" "$work/hello-ssp.map" yes

# Nor does hello make a system call before main, as the heap's setup did
# (arch_prctl, on x86_64), unless it is built with the stack protector:
# under a seccomp filter that allows the execve that starts it, write and
# exit_group, and kills the process on any other call, it must print and
# exit 0. With the stack protector, tcb.o's hook installs main's control
# block, whose word at %fs:0x28 is the canary, with one
# arch_prctl(ARCH_SET_FS) on x86_64, and on aarch64 sets its thread
# pointer and __stack_chk_guard with no system call: the second filter
# allows that arch_prctl too, and only with ARCH_SET_FS, and is the first
# on aarch64. ONLY_THREAD_POINTER builds the second.
cat > "$work/only.c" << 'EOF'
#include <lightc/syscall.h>

/* <linux/seccomp.h>, <linux/filter.h> and <linux/audit.h> */
#define ONLY_SET_MODE_FILTER  1
#define ONLY_RET_KILL_PROCESS 0x80000000u
#define ONLY_RET_ALLOW        0x7fff0000u
#define ONLY_LD_W_ABS         0x20      /* BPF_LD | BPF_W | BPF_ABS */
#define ONLY_JEQ_K            0x15      /* BPF_JMP | BPF_JEQ | BPF_K */
#define ONLY_RET_K            0x06      /* BPF_RET | BPF_K */
#if defined(__x86_64__)
#define ONLY_AUDIT_ARCH 0xc000003eu
#else
#define ONLY_AUDIT_ARCH 0xc00000b7u
#endif

typedef struct { uint16_t code; uint8_t jt; uint8_t jf; uint32_t k; } only_insn;
typedef struct { uint16_t length; const only_insn *filter; } only_program;

/* Executes argv[1] under a filter that allows execve, write and exit_group,
 * and with ONLY_THREAD_POINTER on x86_64 arch_prctl(ARCH_SET_FS) too, by
 * the offsets of struct seccomp_data: nr at 0, arch at 4, the low half of
 * the first argument at 16. */
int main(int argc, char **argv, char **envp) {
    if (argc < 2) return 2;
    static const only_insn filter[] = {
        { ONLY_LD_W_ABS, 0, 0, 4 },
        { ONLY_JEQ_K, 1, 0, ONLY_AUDIT_ARCH },
        { ONLY_RET_K, 0, 0, ONLY_RET_KILL_PROCESS },
        { ONLY_LD_W_ABS, 0, 0, 0 },
#if defined(ONLY_THREAD_POINTER) && defined(__x86_64__)
        { ONLY_JEQ_K, 6, 0, SYS_execve },
        { ONLY_JEQ_K, 5, 0, SYS_write },
        { ONLY_JEQ_K, 4, 0, SYS_exit_group },
        { ONLY_JEQ_K, 0, 2, SYS_arch_prctl },
        { ONLY_LD_W_ABS, 0, 0, 16 },
        { ONLY_JEQ_K, 1, 0, 0x1002 },    /* ARCH_SET_FS */
#else
        { ONLY_JEQ_K, 3, 0, SYS_execve },
        { ONLY_JEQ_K, 2, 0, SYS_write },
        { ONLY_JEQ_K, 1, 0, SYS_exit_group },
#endif
        { ONLY_RET_K, 0, 0, ONLY_RET_KILL_PROCESS },
        { ONLY_RET_K, 0, 0, ONLY_RET_ALLOW },
    };
    only_program program = { (uint16_t)(sizeof filter / sizeof filter[0]), filter };
    if (lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return 3;
    if (lc_kernel_seccomp(ONLY_SET_MODE_FILTER, 0, &program) != 0) return 4;
    (void)lc_syscall3(SYS_execve, (int64_t)argv[1], (int64_t)(argv + 1), (int64_t)envp);
    return 5;
}
EOF
$CC $cstd $cflags "$work/only.c" $libs -o "$work/only" || fail "the seccomp launcher did not build"
$CC $cstd $cflags -DONLY_THREAD_POINTER "$work/only.c" $libs -o "$work/only-tp" ||
    fail "the seccomp launcher that allows the thread pointer's arch_prctl did not build"
# Runs the program $2 under the launcher $1, which must let it print and
# exit 0; $3 names the calls the launcher allows.
run_only() {
    status=0
    out=$("$1" "$2") || status=$?
    case $status in
        0) ;;
        3|4) fail "the seccomp launcher could not install its filter (status $status)" ;;
        159) fail "$2 made a system call other than $3, which killed it with SIGSYS" ;;
        *) fail "$2 under a filter of $3 ended with status $status" ;;
    esac
    case $out in
        "hello from lightc"*) ;;
        *) fail "$2 under a filter of $3 printed '$out'" ;;
    esac
}
run_only "$work/only" "$work/hello-nossp" "execve, write and exit_group"
echo "ok: hello built with -fno-stack-protector makes no system call but write and exit_group"
case $($CC -dumpmachine) in
    x86_64*) tp_calls="execve, write, exit_group and arch_prctl(ARCH_SET_FS)" ;;
    *) tp_calls="execve, write and exit_group" ;;
esac
run_only "$work/only-tp" "$work/hello-ssp" "$tp_calls"
# On x86_64 that arch_prctl is needed, not only allowed: under the first
# filter, hello built with the stack protector is killed by SIGSYS, 159
# from the shell, with no core.
case $($CC -dumpmachine) in
    x86_64*)
        status=0
        (ulimit -c 0; exec "$work/only" "$work/hello-ssp") > /dev/null 2>&1 || status=$?
        [ "$status" -eq 159 ] ||
            fail "hello built with the stack protector under a filter of execve, write and exit_group ended with status $status, not 159 (SIGSYS): has its arch_prctl gone?"
        ;;
esac
if [ "$hello_ssp" = yes ]; then
    run_only "$work/only-tp" "$work/hello-map" "$tp_calls"
else
    run_only "$work/only" "$work/hello-map" "execve, write and exit_group"
fi
echo "ok: hello built with the stack protector makes no system call but $tp_calls, and with the Cflags as its build says"

# What a program needs and nothing refers to, which the linker scripts
# KEEP. The build ID check_hello checks above. The references to the ABI
# tag: hello keeps its .lightc_abi, and fails to link against the library
# of another minor version with lightc-tiny.ld too, as with lightc.ld
# above; with its own library it links and runs.
readelf -SW "$work/hello-map" | grep -q ' \.lightc_abi ' ||
    fail "hello, linked with Libs, has no .lightc_abi section"
# The Libs' script is lightc.ld, or lightc-pie.ld where they link a PIE,
# whose tiny twin is ldscript_tiny_pie.
if [ "$libs_type" = DYN ]; then
    tiny_variable=ldscript_tiny_pie
    script=lightc-pie
else
    tiny_variable=ldscript_tiny
    script=lightc
fi
tiny=$(pkg-config --define-variable=prefix="$prefix" --variable=$tiny_variable lightc)
[ -f "$tiny" ] || fail "lightc.pc's $tiny_variable, '$tiny', is no file"
tiny_libs=$(printf '%s\n' $libs | sed "s|^-T.*/$script\.ld\$|-T$tiny|")
tiny_other_libs=$(printf '%s\n' $other_libs | sed "s|^-T.*/$script\.ld\$|-T$tiny|")
case " $(echo $tiny_libs) " in
    *" -T$tiny "*) ;;
    *) fail "the Libs name no -T with $script.ld to swap for $tiny" ;;
esac
if $CC "$work/hello-split.o" $tiny_other_libs -o "$work/hello-other-tiny" 2> "$work/other-tiny.log"; then
    fail "hello linked with lightc-tiny.ld against a liblightc.a of another minor version"
fi
grep -q "undefined reference to .$tag'" "$work/other-tiny.log" || {
    cat "$work/other-tiny.log" >&2
    fail "the link with lightc-tiny.ld against another minor version failed without naming $tag"
}
$CC "$work/hello-split.o" $tiny_libs -o "$work/hello-tiny" || fail "hello did not link with lightc-tiny.ld"
out=$("$work/hello-tiny") || fail "hello linked with lightc-tiny.ld exited with status $?"
echo "ok: hello keeps .lightc_abi, and with lightc-tiny.ld too does not link against minor version 999 ($tag missing)"

# The TLS sections, which the linker scripts' ASSERT checks: a
# thread_local variable that nothing refers to still fails the link, as
# one that the program uses does above. Not static, so the compiler keeps
# it.
cat > "$work/tls_unused.c" << 'EOF'
#include <lightc/syscall.h>

thread_local int unused_counter = 5;

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    return 0;
}
EOF
$CC $cstd $cflags -c "$work/tls_unused.c" -o "$work/tls_unused.o" ||
    fail "the program with an unused thread_local did not compile"
if $CC "$work/tls_unused.o" $libs -o "$work/tls_unused" 2> "$work/tls_unused.log"; then
    fail "the program with a thread_local that nothing refers to linked"
fi
grep -q 'lightc: thread_local is not supported' "$work/tls_unused.log" || {
    cat "$work/tls_unused.log" >&2
    fail "the link of a thread_local that nothing refers to failed without lightc's message"
}
echo "ok: a thread_local that nothing refers to fails to link too"

# The functions of the library's assembly objects, which a program keeps
# by its calls, as it keeps those of the C sources: one that reaches each
# defines each global symbol of those objects, and runs. In the
# faultinject build, the C functions of src/fault.c call the assembly ones,
# which are named lc_fault_raw_*.
cat > "$work/asm.c" << 'EOF'
#include <lightc/coroutine.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>

static int clone_child(void *arg) {
    (void)arg;
    return 3;
}

static int32_t thread_body(void *arg) {
    *(int *)arg = 7;
    return 0;
}

static int coroutine_steps;

static void coroutine_body(void *arg) {
    (void)arg;
    coroutine_steps++;
    lc_coroutine_yield();
    coroutine_steps++;
}

static unsigned char stack[16384];

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    /* Each wrapper, with arguments that getpid ignores. */
    lc_sysret pid = lc_syscall0(SYS_getpid);
    if (pid <= 0) return 1;
    if (lc_syscall1(SYS_getpid, 1) != pid || lc_syscall2(SYS_getpid, 1, 2) != pid ||
        lc_syscall3(SYS_getpid, 1, 2, 3) != pid || lc_syscall4(SYS_getpid, 1, 2, 3, 4) != pid ||
        lc_syscall5(SYS_getpid, 1, 2, 3, 4, 5) != pid ||
        lc_syscall6(SYS_getpid, 1, 2, 3, 4, 5, 6) != pid)
        return 2;
    int32_t status = 0;
    lc_sysret child = lc_kernel_clone(SIGCHLD, stack + sizeof stack, clone_child, 0);
    if (child < 0 || lc_kernel_wait_for_child((int32_t)child, &status, 0) != child || status != 3 << 8)
        return 3;
    int value = 0;
    lc_thread thread;
    if (lc_thread_create(&thread, thread_body, &value).error) return 4;
    lc_thread_join(&thread);
    if (value != 7) return 5;
    lc_scheduler scheduler = lc_scheduler_create();
    if (lc_coroutine_create(&scheduler, coroutine_body, 0) == 0) return 6;
    lc_scheduler_run(&scheduler);
    lc_scheduler_destroy(&scheduler);
    return coroutine_steps == 2 ? 0 : 7;
}
EOF
$CC $cstd $cflags "$work/asm.c" $libs -o "$work/asm" || fail "the program that reaches the assembly did not build"
"$nm_tool" "$work/asm" > "$work/asm.nm" || fail "$nm_tool cannot read $work/asm"
asm_symbols=0
for object in start.o syscall.o thread_asm.o clone_asm.o coroutine_asm.o; do
    symbols=$(awk -v object="$object:" '$0 == object { on = 1; next }
                                        /^[^ ].*:$/ { on = 0 }
                                        on && NF == 3 && $2 == "T" { print $3 }' "$work/lib.nm")
    [ -n "$symbols" ] || fail "the installed $object defines no function"
    for symbol in $symbols; do
        awk -v symbol="$symbol" '$NF == symbol && $(NF - 1) == "T" { found = 1 } END { exit !found }' "$work/asm.nm" ||
            fail "the program that reaches $symbol of $object does not define it"
        asm_symbols=$((asm_symbols + 1))
    done
done
status=0
"$work/asm" || status=$?
[ "$status" -eq 0 ] || fail "the program that reaches the assembly exited with status $status"
echo "ok: a program that reaches the $asm_symbols functions of the assembly objects defines each and runs"

# The startup hooks: tests/test_start.c, built as the suite that reads the
# startup data and never allocates, and as the one that allocates. Each
# must pass. The first links memory.o, whose lc_runtime_init _start called,
# and no heap.o or thread.o, and keeps nothing of thread_asm.o (see hello
# above); it links tcb.o only for the stack protector, as the functions of
# tests/test.h and of the library's objects it links, print.o's among
# them, are built with it, and then keeps __stack_chk_fail, and the suite
# checks the block and the seed; the second heap.o, and tcb.o, whose
# lc_tcb_bootstrap_main _start called, and memory.o.
for suite in data heap; do
    case $suite in
        data) define= ;;
        heap) define=-DTEST_START_HEAP=1 ;;
    esac
    exe="$work/test_start_$suite"
    $CC $cstd $cflags -Itests $define tests/test_start.c $libs -Wl,-Map,"$exe.map" -o "$exe" ||
        fail "test_start_$suite did not build against the install"
    "$exe" > "$exe.log" 2>&1 || {
        cat "$exe.log" >&2
        fail "test_start_$suite failed against the install"
    }
    link_members "$exe.map" > "$exe.members"
    has_member "$exe.members" memory.o || fail "test_start_$suite links no memory.o"
    case $suite in
        data)
            for object in heap.o thread.o; do
                if has_member "$exe.members" "$object"; then
                    cat "$exe.members" >&2
                    fail "test_start_data, which never allocates, links $object"
                fi
            done
            if has_member "$exe.members" tcb.o; then
                "$nm_tool" "$exe" | awk '$NF == "__stack_chk_fail" && $(NF - 1) ~ /^[TW]$/ { found = 1 } END { exit !found }' ||
                    fail "test_start_data links tcb.o but keeps no __stack_chk_fail, so something else took it"
            fi
            [ -z "$(kept_of thread_asm.o "$exe")" ] || fail "test_start_data, which never allocates, keeps code of thread_asm.o"
            ;;
        heap)
            has_member "$exe.members" heap.o || fail "test_start_heap links no heap.o"
            has_member "$exe.members" tcb.o || fail "test_start_heap links no tcb.o"
            ;;
    esac
done
echo "ok: test_start_data passes with memory.o, no heap.o, and tcb.o only for the stack protector, and test_start_heap with heap.o and tcb.o"

# Each startup hook is a weak reference of _start, which is 0 where the
# program does not link the hook's object: then nothing the hook sets up
# may be read. Only the hook's own object reads it, or, for the thread
# pointer, which lc_tcb_bootstrap_main sets, an object whose source
# includes src/tcb.h and so refers to the hook: heap.o, thread.o and
# coroutine.o. lightio.o, whose source no longer includes it, stays in the
# list, as it pulls in thread.o and coroutine.o. Wherever nm shows a symbol of such an object
# in a program, it must show the hook defined too. The objects' global
# symbols come from the installed library.
for object in heap thread tcb coroutine lightio memory; do
    object_symbols $object.o > "$work/$object.syms"
    [ -s "$work/$object.syms" ] || fail "the installed $object.o defines no symbol"
done
hook_programs=0
for exe in "$work/hello-map" "$work/hello-nossp" "$work/hello-ssp" "$work/forker" "$work/execer" "$work/stopper" "$work/asm" \
           "$work/test_start_data" "$work/test_start_heap" "$work/host" "$work/host-ssp" "$work/arena"; do
    program_symbols "$exe" > "$work/exe.syms"
    for pair in heap:lc_tcb_bootstrap_main thread:lc_tcb_bootstrap_main tcb:lc_tcb_bootstrap_main \
                coroutine:lc_tcb_bootstrap_main lightio:lc_tcb_bootstrap_main memory:lc_runtime_init; do
        object=${pair%%:*}
        hook=${pair#*:}
        if [ -n "$(comm -12 "$work/$object.syms" "$work/exe.syms")" ] && ! grep -qx "$hook" "$work/exe.syms"; then
            fail "$exe links $object.o but not its startup hook $hook, which _start would skip"
        fi
    done
    hook_programs=$((hook_programs + 1))
done
echo "ok: in each of the $hook_programs programs checked, nm shows each startup hook defined where a symbol of its object is"

# --- A static PIE: libs_pie links one, which loads at a random base ---

# lightc.pc gives the link flags of each kind of program, libs_pie and
# libs_nopie, and Libs are one of them, configure's PIE_DEFAULT. hello
# built with libs_pie, and with the tiny script, must be a static PIE: a
# DYN with the DF_1_PIE flag and no INTERP, whose only relocations are the
# R_*_RELATIVE ones that _start_pie applies (src/reloc.c), none in its
# text and no REL table, and which enters at _start_pie. readelf -r lists
# DT_RELR's relocations with no R_ type, as all of them are relative.
pc_variable() {
    pkg-config --define-variable=prefix="$prefix" --variable="$1" lightc
}
libs_pie=$(pc_variable libs_pie)
libs_nopie=$(pc_variable libs_nopie)
[ -n "$libs_pie" ] && [ -n "$libs_nopie" ] || fail "lightc.pc has no libs_pie or no libs_nopie"
# pkg-config --libs puts the -L flags first, so the words are compared
# sorted.
sorted_words() {
    printf '%s\n' $1 | LC_ALL=C sort | tr '\n' ' '
}
case $(sorted_words "$libs") in
    "$(sorted_words "$libs_pie")"|"$(sorted_words "$libs_nopie")") ;;
    *) fail "the Libs are neither libs_pie nor libs_nopie" ;;
esac
case " $libs_pie " in
    *" -static-pie "*) ;;
    *) fail "libs_pie lack -static-pie" ;;
esac
case " $libs_pie " in
    *" -Wl,-e,_start_pie "*) ;;
    *) fail "libs_pie do not enter at _start_pie (-Wl,-e,_start_pie)" ;;
esac
tiny_pie=$(pc_variable ldscript_tiny_pie)
pie_script=$(pc_variable ldscript_pie)
[ -f "$tiny_pie" ] && [ -f "$pie_script" ] || fail "lightc.pc's ldscript_pie or ldscript_tiny_pie is no file"
tiny_libs_pie=$(printf '%s\n' $libs_pie | sed "s|^-T$pie_script\$|-T$tiny_pie|")
case " $(echo $tiny_libs_pie) " in
    *" -T$tiny_pie "*) ;;
    *) fail "libs_pie name no -T $pie_script to swap for $tiny_pie" ;;
esac

# check_pie_file checks the file of a static PIE; check_pie checks hello
# as check_hello does too, and runs it.
check_pie_file() {
    exe=$1
    [ "$(readelf -hW "$exe" | awk '$1 == "Type:" { print $2 }')" = DYN ] || fail "$exe is not a DYN"
    if readelf -lW "$exe" | grep -q 'INTERP'; then fail "$exe has an INTERP header"; fi
    readelf -dW "$exe" | grep -Eq '\(FLAGS_1\) +Flags:.* PIE' || fail "$exe has no DF_1_PIE flag"
    if readelf -dW "$exe" | grep -Eq '\(TEXTREL\)|\(FLAGS\) .*TEXTREL'; then
        fail "$exe has text relocations"
    fi
    other=$(readelf -rW "$exe" | awk '$3 ~ /^R_/ && $3 !~ /^R_(X86_64|AARCH64)_(RELATIVE|NONE)$/ { print $3 }' | sort -u | tr '\n' ' ')
    [ -z "$other" ] || fail "$exe has relocations that _start_pie does not apply: $other"
    if readelf -SW "$exe" | grep -q ' \.rel\.'; then
        fail "$exe has a REL table, which _start_pie does not apply"
    fi
    # It enters at _start_pie, which relocates it, not at _start.
    entry=$(readelf -hW "$exe" | awk '$1 == "Entry" { print $4 }')
    start_pie=$(nm "$exe" | awk '$3 == "_start_pie" { print $1 }')
    [ -n "$start_pie" ] || fail "$exe has no symbol _start_pie"
    [ "$((entry))" -eq "$((0x$start_pie))" ] || fail "$exe enters at $entry, not at _start_pie (0x$start_pie)"
}
check_pie() {
    check_hello "$1" DYN
    check_pie_file "$1"
}
$CC $pie_cflags examples/hello.c $libs_pie -o "$work/hello-pie" || fail "hello did not build with libs_pie"
check_pie "$work/hello-pie"
$CC $pie_cflags -c examples/hello.c -o "$work/hello-split-pie.o" || fail "hello did not compile with cflags_pie"
$CC "$work/hello-split-pie.o" $tiny_libs_pie -o "$work/hello-pie-tiny" || fail "hello did not link with lightc-tiny-pie.ld"
check_pie "$work/hello-pie-tiny"
echo "ok: hello, linked with libs_pie and with lightc-tiny-pie.ld, is a static PIE that enters at _start_pie"

# The PIE scripts keep what lightc.ld keeps, and check what it checks:
# hello keeps its .lightc_abi and fails to link against another minor
# version's library, with either PIE script, and a thread_local, a
# constructor or a destructor fails the link with the script's message.
readelf -SW "$work/hello-pie" | grep -q ' \.lightc_abi ' ||
    fail "hello, linked with libs_pie, has no .lightc_abi section"
for pie_libs in "$libs_pie" "$tiny_libs_pie"; do
    other_pie_libs=$(printf '%s\n' $pie_libs | sed "s|^-llightc\$|$work/other.a|")
    if $CC "$work/hello-split-pie.o" $other_pie_libs -o "$work/hello-other-pie" 2> "$work/other-pie.log"; then
        fail "hello linked with $(printf '%s\n' $pie_libs | sed -n 's|^-T||p') against a liblightc.a of another minor version"
    fi
    grep -q "undefined reference to .$tag'" "$work/other-pie.log" || {
        cat "$work/other-pie.log" >&2
        fail "a static PIE's link against another minor version failed without naming $tag"
    }
done
for kind in tls:"thread_local is not supported" constructor:"constructors are not supported" destructor:"destructors are not supported"; do
    object=${kind%%:*}
    message=${kind#*:}
    $CC $cstd $pie_cflags -c "$work/$object.c" -o "$work/$object-pie.o" ||
        fail "the $object program did not compile with cflags_pie"
    if $CC "$work/$object-pie.o" $libs_pie -o "$work/$object-pie" 2> "$work/$object-pie.log"; then
        fail "the $object program linked with libs_pie"
    fi
    grep -q "lightc: $message" "$work/$object-pie.log" || {
        cat "$work/$object-pie.log" >&2
        fail "the $object program's link with libs_pie failed without lightc's message"
    }
done
echo "ok: with the PIE scripts hello keeps .lightc_abi and does not link against minor version 999, and thread_local, a constructor and a destructor fail the link"

# A program with pointers in its data, which need relocations: a table of
# function pointers and a pointer into .rodata, which it compares with the
# addresses it computes.
cat > "$work/pointers.c" << 'EOF'
#include <lightc/syscall.h>

static int one(void) { return 1; }
static int two(void) { return 2; }
static int (*const table[])(void) = { one, two };
static const char text[] = "pointers";
static const char *pointer = text + 3;

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv; (void)envp;
    int (*const *t)(void) = table;
    const char **p = &pointer;
    __asm__ volatile("" : "+r"(t), "+r"(p));
    return t[0] == one && t[1] == two && t[0]() + t[1]() == 3 && *p == &text[3] ? 0 : 1;
}
EOF
$CC $cstd $pie_cflags -c "$work/pointers.c" -o "$work/pointers-pie.o" || fail "the program with pointers did not compile with cflags_pie"
$CC "$work/pointers-pie.o" $libs_pie -o "$work/pointers-pie" || fail "the program with pointers did not build with libs_pie"
readelf -rW "$work/pointers-pie" | grep -Eq 'R_(X86_64|AARCH64)_RELATIVE|^Relocation section .\.relr\.dyn' ||
    fail "the program with pointers has no relative relocation"
check_pie_file "$work/pointers-pie"
"$work/pointers-pie" || fail "the program with pointers, linked with libs_pie, exited with status $?"
echo "ok: the program with pointers holds the addresses of its run"

# libs_pie's -e enters at _start_pie whatever script follows them: a
# script of a program's own, lightc-pie.ld as one written for an earlier
# lightc would be, with ENTRY(_start) and no ASSERT of _start_pie, still
# makes a program that enters at _start_pie and is relocated.
sed -e 's/^ENTRY(_start_pie)$/ENTRY(_start)/' -e '/^ASSERT(DEFINED(_start_pie),$/,/")$/d' "$pie_script" > "$work/own-pie.ld"
grep -q '^ENTRY(_start)$' "$work/own-pie.ld" && ! grep -q 'DEFINED(_start_pie)' "$work/own-pie.ld" ||
    fail "the copy of lightc-pie.ld still enters at _start_pie or checks for it"
own_libs_pie=$(printf '%s\n' $libs_pie | sed "s|^-T$pie_script\$|-T$work/own-pie.ld|")
$CC "$work/pointers-pie.o" $own_libs_pie -o "$work/pointers-own" || fail "the program with pointers did not link with libs_pie and a script of its own"
check_pie_file "$work/pointers-own"
"$work/pointers-own" || fail "the program with pointers, linked with a script of its own, exited with status $?"
echo "ok: libs_pie with a script of a program's own that enters at _start make a program that enters at _start_pie"

# No link makes a static PIE that would enter at _start, unrelocated, with
# lightc's scripts: one with lightc.ld or lightc-tiny.ld fails with the
# script's message, and so does one against a liblightc.a that has no
# start_pie.o, with either PIE script. A static executable that enters at
# _start_pie fails to link, naming _DYNAMIC, which only a PIE defines.
for nopie_script in lightc.ld lightc-tiny.ld; do
    pie_twin=${nopie_script%.ld}-pie.ld
    if $CC "$work/pointers-pie.o" -static-pie -nostdlib -nostartfiles -L"$prefix/lib" -T"$prefix/lib/lightc/$nopie_script" -llightc \
        -o "$work/pie-$nopie_script" 2> "$work/pie-$nopie_script.log"; then
        fail "a static PIE linked with $nopie_script"
    fi
    grep -q "lightc: $nopie_script links a static executable; a static PIE links with $pie_twin" "$work/pie-$nopie_script.log" || {
        cat "$work/pie-$nopie_script.log" >&2
        fail "a static PIE's link with $nopie_script failed without the script's message"
    }
done
cp "$lib" "$work/no-start-pie.a"
"${AR:-ar}" d "$work/no-start-pie.a" start_pie.o || fail "the installed liblightc.a has no start_pie.o"
for pie_libs in "$libs_pie" "$tiny_libs_pie"; do
    no_start_libs=$(printf '%s\n' $pie_libs | sed "s|^-llightc\$|$work/no-start-pie.a|")
    if $CC "$work/pointers-pie.o" $no_start_libs -o "$work/pie-no-start" 2> "$work/pie-no-start.log"; then
        fail "a static PIE linked against a liblightc.a with no start_pie.o"
    fi
    grep -q "lightc: a static PIE enters at _start_pie" "$work/pie-no-start.log" || {
        cat "$work/pie-no-start.log" >&2
        fail "a static PIE's link against a liblightc.a with no start_pie.o failed without the script's message"
    }
done
if $CC "$work/pointers-pie.o" $libs_nopie -Wl,-e,_start_pie -o "$work/nopie-start-pie" 2> "$work/nopie-start-pie.log"; then
    fail "a static executable that enters at _start_pie linked"
fi
grep -q "_DYNAMIC" "$work/nopie-start-pie.log" || {
    cat "$work/nopie-start-pie.log" >&2
    fail "the link of a static executable that enters at _start_pie failed without naming _DYNAMIC"
}
echo "ok: a static PIE does not link with lightc.ld or lightc-tiny.ld, nor without start_pie.o, and a static executable does not enter at _start_pie"

# Two runs of hello load at different bases. A tracer runs hello under
# PTRACE_TRACEME, which stops it after the exec, before its first
# instruction, reads AT_ENTRY from its /proc/<pid>/auxv, kills it and
# prints the entry point in hex.
cat > "$work/entry.c" << 'EOF'
#include <lightc/print.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>

#if defined(__x86_64__)
#define ENTRY_SYS_PTRACE 101
#else
#define ENTRY_SYS_PTRACE 117
#endif
#define ENTRY_PTRACE_TRACEME 0
#define ENTRY_AT_ENTRY 9

int main(int argc, char **argv, char **envp) {
    if (argc < 2) return 2;
    lc_sysret pid = lc_kernel_fork();
    if (pid < 0) return 3;
    if (pid == 0) {
        if (lc_syscall4(ENTRY_SYS_PTRACE, ENTRY_PTRACE_TRACEME, 0, 0, 0) != 0) lc_kernel_exit(4);
        (void)lc_syscall3(SYS_execve, (int64_t)argv[1], (int64_t)(argv + 1), (int64_t)envp);
        lc_kernel_exit(5);
    }
    int32_t status = 0;
    if (lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid) return 6;
    if ((status & 0xffff) != ((LC_SIGTRAP << 8) | 0x7f)) return 7;   /* stopped by SIGTRAP */
    char path[40] = "/proc/";
    int32_t at = 6, digits = 0;
    char reversed[20];
    for (int64_t n = pid; n > 0; n /= 10) reversed[digits++] = (char)('0' + n % 10);
    while (digits > 0) path[at++] = reversed[--digits];
    for (const char *s = "/auxv"; *s != '\0'; s++) path[at++] = *s;
    path[at] = '\0';
    uint64_t auxv[128] = {0};
    lc_sysret fd = lc_kernel_open_file(path, 0, 0);
    lc_sysret got = fd < 0 ? -1 : lc_kernel_read_bytes((int32_t)fd, auxv, sizeof auxv);
    (void)lc_kernel_send_signal((int32_t)pid, LC_SIGKILL);
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    for (lc_sysret i = 0; i + 1 < got / 8; i += 2) {
        if (auxv[i] == ENTRY_AT_ENTRY) {
            lc_print_hex(1, auxv[i + 1]);
            lc_print_newline(1);
            return 0;
        }
    }
    return 8;
}
EOF
$CC $cstd $cflags "$work/entry.c" $libs -o "$work/entry" || fail "the tracer did not build"
first=$("$work/entry" "$work/hello-pie") || fail "the tracer could not read hello's entry point (status $?)"
second=$("$work/entry" "$work/hello-pie") || fail "the tracer could not read hello's entry point (status $?)"
link_entry=$(readelf -hW "$work/hello-pie" | awk '$1 == "Entry" { print $4 }')
echo "hello's entry point: $link_entry in the file, $first and $second in two runs"
[ "$first" != "$second" ] || fail "two runs of the static PIE hello loaded at the same base"
[ "$((first))" -ne "$((link_entry))" ] || fail "the static PIE hello ran at the addresses of its file"
echo "ok: two runs of the static PIE hello load at different bases"

# Its relocation makes no system call: under the seccomp filter of execve,
# write and exit_group, as above, the program with pointers, which has
# relocations to apply where hello may have none (x86_64's ld turns its
# GOT loads into direct references), exits 0.
status=0
"$work/only" "$work/pointers-pie" || status=$?
case $status in
    0) ;;
    159) fail "the static PIE with pointers made a system call other than write and exit_group, which killed it with SIGSYS" ;;
    *) fail "the static PIE with pointers under a filter of execve, write and exit_group ended with status $status" ;;
esac
echo "ok: the static PIE with pointers applies its relocations with no system call but exit_group"

# --- The intrinsics headers under -nostdinc, with lightc's <mm_malloc.h> ---

# GCC's <xmmintrin.h>, which <immintrin.h> includes, includes <mm_malloc.h>,
# and GCC's includes the C library's <stdlib.h>. lightc installs its own
# mm_malloc.h, which includes nothing, in the compat directory, and the
# Cflags pass that with -I, which compilers search before any -isystem
# directory, so it is found first whether the program puts the Cflags before
# or after -isystem $(cc -print-file-name=include); include/compat/mm_malloc.h
# says more. <cpuid.h> and <arm_neon.h> reach no C library header under
# -ffreestanding, which the Cflags give: without it GCC's <stdint.h>, which
# <arm_neon.h> includes, includes the C library's.
compatdir=$(pkg-config --define-variable=prefix="$prefix" --variable=compatdir lightc)
[ -f "$compatdir/mm_malloc.h" ] || fail "ninja install put no mm_malloc.h in the compat directory, '$compatdir'"
case " $cflags " in
    *" -I$compatdir "*) ;;
    *) fail "the Cflags do not pass the compat directory $compatdir with -I" ;;
esac
# Not where a compiler would find it without lightc's flags.
[ ! -e "$prefix/include/mm_malloc.h" ] || fail "ninja install put a mm_malloc.h in $prefix/include"

if [ -z "${INTRINSICS_CC:-}" ]; then
    INTRINSICS_CC=$CC
    if [ "$CC" != clang ] && command -v clang >/dev/null 2>&1; then
        INTRINSICS_CC="$CC clang"
    fi
fi

cat > "$work/intrinsics.c" << 'EOF'
#include <lightc/cpu.h>

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>
#include <x86intrin.h>

/* An AVX2 and FMA kernel, compiled for those features alone and run only
 * where lc_cpu_features has them, as a program on lightc picks its kernels. */
__attribute__((target("avx2,fma")))
static void fma8(const float *a, const float *b, const float *c, float *out) {
    _mm256_storeu_ps(out, _mm256_fmadd_ps(_mm256_loadu_ps(a), _mm256_loadu_ps(b),
                                          _mm256_loadu_ps(c)));
}
#else
#include <arm_neon.h>
#endif

int main(int argc, char **argv, char **envp) {
    (void)argv; (void)envp;
    /* From argc, which is 1, so that the compiler folds none of it. */
    float in[8], out[8];
    for (int i = 0; i < 8; i++) in[i] = (float)(argc * (i + 1));
#if defined(__x86_64__)
    unsigned int eax, ebx, ecx, edx;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) || !(edx & bit_SSE2)) return 2;
    _mm_storeu_ps(out, _mm_add_ps(_mm_loadu_ps(in), _mm_set1_ps(0.5f)));
#else
    vst1q_f32(out, vaddq_f32(vld1q_f32(in), vdupq_n_f32(0.5f)));
#endif
    for (int i = 0; i < 4; i++)
        if (out[i] != (float)(i + 1) + 0.5f) return 3;
#if defined(__x86_64__)
    lc_cpu_feature_set cpu = lc_cpu_features();
    if ((cpu & LC_CPU_X86_AVX2) && (cpu & LC_CPU_X86_FMA)) {
        float twos[8], ones[8];
        for (int i = 0; i < 8; i++) {
            twos[i] = 2.0f;
            ones[i] = 1.0f;
        }
        fma8(in, twos, ones, out);
        for (int i = 0; i < 8; i++)
            if (out[i] != (float)(2 * (i + 1) + 1)) return 4;
    }
#endif
    return 0;
}
EOF

cat > "$work/mm_malloc.c" << 'EOF'
#if defined(__x86_64__)
#include <immintrin.h>
#endif
#include <mm_malloc.h>

void *get(void);
void *get(void) { return _mm_malloc(64, 32); }
void put(void *block);
void put(void *block) { _mm_free(block); }
EOF

for icc in $INTRINSICS_CC; do
    command -v "$icc" >/dev/null 2>&1 || fail "$icc, of INTRINSICS_CC, is not installed"
    if $icc -std=c23 -x c -E /dev/null >/dev/null 2>&1; then
        istd=-std=c23
    else
        istd=-std=c2x
    fi
    inc=$($icc -print-file-name=include)
    [ -d "$inc" ] || fail "$icc -print-file-name=include gives '$inc', not a directory"
    name=$(printf '%s' "$icc" | tr -c 'A-Za-z0-9_.-' _)
    for order in compiler-first lightc-first; do
        # $cflags and $libs are lists of words, as above.
        case $order in
            compiler-first) set -- -nostdinc -isystem "$inc" $cflags ;;
            lightc-first)   set -- $cflags -nostdinc -isystem "$inc" ;;
        esac
        how="$icc, -isystem of its include directory ${order%-first} first"
        exe="$work/intrinsics-$name-$order"
        $icc $istd -Wall -Wextra -Wpedantic -Werror "$@" "$work/intrinsics.c" $libs -o "$exe" 2> "$work/intrinsics.log" || {
            cat "$work/intrinsics.log" >&2
            fail "the intrinsics program did not build under -nostdinc ($how)"
        }
        status=0
        "$exe" || status=$?
        [ "$status" -eq 0 ] || fail "the intrinsics program exited with status $status ($how)"
        if $icc $istd "$@" -c "$work/mm_malloc.c" -o "$work/mm_malloc.o" 2> "$work/mm_malloc.log"; then
            fail "a call of _mm_malloc compiled ($how)"
        fi
        for message in "lightc has no _mm_malloc yet" "lightc has no _mm_free yet"; do
            grep -q "$message" "$work/mm_malloc.log" || {
                cat "$work/mm_malloc.log" >&2
                fail "a call of _mm_malloc or _mm_free failed to compile without the message '$message' ($how)"
            }
        done
    done
    echo "ok: $icc compiles the intrinsics headers under -nostdinc with lightc's mm_malloc.h in either order, the program runs, and _mm_malloc and _mm_free are refused"

    # With the Cflags alone, as a program that gives no -nostdinc builds:
    # every header that the program reaches must be under the compiler's
    # include directory or the install. -H prints each header opened, a
    # line of dots and its path; clang's -M would also list the C
    # library's <stdint.h>, which its own tests with __has_include_next
    # under -ffreestanding but does not include.
    $icc $istd $cflags -H -E "$work/intrinsics.c" -o /dev/null 2> "$work/intrinsics.h.log" ||
        fail "$icc -H did not list the headers of the intrinsics program"
    inc_real=$(readlink -f "$inc")
    prefix_real=$(readlink -f "$prefix")
    headers=0
    # The compiler's headers that are not intrinsics headers, by name, so
    # that the log shows what else each compiler's headers include.
    others=
    for dep in $(sed -n 's/^\.\.* //p' "$work/intrinsics.h.log"); do
        real=$(readlink -f "$dep")
        case $real in
            "$inc_real"/*)
                headers=$((headers + 1))
                case ${real##*/} in
                    *intrin.h|arm_*.h|cpuid.h|mm3dnow.h) ;;
                    *) others="$others ${real##*/}" ;;
                esac
                ;;
            "$prefix_real"/*) headers=$((headers + 1)) ;;
            *) fail "with the Cflags alone, $icc's intrinsics program reaches $dep, which is neither the compiler's nor lightc's" ;;
        esac
    done
    [ "$headers" -gt 0 ] || fail "$icc -H listed no header of the intrinsics program"
    others=$(printf '%s\n' $others | LC_ALL=C sort -u | tr '\n' ' ' | sed 's/ $//')
    echo "ok: with the Cflags alone, the $headers headers $icc's intrinsics program reaches are the compiler's and lightc's (of the compiler's, besides intrinsics headers: ${others:-none})"
done

echo "PASS: pkg-config consumer"
