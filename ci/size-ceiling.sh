#!/bin/sh
# lightc — the size ceiling of tiny hello
#
# Usage: sh ci/size-ceiling.sh [FILE]
#
# Fails when FILE, build/hello by default, is larger than 2048 bytes. FILE
# is the hello-world example of a tiny build, examples/hello.c built by
# ./configure tiny, whose main has an array, so that it links the stack
# protector's setup, tcb.o, as most programs do.
#
# The ceiling is not a tight budget: in 0.2.1 hello is about 1 KB on both
# arches, and a change may add tens or hundreds of bytes to the startup
# without a word here. What it catches is code that every program then
# links for nothing, as the heap (hello is 6376 bytes when it must link
# lc_heap_allocate) or the threads (4560 bytes with lc_thread_create) did
# before --gc-sections and the weak startup hooks: in 0.2.0-rc3, hello was
# 4640 bytes on x86_64. A change that must raise the ceiling says why in
# its commit.
#
# CI runs it after it reports hello's size, in the x86_64 gcc 13 tiny and
# x86_64 gcc 14 tiny jobs and in the aarch64 cross job. Under GitHub Actions
# (GITHUB_ACTIONS=true) its verdict is also an annotation of the job.
set -u
file=${1:-build/hello}
ceiling=2048

say() {
    echo "$2"
    if [ "${GITHUB_ACTIONS:-}" = true ]; then
        echo "::$1 title=Tiny hello ceiling::$2"
    fi
}

if [ ! -f "$file" ]; then
    say error "no $file to measure"
    exit 1
fi
size=$(wc -c < "$file" | tr -d ' ')
if [ "$size" -gt "$ceiling" ]; then
    say error "$file is $size bytes, $((size - ceiling)) over the ceiling of $ceiling in ci/size-ceiling.sh"
    exit 1
fi
say notice "$file is $size bytes, within the ceiling of $ceiling"
exit 0
