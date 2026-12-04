/*
 * mm_malloc.h: lightc's own <mm_malloc.h>, which stands in for the
 * compiler's.
 *
 * GCC's <xmmintrin.h>, and with it <immintrin.h> and <x86intrin.h>,
 * includes <mm_malloc.h>, and GCC's writes _mm_malloc and _mm_free on the C
 * library's malloc, posix_memalign and free, so it includes <stdlib.h>:
 * under -nostdinc that fails, and without -nostdinc a program on lightc
 * compiles glibc's headers. clang's <xmmintrin.h> includes its own only
 * when __STDC_HOSTED__, which -ffreestanding makes 0, but a program may
 * include <mm_malloc.h> itself. This one includes nothing.
 *
 * ninja install puts it in include/lightc/compat/, which lightc.pc's Cflags
 * pass with -I, so only a program built with them finds it. The compilers
 * search every -I directory before any -isystem one, so it is found before
 * the compiler's own in either order of the flags, as in
 *
 *     cc -nostdinc -isystem $(cc -print-file-name=include) \
 *        $(pkg-config --cflags lightc) ...
 *
 * and the pragma below makes it a system header, as the compiler's is, so
 * that the program's warnings do not reach the reserved names it uses. It
 * takes GCC's and clang's include guards for its own: after it, the
 * compiler's <mm_malloc.h> adds nothing, and after the compiler's, it adds
 * nothing.
 *
 * lightc's heap has no aligned allocation yet, so _mm_malloc and _mm_free
 * are declared unavailable: a program that names either fails to compile,
 * with the message below, where GCC's header would have called the C
 * library. They are to be defined on the heap's aligned allocation once
 * lightc has it. Until then, lc_arena_allocate_aligned of <lightc/memory.h>
 * gives memory at any power-of-two alignment.
 */
#pragma GCC system_header

#ifndef _MM_MALLOC_H_INCLUDED
#define _MM_MALLOC_H_INCLUDED
#ifndef __MM_MALLOC_H
#define __MM_MALLOC_H

/* Allocate `__size` bytes aligned to `__alignment`: not in lightc yet, so a
 * program that calls it, or takes its address, does not compile. */
extern void *_mm_malloc(__SIZE_TYPE__ __size, __SIZE_TYPE__ __alignment)
    __attribute__((__unavailable__("lightc has no _mm_malloc yet: take aligned memory from lc_arena_allocate_aligned of <lightc/memory.h>")));

/* Free a block of _mm_malloc: not in lightc yet, as _mm_malloc is not. */
extern void _mm_free(void *__ptr)
    __attribute__((__unavailable__("lightc has no _mm_free yet, as it has no _mm_malloc")));

#endif /* __MM_MALLOC_H */
#endif /* _MM_MALLOC_H_INCLUDED */
