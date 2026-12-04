/*
 * lightc — the entry point of a static PIE, for x86_64
 *
 * A static PIE (configure's --pie, lightc.pc's libs_pie, the linker
 * scripts lightc-pie.ld and lightc-tiny-pie.ld) enters here, at
 * _start_pie, not at _start. The kernel maps it at a random base and
 * relocates nothing: every word that holds an address of the program,
 * the GOT entries of _start's hooks among them, still holds the address
 * the link gave it, from 0. _start_pie calls lc_start_relocate
 * (src/reloc.c), which applies the program's relative relocations, and
 * then goes on as _start (start.S), with the stack as the kernel left it.
 *
 * Only a static PIE links this file. The PIE scripts' ENTRY(_start_pie)
 * and libs_pie's -e _start_pie take it out of liblightc.a, and its
 * references take reloc.o and start.o with it. A program that is not a
 * PIE names no _start_pie, so it links none of it, and its _start is the
 * same as where lightc made no PIEs.
 *
 * Every reference here is strong, so that a link that enters here makes
 * no program that runs unrelocated: one with no lc_start_relocate fails,
 * naming it, and so does one that is not a PIE, naming _DYNAMIC, which
 * only the link of a PIE defines. The PIE scripts' ASSERT fails a link
 * that has no _start_pie, and lightc.ld's and lightc-tiny.ld's ASSERT one
 * of a PIE with those scripts, which enter at _start. A link that enters
 * at _start and has no -e _start_pie, by a script of the program's own or
 * by the linker's built-in one, as with no -T at all, is the one these
 * cannot see: lightc-pie.ld lists what a script of the program's own
 * holds.
 *
 * lc_start_relocate gets the stack in %rdi, from which it reads the
 * auxiliary vector, and the address the dynamic section has now in %rsi.
 * Both are computed from %rsp and %rip, and the call and the jump are PC
 * relative, so nothing here reads a word that needs relocating. %rsp is
 * the kernel's, 16-byte aligned, so lc_start_relocate gets the alignment
 * of a call, and it preserves %rsp, from which _start reads argc.
 */

.section .text.lightc_start_pie,"ax",@progbits
.global _start_pie
.type _start_pie, @function

_start_pie:
    /* The end of the frame chain, as in _start */
    xorl    %ebp, %ebp
    movq    %rsp, %rdi
    leaq    _DYNAMIC(%rip), %rsi
    call    lc_start_relocate
    jmp     _start

.size _start_pie, . - _start_pie

/* The dynamic section, which the link of a PIE defines. Hidden, so that the
 * link resolves the PC-relative reference itself. */
.hidden _DYNAMIC

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",@progbits
