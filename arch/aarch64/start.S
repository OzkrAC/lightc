/*
 * lightc — _start for aarch64
 *
 * Same stack layout as x86_64:
 *   sp -> argc, argv[0], ..., argv[argc]=NULL, envp[0], ..., envp[n]=NULL, auxv[]
 *
 * The startup hooks are those of arch/x86_64/start.S, which says what each
 * does, why each is a weak reference and why it is never 0 where the
 * program needs it, and where what comes later attaches. Each gets the
 * stack as the kernel left it, at argc, in x0. lc_heap_bootstrap_main_tls
 * has nothing to do here yet: TPIDR_EL0 starts at 0, which the heap's read
 * of it takes for a thread with no heap state, so it never faults. It is
 * called so that both arches start the same way, and a main thread's setup
 * of the thread pointer has its place on both.
 */

.section .text
.global _start
.type _start, %function

/* Call the weak hook `hook` with the initial stack in x0, or nothing when
 * the program does not link it. sp is still the kernel's, 16-byte aligned,
 * and the call preserves it, so argc, argv and envp are read correctly
 * afterwards. A hook clobbers the caller-saved registers and x30 only. */
.macro START_HOOK hook
    adrp    x1, :got:\hook
    ldr     x1, [x1, :got_lo12:\hook]
    cbz     x1, .Lno_hook_\@
    mov     x0, sp
    blr     x1
.Lno_hook_\@:
.endm

_start:
    /* Clear frame pointer */
    mov     x29, #0
    mov     x30, #0

    START_HOOK lc_heap_bootstrap_main_tls
    START_HOOK lc_runtime_init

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

/* The startup hooks, in heap.o and memory.o when the program links them. */
.weak lc_heap_bootstrap_main_tls
.weak lc_runtime_init

/* In lifecycle.o, when the program links it. */
.weak lc_lifecycle_on_main_return

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",%progbits
