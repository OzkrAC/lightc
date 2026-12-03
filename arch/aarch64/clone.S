/*
 * lightc — process clone trampoline for aarch64
 *
 * Safely creates a new process via the clone syscall, handling the
 * stack-switch pitfall: after clone, the child's sp points to the
 * new stack, so parent stack locals are inaccessible.  This trampoline
 * places fn, arg and the child hook on the child's stack before the
 * syscall, so the child loads them and calls them without touching the
 * parent frame.
 *
 * Called from C, by lc_kernel_clone in src/process.c, which picks the
 * flags, the TLS and the hook, and by lc_process_spawn in src/spawn.c,
 * which asks for a pidfd:
 *   lc_sysret lc_clone_start(int64_t flags, void *stack_top,
 *                            int (*fn)(void *), void *arg,
 *                            void *tls, void (*child_hook)(void),
 *                            int32_t *child_tid);
 *
 * AAPCS64 calling convention (7 args, all in registers):
 *   x0 = flags
 *   x1 = stack_top
 *   x2 = fn
 *   x3 = arg
 *   x4 = tls          with CLONE_SETTLS in flags, the child's TLS, and
 *                     clone's parent_tid is NULL; without it, clone's
 *                     parent_tid, where the kernel writes the pidfd that
 *                     CLONE_PIDFD gives the parent (or the child's tid for
 *                     CLONE_PARENT_SETTID), or NULL, and the TLS is 0
 *   x5 = child_hook   (NULL for none)
 *   x6 = child_tid    clone's child_tid, where CLONE_CHILD_CLEARTID has the
 *                     kernel clear a word as the child exits or execs, or
 *                     NULL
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
.type lc_clone_start, %function

lc_clone_start:
    /* The child's stack, from its new sp: child_hook, fn, arg, and 8 bytes
     * of padding, so that sp stays 16-byte aligned. */
    and     x1, x1, #~15           /* 16-byte align */
    stp     x5, x2, [x1, #-32]!    /* child_hook at [sp], fn at [sp+8]; sp -= 32 */
    str     x3, [x1, #16]          /* arg at [sp+16] */

    /* clone syscall:
     *   x8 = SYS_clone (220)
     *   x0 = flags       (already set)
     *   x1 = child_stack (already set)
     *
     * aarch64 selects CONFIG_CLONE_BACKWARDS, so the kernel signature is
     *   clone(flags, newsp, parent_tidptr, tls, child_tidptr)
     * i.e. with CLONE_SETTLS x2 = parent_tid → 0 and x3 = tls (from x4),
     * without it x2 = parent_tid (from x4) and x3 = tls → 0; x4 =
     * child_tid (from x6). */
    mov     x2, #0
    mov     x3, x4
    tst     x0, #0x80000            /* CLONE_SETTLS */
    b.ne    .Lclone_call
    mov     x2, x4                  /* parent_tid */
    mov     x3, #0
.Lclone_call:
    mov     x4, x6                  /* child_tid */
    mov     x8, #220
    svc     #0

    cbz     x0, .Lclone_child
    ret                              /* parent: return child PID or -errno */

.Lclone_child:
    mov     x29, #0                 /* clear frame pointer */
    mov     x30, #0                 /* clear link register */
    ldr     x9, [sp]                /* child_hook */
    cbz     x9, 1f
    blr     x9                      /* child_hook(): it keeps sp and [sp] to [sp+23] */
1:
    ldp     x1, x0, [sp, #8]        /* x1=fn, x0=arg */
    blr     x1                      /* fn(arg) */

    /* _exit_group(retval) */
    mov     x8, #94
    svc     #0
    brk     #0                      /* exit_group does not return */

.size lc_clone_start, . - lc_clone_start

/* No executable stack: without this note, ld assumes this object needs one. */
.section .note.GNU-stack,"",%progbits
