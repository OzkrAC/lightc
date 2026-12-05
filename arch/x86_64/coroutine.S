/*
 * lightc — coroutine context switch for x86_64
 *
 * void lc_coroutine_switch(lc_coroutine_context *save, lc_coroutine_context *restore);
 *
 * Saves callee-saved registers (System V AMD64 ABI) into *save,
 * restores them from *restore, and returns to the restored context.
 *
 * Callee-saved registers:
 *   rbx, rbp, r12, r13, r14, r15, rsp
 *
 * The ABI also makes the FP control state callee-saved: MXCSR's control
 * bits (rounding, flush-to-zero, denormals-are-zero, the exception masks)
 * and the x87 control word. So each context keeps its own: a coroutine
 * that changes its rounding mode changes no other's. They are not in the
 * context, whose layout is public. The switch pushes them onto the stack
 * it leaves, so that the saved rsp points at them, and pops them off the
 * stack it enters; lc_coroutine_context_init (src/coroutine.c) puts a new
 * context's there, its creator's. The 8 bytes at a saved rsp:
 *   offset  0: MXCSR
 *   offset  4: x87 control word
 *   offset  6: unused
 * The exception flags, MXCSR's bits 0-5 and the x87 status word, are not
 * preserved across a call, so they stay the thread's: the switch loads the
 * control bits of the context it enters beside the flags MXCSR has when it
 * is called. It writes each register only when its control bits differ,
 * so a switch between contexts in the same mode loads neither. No SSE
 * register is saved, as the ABI makes none callee-saved.
 *
 * Arguments (C calling convention):
 *   rdi = pointer to save context
 *   rsi = pointer to restore context
 *
 * Layout of lc_coroutine_context (7 x uint64_t = 56 bytes):
 *   offset  0: rbx
 *   offset  8: rbp
 *   offset 16: r12
 *   offset 24: r13
 *   offset 32: r14
 *   offset 40: r15
 *   offset 48: rsp
 */

.section .text
.global lc_coroutine_switch
.type lc_coroutine_switch, @function

lc_coroutine_switch:
    /* Push the FP control state of the context we leave, which is the
     * thread's now: keep MXCSR in eax and the x87 control word in ecx */
    subq    $8, %rsp
    stmxcsr (%rsp)
    fnstcw  4(%rsp)
    movl    (%rsp), %eax
    movzwl  4(%rsp), %ecx

    /* Save callee-saved registers into save context */
    movq    %rbx,  0(%rdi)
    movq    %rbp,  8(%rdi)
    movq    %r12, 16(%rdi)
    movq    %r13, 24(%rdi)
    movq    %r14, 32(%rdi)
    movq    %r15, 40(%rdi)
    movq    %rsp, 48(%rdi)

    /* Restore callee-saved registers from restore context */
    movq     0(%rsi), %rbx
    movq     8(%rsi), %rbp
    movq    16(%rsi), %r12
    movq    24(%rsi), %r13
    movq    32(%rsi), %r14
    movq    40(%rsi), %r15
    movq    48(%rsi), %rsp

    /* Pop the FP control state of the context we enter. edx gets the
     * control bits of MXCSR that differ from the thread's, and then, when
     * some do, the entered context's control bits with the thread's flags. */
    movl    (%rsp), %edx
    xorl    %eax, %edx
    andl    $-64, %edx
    jz      1f
    xorl    %eax, %edx
    movl    %edx, (%rsp)
    ldmxcsr (%rsp)
1:  cmpw    4(%rsp), %cx
    je      2f
    fldcw   4(%rsp)
2:  addq    $8, %rsp

    /* Return to wherever the restored rsp's return address points */
    ret

.size lc_coroutine_switch, . - lc_coroutine_switch

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",@progbits
