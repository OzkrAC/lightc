/*
 * lightc — processes: lc_kernel_fork and lc_kernel_clone
 *
 * Both make a child with a copy of the caller's memory and one thread, the
 * one that made it, unless lc_kernel_clone is given CLONE_VM. Around such
 * a clone they run the fork hooks: before it the prepare hook, after it the
 * parent hook in the parent, whether the clone made a child or failed, and
 * the child hook in the child before anything else. Today these are the
 * heap's (src/heap.c), which take its locks, so that the child finds none
 * of them held by a thread it does not have, and give the child's thread a
 * heap state that no later thread of the child can share.
 *
 * process.c names the heap's hooks as weak references. A program that
 * never allocates links no heap.o for them, and then none runs: a fork or
 * clone then touches no state of the library. On x86_64 _start links
 * heap.o in every program, so there the hooks always run; on aarch64 a
 * program that allocates nothing, such as lightbox there, links neither
 * heap.o nor thread.o.
 *
 * lc_syscall5(SYS_clone, ...) stays the raw clone, which runs no hook: its
 * child may call only the clone-safe functions of api/index.md.
 */

#include <lightc/syscall.h>
#include "kernel.h"          /* CLONE_* */

/* The heap's fork hooks and its TLS sentinel, in heap.c. */
[[gnu::weak]] void lc_heap_fork_prepare(void);
[[gnu::weak]] void lc_heap_fork_parent(void);
[[gnu::weak]] void lc_heap_fork_child(void);
[[gnu::weak]] void *lc_heap_tls_sentinel(void);

/*
 * The clone trampoline, in arch/<arch>/clone.S: makes clone(flags, the
 * stack at stack_top, tls); the parent gets the child's pid or -errno, and
 * the child calls child_hook() unless it is NULL, then fn(arg), then
 * exit_group with what fn returned. In the faultinject build, src/fault.c
 * defines it as a shim that checks the SYS_clone rules first.
 */
lc_sysret lc_clone_start(int64_t flags, void *stack_top, int (*fn)(void *), void *arg,
                         void *tls, void (*child_hook)(void));

static void fork_prepare(void) {
    if (lc_heap_fork_prepare) lc_heap_fork_prepare();
}

static void fork_parent(void) {
    if (lc_heap_fork_parent) lc_heap_fork_parent();
}

/* The child's hook: in the child of lc_kernel_fork once the clone has
 * returned, and in the child of lc_kernel_clone on its own stack, from
 * clone.S, before fn. */
static void fork_child(void) {
    if (lc_heap_fork_child) lc_heap_fork_child();
}

lc_sysret lc_kernel_fork(void) {
    fork_prepare();
    lc_sysret pid = lc_syscall5(SYS_clone, SIGCHLD, 0, 0, 0, 0);
    if (pid == 0) fork_child();
    else fork_parent();
    return pid;
}

lc_sysret lc_kernel_clone(int64_t flags, void *stack_top, int (*fn)(void *), void *arg) {
    /* A thread of the caller's would share its heap state, and its exit
     * would end the caller's whole process: lc_thread_create makes one. */
    if (flags & CLONE_THREAD) return -LC_ERR_INVAL;

    /* A child that shares the memory and runs beside its parent makes its
     * heap state at its first allocation, keyed by its thread id, which
     * gettid gives in the child's own pid namespace. In a new one that is 1,
     * or an id that a live thread of the caller's namespace holds, and the
     * child would take over that thread's local in the table they share. A
     * caller that moved its children into another pid namespace with
     * unshare or setns cannot be told apart without system calls, and is
     * left to the comment of lc_kernel_clone. */
    if ((flags & (CLONE_VM | CLONE_VFORK | CLONE_NEWPID)) == (CLONE_VM | CLONE_NEWPID))
        return -LC_ERR_INVAL;

    /* A child that shares the memory but runs beside its parent starts with
     * the heap's sentinel as its TLS, so its first allocation gives it a
     * heap state of its own instead of the caller's thread's. A vfork child,
     * which runs while its parent waits, keeps the caller's, which it can
     * use while the caller does not: forced onto one of its own, it would
     * leave that behind at its exec or exit. lc_kernel_clone has no TLS
     * argument, so a CLONE_SETTLS the caller asks for gets the sentinel too.
     * Without heap.o there is no sentinel and nothing reads the TLS
     * register, and the child gets 0. */
    if ((flags & (CLONE_VM | CLONE_VFORK)) == CLONE_VM) flags |= CLONE_SETTLS;
    void *tls = NULL;
    if ((flags & CLONE_SETTLS) && lc_heap_tls_sentinel) tls = lc_heap_tls_sentinel();

    /* The hooks are for a child with a copy of the memory: with CLONE_VM,
     * the child's locks are the caller's own. */
    if (flags & CLONE_VM) return lc_clone_start(flags, stack_top, fn, arg, tls, NULL);

    fork_prepare();
    lc_sysret pid = lc_clone_start(flags, stack_top, fn, arg, tls, fork_child);
    fork_parent();
    return pid;
}
