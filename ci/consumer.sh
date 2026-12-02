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
#     of the call otherwise, as lightbox does, must see the macro through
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
#     each hook, the thread module's lc_thread_fork_child among them, and
#     the heap's TLS sentinel as a weak reference (nm type w),
#     and on aarch64, where _start needs no heap.o, the program's link map
#     must have neither heap.o nor thread.o. It must run and exit 0.
#   - a program that forks, clones and execs but never uses the lifecycle,
#     as lightbox does, must link no lifecycle.o, on every arch: process.o
#     must name the lifecycle's fork hook and the signals its shutdown
#     setup blocked as weak references (nm type w). lifecycle.o must name
#     the thread module's count of live threads as one too, so that on
#     aarch64 a program that uses lc_atexit, lc_lifecycle_shutdown_fd and
#     lc_exit_by_signal but no thread links no thread.o; it must run its
#     exit handler and end by the SIGTERM it reads from its fd.
#
# Usage, from a configured tree (the built programs are run, so CC must
# target this machine; it defaults to gcc):
#   ./configure release && sh ci/consumer.sh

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

# --- hello: static EXEC, no INTERP, passes ci/elfcheck.sh, exits 0 ---

# ci/elfcheck.sh checks the program headers: GNU_STACK, TLS, RWX and the
# pages of the segments. It checks a PIE as it checks an EXEC, so the ELF
# type and the INTERP header, which mark a binary built some other way
# than lightc.pc says, are checked here.
check_hello() {
    exe=$1
    elf_type=$(readelf -h "$exe" | awk '$1 == "Type:" { print $2 }')
    [ "$elf_type" = EXEC ] || fail "$exe: ELF type is ${elf_type:-unknown}, want EXEC"
    if readelf -lW "$exe" | grep -q '^ *INTERP '; then
        fail "$exe has a PT_INTERP header"
    fi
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

# The copy stands for lightbox's own: the branch is taken by the macro, so
# a lightc without lc_socket_open would build the copy instead.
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
# On x86_64 _start links heap.o into every program, so there the map
# cannot show what process.o refers to: the check below of its symbols,
# which runs on every arch, does.
case "$($CC -dumpmachine)" in
    aarch64*)
        if [ -n "$(member heap.o)$(member thread.o)" ]; then
            cat "$work/forker.members" >&2
            fail "a program that forks and clones but never allocates links heap.o or thread.o"
        fi
        echo "ok: a program that forks and clones but never allocates links neither heap.o nor thread.o"
        ;;
esac
# process.o names the heap's fork hooks and its TLS sentinel as weak
# references (nm type w), which pull in no heap.o; a strong one (U) would.
# The same for the thread module's fork hook, which would pull in thread.o.
nm_tool=${NM:-$($CC -print-prog-name=nm)}
"$nm_tool" "$lib" > "$work/lib.nm" 2>/dev/null || fail "$nm_tool cannot read $lib"
for hook in lc_heap_fork_prepare lc_heap_fork_parent lc_heap_fork_child lc_heap_tls_sentinel lc_thread_fork_child; do
    type=$(awk -v hook="$hook" '/^process\.o:$/ { on = 1; next }
                                /^[^ ].*:$/ { on = 0 }
                                on && $NF == hook { print $(NF - 1) }' "$work/lib.nm")
    [ "$type" = w ] || fail "process.o refers to $hook as '${type:-nothing}', not as a weak reference (w)"
done
echo "ok: process.o refers to the fork hooks of the heap and the thread module, and the heap's TLS sentinel, by weak references"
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
# On x86_64 _start links heap.o, and heap.o thread.o for its spinlocks, in
# every program: there the check of lifecycle.o's weak reference above
# stands for this one.
case "$($CC -dumpmachine)" in
    aarch64*)
        if has_member "$work/stopper.members" thread.o; then
            cat "$work/stopper.members" >&2
            fail "a program that uses the lifecycle but no thread links thread.o"
        fi
        echo "ok: a program that uses lc_atexit, lc_lifecycle_shutdown_fd and lc_exit_by_signal links no thread.o"
        ;;
esac
status=0
out=$("$work/stopper") || status=$?
[ "$status" -eq 143 ] || fail "the program that reads its shutdown fd ended with status $status, not 143 (SIGTERM)"
[ "$out" = handled ] || fail "the program that reads its shutdown fd printed '$out', not its exit handler's 'handled'"
echo "ok: it runs its exit handler and ends by the SIGTERM it read"

echo "PASS: pkg-config consumer"
