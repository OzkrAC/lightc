/*
 * lightc — _start for aarch64
 *
 * Same stack layout as x86_64:
 *   sp -> argc, argv[0], ..., argv[argc]=NULL, envp[0], ..., envp[n]=NULL, auxv[]
 */

.section .text
.global _start
.type _start, %function

_start:
    /* Clear frame pointer */
    mov     x29, #0
    mov     x30, #0

    /* Capture the kernel's real page size (AT_PAGESZ) from the auxv while the
     * initial stack is still intact. sp points at argc; the call preserves sp,
     * so the argument setup below is unaffected. */
    mov     x0, sp
    bl      lc_runtime_init

    /* argc = *sp */
    ldr     x0, [sp]

    /* argv = sp + 8 */
    add     x1, sp, #8

    /* envp = argv + (argc + 1) * 8 */
    add     x2, x0, #1
    lsl     x2, x2, #3
    add     x2, x1, x2

    bl      main

    /* Returning from main is lc_exit(retval). retval, in w0, is kept in
     * w19, which a call preserves. lc_lifecycle_on_main_return runs the
     * lc_atexit handlers and makes the exit_group itself. It is a weak
     * reference, which links no lifecycle.o: in a program that has none,
     * as it never calls lc_atexit or lc_exit, its GOT entry is 0 and we go
     * straight to the exit_group. sp is still 16-byte aligned, as the
     * kernel gave it. */
    mov     w19, w0
    adrp    x1, :got:lc_lifecycle_on_main_return
    ldr     x1, [x1, :got_lo12:lc_lifecycle_on_main_return]
    cbz     x1, 1f
    blr     x1

    /* exit_group(retval). Not SYS_exit: that ends only this thread, so a
     * process with other threads would keep running. exit_group does not
     * return; brk traps if it ever did. */
1:  mov     w0, w19
    mov     x8, #94        /* SYS_exit_group */
    svc     #0
    brk     #0

.size _start, . - _start

/* In lifecycle.o, when the program links it. */
.weak lc_lifecycle_on_main_return

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",%progbits
