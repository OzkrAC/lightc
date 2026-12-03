#!/bin/sh
# lightc — pkg-config consumer check
#
# Installs the configured build into a temporary DESTDIR and builds programs
# the way an outside project would, with only the flags from the installed
# lightc.pc:
#
#   - examples/hello.c, built in one step and with separate compile and link
#     steps, must be a static EXEC with no INTERP, must pass ci/elfcheck.sh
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
#     with the installed headers must load and run;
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
#     nor tcb.o. It must run and exit 0.
#   - a program that forks, clones and execs but never uses the lifecycle
#     must link no lifecycle.o, on every arch: process.o must name the
#     lifecycle's fork hook and the signals its shutdown setup blocked as
#     weak references (nm type w). lifecycle.o must name the thread
#     module's count of live threads as one too, so that a program that
#     uses lc_atexit, lc_lifecycle_shutdown_fd and lc_exit_by_signal but
#     no thread links no thread.o; it must run its exit handler and end by
#     the SIGTERM it reads from its fd.
#   - --gc-sections, which Libs pass: hello's link map must hold no
#     heap.o, thread.o, tcb.o or memory.o of liblightc.a, and hello keep nothing
#     of thread_asm.o, as _start reaches the heap's and the startup data's
#     setup through weak references; hello must run under a seccomp filter
#     that kills it on any system call but execve, write and exit_group,
#     keep its .lightc_abi, and fail to link against the other minor
#     version's liblightc.a with lightc-tiny.ld too; a program with a
#     thread_local variable that nothing refers to must still fail to link
#     with the linker script's message; one that reaches each function of
#     the library's assembly objects must define each and run;
#     tests/test_start.c, built as the suite that reads the startup data
#     and never allocates and as the one that allocates, must pass, the
#     first linking memory.o and no heap.o, thread.o or tcb.o, the second
#     heap.o and tcb.o; and in each program built here, nm must show each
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
    elf_type=$(readelf -h "$exe" | awk '$1 == "Type:" { print $2 }')
    [ "$elf_type" = EXEC ] || fail "$exe: ELF type is ${elf_type:-unknown}, want EXEC"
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
if [ -n "$(member heap.o)$(member thread.o)$(member tcb.o)" ]; then
    cat "$work/forker.members" >&2
    fail "a program that forks and clones but never allocates links heap.o, thread.o or tcb.o"
fi
echo "ok: a program that forks and clones but never allocates links neither heap.o nor thread.o nor tcb.o"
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

$CC $cflags examples/hello.c $libs -Wl,-Map,"$work/hello.map" -o "$work/hello-map" ||
    fail "hello did not build with a link map"
link_members "$work/hello.map" > "$work/hello.members"
for object in heap.o thread.o tcb.o memory.o; do
    if has_member "$work/hello.members" "$object"; then
        cat "$work/hello.members" >&2
        fail "hello links $object"
    fi
done
[ -z "$(kept_of thread_asm.o "$work/hello-map")" ] || fail "hello keeps $(kept_of thread_asm.o "$work/hello-map") of thread_asm.o"
echo "ok: hello links no heap.o, thread.o, tcb.o or memory.o and keeps nothing of thread_asm.o; its members:" \
    $(sed 's/^[^(]*(\([^)]*\)).*/\1/' "$work/hello.members")

# Nor does hello make a system call before main, as the heap's setup did
# (arch_prctl, on x86_64): under a seccomp filter that allows the execve
# that starts it, write and exit_group, and kills the process on any other
# call, it must print and exit 0.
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
 * by the offsets of struct seccomp_data: nr at 0, arch at 4. */
