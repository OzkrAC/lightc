/*
 * lightc — process clone trampoline for x86_64
 *
 * Safely creates a new process via the clone syscall, handling the
 * stack-switch pitfall: after clone, the child's %rsp points to the
 * new stack, so parent stack locals are inaccessible.  This trampoline
 * places fn, arg and the child hook on the child's stack before the
 * syscall, so the child loads them and calls them without touching the
 * parent frame.
 *
 * Called from C, by lc_kernel_clone in src/process.c, which picks the
 * flags, the TLS and the hook:
 *   lc_sysret lc_clone_start(int64_t flags, void *stack_top,
 *                            int (*fn)(void *), void *arg,
 *                            void *tls, void (*child_hook)(void));
 *
 * C calling convention (6 args, all in registers):
 *   rdi = flags
 *   rsi = stack_top
 *   rdx = fn
 *   rcx = arg
 *   r8  = tls          (used by the kernel only with CLONE_SETTLS)
 *   r9  = child_hook   (NULL for none)
 *
 * Returns:
 *   parent: child PID (positive) or -errno (negative)
 *   child:  never returns — calls child_hook() unless it is NULL, then
 *           fn(arg), then _exit_group with fn's result
 */

/*
 * The faultinject build, which configure's LC_FAULTINJECT selects, names
 * this lc_fault_raw_clone_start: src/fault.c then defines lc_clone_start
 * as a C function that checks the armed SYS_clone fault rules before it
 * calls this one.
 */
#ifdef LC_FAULTINJECT
#define lc_clone_start lc_fault_raw_clone_start
#endif

.section .text
.global lc_clone_start
.type lc_clone_start, @function

lc_clone_start:
    /* The child's stack, from its new %rsp: child_hook, fn, arg, and 8
     * bytes of padding, so that %rsp stays 16-byte aligned at its calls. */
    andq    $-16, %rsi          /* 16-byte align */
    movq    %rcx, -16(%rsi)     /* arg        at [stack_top - 16] */
    movq    %rdx, -24(%rsi)     /* fn         at [stack_top - 24] */
    movq    %r9, -32(%rsi)      /* child_hook at [stack_top - 32] */
    subq    $32, %rsi           /* child_stack = stack_top - 32 */

    /* clone syscall: clone(flags, child_stack, parent_tid, child_tid, tls)
     *   rax = SYS_clone (56)
     *   rdi = flags       (already set)
     *   rsi = child_stack (already set)
     *   rdx = parent_tid  → 0
     *   r10 = child_tid   → 0
     *   r8  = tls         (already set) */
    xorl    %edx, %edx
    xorl    %r10d, %r10d
    movl    $56, %eax
    syscall

    testq   %rax, %rax
    jz      .Lclone_child
    ret                          /* parent: return child PID or -errno */

.Lclone_child:
    xorl    %ebp, %ebp          /* clear frame pointer */
    movq    (%rsp), %rax        /* child_hook */
    testq   %rax, %rax
    jz      1f
    call    *%rax               /* child_hook(): it keeps [%rsp] to [%rsp + 23] */
1:
    movq    16(%rsp), %rdi      /* arg */
    call    *8(%rsp)            /* fn(arg) */

    /* _exit_group(retval) */
    movl    %eax, %edi
    movl    $231, %eax
    syscall
    hlt                         /* exit_group does not return */

.size lc_clone_start, . - lc_clone_start

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",@progbits
