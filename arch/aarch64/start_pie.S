/*
 * lightc — the entry point of a static PIE, for aarch64
 *
 * That of arch/x86_64/start_pie.S, which says why a static PIE enters
 * here, why only a static PIE links this file and why each reference is
 * strong: _start_pie calls lc_start_relocate (src/reloc.c) with the stack
 * as the kernel left it in x0 and the address the dynamic section has now
 * in x1, both computed from sp and the PC, then goes on as _start
 * (start.S). sp is the kernel's, 16-byte aligned, and lc_start_relocate
 * preserves it, so _start reads argc from it.
 */

.section .text.lightc_start_pie,"ax",%progbits
.balign 4
.global _start_pie
.type _start_pie, %function

_start_pie:
    /* The end of the frame chain, as in _start */
    mov     x29, #0
    mov     x30, #0
    mov     x0, sp
    adrp    x1, _DYNAMIC
    add     x1, x1, :lo12:_DYNAMIC
    bl      lc_start_relocate
    b       _start

.size _start_pie, . - _start_pie

/* The dynamic section, which the link of a PIE defines. Hidden, so that the
 * link resolves the PC-relative reference itself. */
.hidden _DYNAMIC

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",%progbits