int main(int argc, char **argv, char **envp) {
    if (argc < 2) return 2;
    static const only_insn filter[] = {
        { ONLY_LD_W_ABS, 0, 0, 4 },
        { ONLY_JEQ_K, 1, 0, ONLY_AUDIT_ARCH },
        { ONLY_RET_K, 0, 0, ONLY_RET_KILL_PROCESS },
        { ONLY_LD_W_ABS, 0, 0, 0 },
        { ONLY_JEQ_K, 3, 0, SYS_execve },
        { ONLY_JEQ_K, 2, 0, SYS_write },
        { ONLY_JEQ_K, 1, 0, SYS_exit_group },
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
status=0
out=$("$work/only" "$work/hello-map") || status=$?
case $status in
    0) ;;
    3|4) fail "the seccomp launcher could not install its filter (status $status)" ;;
    159) fail "hello made a system call other than write and exit_group, which killed it with SIGSYS" ;;
    *) fail "hello under a filter of execve, write and exit_group ended with status $status" ;;
esac
case $out in
    "hello from lightc"*) ;;
    *) fail "hello under a filter of execve, write and exit_group printed '$out'" ;;
esac
echo "ok: hello makes no system call but write and exit_group"

# What a program needs and nothing refers to, which the linker scripts
# KEEP. The build ID check_hello checks above. The references to the ABI
# tag: hello keeps its .lightc_abi, and fails to link against the library
# of another minor version with lightc-tiny.ld too, as with lightc.ld
# above; with its own library it links and runs.
readelf -SW "$work/hello-map" | grep -q ' \.lightc_abi ' ||
    fail "hello, linked with Libs, has no .lightc_abi section"
tiny=$(pkg-config --define-variable=prefix="$prefix" --variable=ldscript_tiny lightc)
[ -f "$tiny" ] || fail "lightc.pc's ldscript_tiny, '$tiny', is no file"
tiny_libs=$(printf '%s\n' $libs | sed "s|^-T.*/lightc\.ld\$|-T$tiny|")
tiny_other_libs=$(printf '%s\n' $other_libs | sed "s|^-T.*/lightc\.ld\$|-T$tiny|")
case " $(echo $tiny_libs) " in
    *" -T$tiny "*) ;;
    *) fail "the Libs name no -T with lightc.ld to swap for $tiny" ;;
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
# and no heap.o, thread.o or tcb.o, and keeps nothing of thread_asm.o (see
# hello above); the second heap.o, and tcb.o, whose lc_tcb_bootstrap_main
# _start called, and memory.o.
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
            for object in heap.o thread.o tcb.o; do
                if has_member "$exe.members" "$object"; then
                    cat "$exe.members" >&2
                    fail "test_start_data, which never allocates, links $object"
                fi
            done
            [ -z "$(kept_of thread_asm.o "$exe")" ] || fail "test_start_data, which never allocates, keeps code of thread_asm.o"
            ;;
        heap)
            has_member "$exe.members" heap.o || fail "test_start_heap links no heap.o"
            has_member "$exe.members" tcb.o || fail "test_start_heap links no tcb.o"
            ;;
    esac
done
echo "ok: test_start_data passes with memory.o and no heap.o or tcb.o, and test_start_heap with heap.o and tcb.o"

# Each startup hook is a weak reference of _start, which is 0 where the
# program does not link the hook's object: then nothing the hook sets up
# may be read. Only the hook's own object reads it, or, for the thread
# pointer, which lc_tcb_bootstrap_main sets, an object whose source
# includes src/tcb.h and so refers to the hook: heap.o, thread.o,
# coroutine.o and lightio.o. Wherever nm shows a symbol of such an object
# in a program, it must show the hook defined too. The objects' global
# symbols come from the installed library.
for object in heap thread tcb coroutine lightio memory; do
    object_symbols $object.o > "$work/$object.syms"
    [ -s "$work/$object.syms" ] || fail "the installed $object.o defines no symbol"
done
hook_programs=0
for exe in "$work/hello-map" "$work/forker" "$work/execer" "$work/stopper" "$work/asm" \
           "$work/test_start_data" "$work/test_start_heap" "$work/host" "$work/arena"; do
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
