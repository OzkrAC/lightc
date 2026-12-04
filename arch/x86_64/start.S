/*
 * lightc — _start for x86_64
 *
 * When the kernel loads an ELF, the stack looks like:
 *
 *   [top of stack]
 *   argc            <- %rsp
 *   argv[0]
 *   argv[1]
 *   ...
 *   argv[argc]      (NULL)
 *   envp[0]
 *   envp[1]
 *   ...
 *   envp[n]         (NULL)
 *   auxv[]          (ELF auxiliary vector)
 *
 * We run the startup hooks that the program links, extract argc, argv and
 * envp, and call main(argc, argv, envp). Then we run the lc_atexit
 * handlers, if the program links lifecycle.o, and call exit_group(retval),
 * which ends every thread in the process.
 *
 * The startup hooks. Before main, _start calls each of these that the
 * program links, in this order, with the stack as the kernel left it, at
 * argc, in %rdi:
 *
 *   lc_tcb_bootstrap_main       tcb.o: seeds the stack protector's
 *                               canary from AT_RANDOM, then points FS at
 *                               main's control block, lc_tcb_main, while
 *                               the process has one thread, so that every
 *                               read of the thread pointer finds a block,
 *                               and every read of %fs:0x28 the canary
 *                               (see src/tcb.h and src/tcb.c)
 *   lc_runtime_init             memory.o: keeps argc, argv, envp and the
 *                               auxiliary vector for the startup data
 *                               functions, and the page size of AT_PAGESZ
 *
 * Each is a weak reference, which takes no object out of liblightc.a: a
 * program that never allocates links no heap.o, and so no thread.o, and,
 * using no TLS key, scheduler or lightio loop either, and linking no
 * object with code built with the stack protector, no tcb.o, and makes
 * no arch_prctl before main, and one that also reads neither the
 * startup data nor the page size, and uses no arena and no
 * lc_allocate_pages, links no memory.o. The hook's address is then 0, and
 * _start skips the call. It is never 0 where the program needs the
 * hook: what a hook sets is read only by functions of the object that
 * defines it, or of an object that references it, the thread pointer by
 * those of the sources that include src/tcb.h, whose reference to the
 * hook links tcb.o, the canary by code built with the stack protector,
 * whose calls of __stack_chk_fail, which tcb.o defines, link it, and the
 * startup data by memory.c's, so a program that links any of them links
 * that object, and the hook with it, and the relocation of _start's
 * reference keeps the hook's section through --gc-sections. A hook stays
 * in the object whose state it sets up, for this to hold. The objects are
 * what count: a program that calls none of the functions of an object
 * that are built with the stack protector but links the object for
 * another links tcb.o and runs the hook all the same. The one exception
 * is a program that defines its own __stack_chk_fail, which then links
 * tcb.o only for another of its symbols: src/tcb.c says what that costs
 * and how to link it all the same.
 *
 * What comes later attaches here. A step that must run before every hook,
 * as a static PIE's relocation of itself does, runs before _start: a
 * static PIE enters at _start_pie (start_pie.S), which relocates the
 * program, the hooks' GOT entries among them, and goes on as _start, so
 * that a program that is not a PIE links none of it. A hook that needs the
 * thread pointer goes after lc_tcb_bootstrap_main, or is part of it, as
 * the stack protector's seed is. Nothing that runs before the seed may be
 * built with the stack protector, nor have a frame live across it: _start
 * here, _start_pie and its lc_start_relocate, and the hook with what it
 * calls, each built without it (src/tcb.c); every later hook may be. One
 * that reads the auxiliary vector walks it from the stack in %rdi.
 */

.section .text
.global _start
.type _start, @function

/* Call the weak hook `hook` with the initial stack in %rdi, or nothing when
 * the program does not link it. %rsp is still the kernel's, 16-byte
 * aligned, so the hook gets the alignment of a call. A hook clobbers the
 * caller-saved registers only; %rsp is preserved, so argc, argv and envp
 * are read correctly afterwards. */
.macro START_HOOK hook
    movq    \hook\()@GOTPCREL(%rip), %rax
    testq   %rax, %rax
    jz      .Lno_hook_\@
    movq    %rsp, %rdi
    call    *%rax
.Lno_hook_\@:
.endm

_start:
    /* Clear frame pointer for clean backtraces */
    xorl    %ebp, %ebp

    START_HOOK lc_tcb_bootstrap_main
    START_HOOK lc_runtime_init

    /* argc = *rsp */
    movq    (%rsp), %rdi

    /* argv = rsp + 8 */
    leaq    8(%rsp), %rsi

    /* envp = argv + (argc + 1) * 8 */
    leaq    8(%rsi, %rdi, 8), %rdx

    /* Align stack to 16 bytes (ABI requirement) */
    andq    $-16, %rsp

    call    main

    /* Returning from main is lc_exit(retval). retval, in %eax, is kept in
     * %ebx, which a call preserves. lc_lifecycle_on_main_return runs the
     * lc_atexit handlers and makes the exit_group itself. It is a weak
     * reference, which links no lifecycle.o: in a program that has none,
     * as it never calls lc_atexit or lc_exit, its GOT entry is 0 and we go
     * straight to the exit_group. %rsp is 16-byte aligned again after
     * main's return, as the call needs. */
    movl    %eax, %ebx
    movq    lc_lifecycle_on_main_return@GOTPCREL(%rip), %rax
    testq   %rax, %rax
    jz      1f
    movl    %ebx, %edi
    call    *%rax

    /* exit_group(retval). Not SYS_exit: that ends only this thread, so a
     * process with other threads would keep running. exit_group does not
     * return; hlt faults if it ever did. */
1:  movl    %ebx, %edi
    movl    $231, %eax      /* SYS_exit_group */
    syscall
    hlt

.size _start, . - _start

/* The startup hooks, in tcb.o and memory.o when the program links them. */
.weak lc_tcb_bootstrap_main
.weak lc_runtime_init

/* In lifecycle.o, when the program links it. */
.weak lc_lifecycle_on_main_return

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",@progbits
