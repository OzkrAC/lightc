/*
 * lightc — processes: lc_kernel_fork, lc_kernel_clone, lc_kernel_execute
 * and lc_atfork
 *
 * Both make a child with a copy of the caller's memory and one thread, the
 * one that made it, unless lc_kernel_clone is given CLONE_VM. Around such
 * a clone they run the fork hooks: before it the prepare hooks, after it
 * the parent hooks in the parent, whether the clone made a child or
 * failed, and the child hooks in the child before anything else. There are
 * two kinds. The heap's (src/heap.c) take its locks, so that the child
 * finds none of them held by a thread it does not have, and give the
 * child's thread a heap state that no later thread of the child can share.
 * The program's, which lc_atfork registers, run around the heap's, where
 * the heap is whole and no lock of lightc's is held:
 *
 *   prepare   the program's, the last registered first; then the heap's
 *   (clone)
 *   parent    the heap's; then the program's, in the order of registration
 *   child     the heap's; then the program's, in the order of registration
 *
 * process.c names the heap's hooks, and the control block's part of
 * lc_kernel_clone, as weak references. A program that never allocates
 * links no heap.o for them, and then none runs: a fork or clone then
 * touches no state of the library but the program's hooks. A program that
 * allocates nothing and starts no thread links neither heap.o nor
 * thread.o, on both arches. It links tcb.o all the same, for the stack
 * protector: functions of this file are built with it, and call
 * __stack_chk_fail, which tcb.o defines, so _start runs the hook that
 * seeds the canary and installs main's block, unless the program defines
 * its own __stack_chk_fail (src/tcb.c). lc_atfork references nothing
 * outside this file but inline system calls, so it links nothing more into
 * a program that forks.
 *
 * The child's hook of the library has a third part, the lifecycle's
 * (src/lifecycle.c), after the heap's and the thread module's: it hands an
 * exit begun in the parent to the child's thread, and unblocks the
 * shutdown signals that lc_lifecycle_enable_shutdown_signals or
 * lc_lifecycle_shutdown_fd blocked, so that the child starts with the mask
 * from before that block. lc_kernel_execute unblocks those too, before the
 * execve. Both reach the lifecycle through weak references, so a program
 * that never uses it links no lifecycle.o, and its forks and execs make no
 * system call more and leave its mask alone. None of this takes a slot of
 * lc_atfork.
 *
 * lc_syscall5(SYS_clone, ...) stays the raw clone, which runs no hook: its
 * child may call only the clone-safe functions of api/index.md.
 */

#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <stdatomic.h>
#include "kernel.h"          /* CLONE_* */

/* The heap's fork hooks, its release of the calling thread's heap state,
 * and the heap state of a child of lc_kernel_clone that shares the
 * memory, in heap.c. */
[[gnu::weak]] void lc_heap_fork_prepare(void);
[[gnu::weak]] void lc_heap_fork_parent(void);
[[gnu::weak]] void lc_heap_fork_child(void);
[[gnu::weak]] void lc_heap_thread_exit(void);
[[gnu::weak]] int32_t *lc_heap_clone_child(void *tls);

/* The block of a child of lc_kernel_clone with CLONE_SETTLS, in tcb.c:
 * src/tcb.h. Weak, as this file reads no thread pointer itself: built
 * with the stack protector, as the library is, it links tcb.o through
 * __stack_chk_fail, unless the program defines its own (src/tcb.c), and
 * every child of a CLONE_SETTLS gets a block, with the caller's canary;
 * where the program links no tcb.o its child gets 0 there (see
 * lc_kernel_clone below). */
[[gnu::weak]] void *lc_tcb_clone_child(void *stack_top, void **tls);

/* The thread module's fork hook, in thread.c: src/thread_internal.h. */
[[gnu::weak]] void lc_thread_fork_child(void);

/* The lifecycle's fork hook and the signals its shutdown setup blocked, in
 * lifecycle.c: src/lifecycle_internal.h. A program that never uses the
 * lifecycle links no lifecycle.o for them: its forks run no such hook, and
 * lc_kernel_execute makes the execve alone. */
[[gnu::weak]] void lc_lifecycle_fork_child(void);
[[gnu::weak]] uint64_t lc_lifecycle_blocked_signals(void);

/*
 * The clone trampoline, in arch/<arch>/clone.S: makes clone(flags, the
 * stack at stack_top, tls, child_tid); the parent gets the child's pid or
 * -errno, and the child calls child_hook() unless it is NULL, then
 * fn(arg), then exit_group with what fn returned. In the faultinject
 * build, src/fault.c defines it as a shim that checks the SYS_clone rules
 * first.
 */
lc_sysret lc_clone_start(int64_t flags, void *stack_top, int (*fn)(void *), void *arg,
                         void *tls, void (*child_hook)(void), int32_t *child_tid);

/* --- The program's hooks: lc_atfork --- */

/*
 * The registrations are a table of slots that only grows: slot i holds
 * the hooks of the i-th registration, any of which may be NULL. Two counts
 * go with it:
 *
 *   atfork_taken      the slots reserved, 0 to LC_MAX_ATFORK_HANDLERS
 *   atfork_published  the slots whose hooks are stored: always the first
 *                     ones, and never more than are taken
 *
 * lc_atfork reserves the next slot with a compare-and-swap of
 * atfork_taken, which it does not make at LC_MAX_ATFORK_HANDLERS, stores
 * the hooks into it, and then publishes it: it waits until
 * atfork_published is its slot, as the registrations before it publish
 * theirs, and stores its slot + 1 there with release order. So every slot
 * below atfork_published is whole, its stores made before the count that
 * covers it, and a registration has published its slot when it returns: a
 * fork that the same thread, or any thread that has seen the return,
 * begins afterwards runs its hooks. Publishing the count before the store,
 * or publishing the count of reservations, would let a fork read a slot
 * not yet stored, as item 2.10 found lc_atexit did.
 *
 * The wait for an earlier registration is short, as each runs with every
 * signal of its thread blocked from before its reservation to after its
 * publication: no signal handler runs in between, and so none can wait, on
 * the same thread, for a slot that its own thread has yet to publish. It
 * lasts as long as the scheduler takes to run the thread that reserved the
 * earlier slot, or longer if that thread is stopped there, by SIGSTOP or a
 * debugger.
 *
 * A fork reads atfork_published once, with acquire order, before its
 * prepare hooks, and runs the hooks of those slots only, in its prepare,
 * its parent and its child: a slot published during the fork, as by a
 * hook, takes no part in it, so no parent or child hook runs without the
 * prepare hook of its registration having run before it. A slot is never
 * changed once published, so its hooks are read with plain loads.
 *
 * In the child, a slot that another thread of the parent had reserved at
 * the clone, but not yet published, would never be: that thread is not in
 * the child. So the library's part of the child's hook takes such
 * reservations back, setting atfork_taken to atfork_published, before the
 * program's child hooks run, which may register in turn.
 */

typedef struct {
    lc_atfork_func prepare;
    lc_atfork_func parent;
    lc_atfork_func child;
} atfork_slot;

static atfork_slot atfork_slots[LC_MAX_ATFORK_HANDLERS];
static _Atomic(uint32_t) atfork_taken;
static _Atomic(uint32_t) atfork_published;

/* Wait a moment for another thread to publish its slot. */
static void atfork_wait(uint32_t *rounds) {
    if (*rounds < 64) {
        (void)lc_syscall0(SYS_sched_yield);
    } else {
        /* A thread of higher priority yields to no lower one on its CPU:
         * sleep, so that the publishing thread gets to run. */
        lc_timespec moment = { .seconds = 0, .nanoseconds = 1000 * 1000 };
        (void)lc_kernel_sleep(&moment);
    }
    (*rounds)++;
}

lc_result lc_atfork(lc_atfork_func prepare, lc_atfork_func parent, lc_atfork_func child) {
    if (prepare == NULL && parent == NULL && child == NULL)
        return lc_err(LC_ERR_INVAL);

    uint64_t all = UINT64_MAX;
    uint64_t old_mask = 0;
    lc_sysret blocked = lc_kernel_set_signal_mask(LC_SIG_BLOCK, &all, &old_mask);
    if (blocked < 0)
        return lc_result_from_sysret(blocked);

    lc_result result = lc_ok(0);
    uint32_t slot = atomic_load_explicit(&atfork_taken, memory_order_relaxed);
    for (;;) {
        if (slot >= LC_MAX_ATFORK_HANDLERS) {
            result = lc_err(LC_ERR_FULL);
            break;
        }
        if (!atomic_compare_exchange_weak_explicit(&atfork_taken, &slot, slot + 1,
                                                   memory_order_relaxed, memory_order_relaxed))
            continue;
        atfork_slots[slot] = (atfork_slot){ prepare, parent, child };
        /* Acquire, so that the release below passes on the stores of the
         * slots before this one too, not only this one's. */
        uint32_t rounds = 0;
        while (atomic_load_explicit(&atfork_published, memory_order_acquire) != slot)
            atfork_wait(&rounds);
        atomic_store_explicit(&atfork_published, slot + 1, memory_order_release);
        break;
    }
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &old_mask, NULL);
    return result;
}

/* --- The hooks around a clone --- */

/* Before the clone: the program's prepare hooks, the last registered
 * first, then the heap's, which takes its locks. Returns how many slots
 * this fork runs, which its parent and child hooks take. */
static uint32_t fork_prepare(void) {
    uint32_t hooks = atomic_load_explicit(&atfork_published, memory_order_acquire);
    for (uint32_t i = hooks; i-- > 0;)
        if (atfork_slots[i].prepare != NULL) atfork_slots[i].prepare();
    if (lc_heap_fork_prepare) lc_heap_fork_prepare();
    return hooks;
}

/* In the parent after the clone, made or failed: the heap's, which
 * releases its locks, then the program's, in the order of registration. */
static void fork_parent(uint32_t hooks) {
    if (lc_heap_fork_parent) lc_heap_fork_parent();
    for (uint32_t i = 0; i < hooks; i++)
        if (atfork_slots[i].parent != NULL) atfork_slots[i].parent();
}

/* The library's part of the child's hook: in the child of lc_kernel_fork
 * once the clone has returned, and in the child of lc_kernel_clone on its
 * own stack, from clone.S, before fn. The heap's hook, then the thread
 * module's, which sets the child's count of live threads to 0, then the
 * lifecycle's, which gives the child's thread an exit begun in the parent
 * and unblocks the shutdown signals that lightc blocked, and then the
 * reservations of the threads that the child does not have are taken
 * back, all before the program's child hooks, which so see the child as
 * it is. The child is a process of one thread, so the order of the
 * atomics does not matter. */
static void fork_child(void) {
    if (lc_heap_fork_child) lc_heap_fork_child();
    if (lc_thread_fork_child) lc_thread_fork_child();
    if (lc_lifecycle_fork_child) lc_lifecycle_fork_child();
    uint32_t published = atomic_load_explicit(&atfork_published, memory_order_relaxed);
    if (atomic_load_explicit(&atfork_taken, memory_order_relaxed) != published)
        atomic_store_explicit(&atfork_taken, published, memory_order_relaxed);
}

/* Then the program's child hooks, in the order of registration. */
static void fork_child_hooks(uint32_t hooks) {
    for (uint32_t i = 0; i < hooks; i++)
        if (atfork_slots[i].child != NULL) atfork_slots[i].child();
}

/*
 * What the child of lc_kernel_clone calls instead of fn when the program
 * has child hooks to run: clone.S calls fork_child first, then
 * clone_entry, which runs them and then fn. lc_kernel_clone stores this at
 * the top of the child's stack, above the stack_top it hands clone.S, so
 * the child reads it from its own stack, not from the caller's frame. It
 * takes 32 bytes, so that the stack below it stays 16-byte aligned.
 */
typedef struct {
    int (*fn)(void *);
    void *arg;
    uint32_t hooks;
} clone_start;

#define CLONE_START_SIZE ((sizeof(clone_start) + 15) & ~(size_t)15)

static int clone_entry(void *arg) {
    const clone_start *start = arg;
    fork_child_hooks(start->hooks);
    return start->fn(start->arg);
}

/*
 * What the child of lc_kernel_clone that shares the memory on a control
 * block of its own calls instead of fn, from the same 32 bytes at the top
 * of its stack: fn, then, as a thread of lc_thread_create does at its end,
 * it blocks every signal, so that no handler starts a heap state again,
 * and gives back the pages of the heap state it runs on
 * (lc_heap_thread_exit). The heap gives back the state itself, and the
 * pages of a child that ends another way, by an exec or its own exit, once
 * the kernel has cleared its word (lc_heap_clone_child).
 */
static int clone_vm_entry(void *arg) {
    const clone_start *start = arg;
    int status = start->fn(start->arg);
    uint64_t every_signal = UINT64_MAX;
    (void)lc_kernel_set_signal_mask(LC_SIG_BLOCK, &every_signal, NULL);
    lc_heap_thread_exit();
    return status;
}

lc_sysret lc_kernel_fork(void) {
    uint32_t hooks = fork_prepare();
    lc_sysret pid = lc_syscall5(SYS_clone, SIGCHLD, 0, 0, 0, 0);
    if (pid == 0) {
        fork_child();
        fork_child_hooks(hooks);
    } else {
        fork_parent(hooks);
    }
    return pid;
}

/*
 * execve, with the shutdown signals that lightc blocked unblocked in the
 * calling thread for it, so that the new image starts with the mask the
 * thread had before the block, and blocked again when it fails. With none
 * blocked, as in a program that never set them up or links no
 * lifecycle.o, the execve alone. It writes no state of the library, so the
 * child of a raw clone may call it.
 */
lc_sysret lc_kernel_execute(const char *path, char *const argv[], char *const envp[]) {
    uint64_t blocked = lc_lifecycle_blocked_signals ? lc_lifecycle_blocked_signals() : 0;
    if (blocked == 0)
        return lc_syscall3(SYS_execve, (int64_t)path, (int64_t)argv, (int64_t)envp);
    uint64_t mask = 0;
    lc_sysret r = lc_kernel_set_signal_mask(LC_SIG_UNBLOCK, &blocked, &mask);
    if (r < 0)
        return r;
    r = lc_syscall3(SYS_execve, (int64_t)path, (int64_t)argv, (int64_t)envp);
    (void)lc_kernel_set_signal_mask(LC_SIG_SETMASK, &mask, NULL);
    return r;
}

lc_sysret lc_kernel_clone(int64_t flags, void *stack_top, int (*fn)(void *), void *arg) {
    /* A thread of the caller's would share its heap state, and its exit
     * would end the caller's whole process: lc_thread_create makes one. */
    if (flags & CLONE_THREAD) return -LC_ERR_INVAL;

    /* Refused when the heap kept each thread's state in a table of thread
     * ids, which a child in a new pid namespace, whose id there is 1, or
     * that of a live thread of the caller's namespace, would have shared.
     * The heap finds a thread's state through its control block now, which
     * such a child has of its own (below), so the reason is gone; the
     * refusal stays, as lc_kernel_clone's comment gives it, until it is
     * lifted with that comment. */
    if ((flags & (CLONE_VM | CLONE_VFORK | CLONE_NEWPID)) == (CLONE_VM | CLONE_NEWPID))
        return -LC_ERR_INVAL;

    /* A child that shares the memory but runs beside its parent gets a
     * control block of its own, carved from the top of its stack, so that
     * its first allocation gives it a heap state of its own, and its TLS
     * slots start NULL, instead of its running on the caller's thread's. A
     * vfork child, which runs while its parent waits, keeps the caller's,
     * which it can use while the caller does not: forced onto one of its
     * own, it would leave that behind at its exec or exit. lc_kernel_clone
     * has no TLS argument, so a CLONE_SETTLS the caller asks for gets a
     * block of its own too, also without CLONE_VM, which holds the caller's
     * canary on x86_64, so that the child's code built with the stack
     * protector, this file's among it, checks its frames with the canary
     * of every thread of the process. In a program that links no tcb.o the
     * child gets 0, the thread pointer that nothing set before main. Such
     * a program links this file built with the stack protector only where
     * it defines its own __stack_chk_fail, and on aarch64 its own
     * __stack_chk_guard (src/tcb.c): on aarch64 code built with it reads
     * the canary from that global, not through the thread pointer, but on
     * x86_64 the program's first function built with it, this one among
     * them, has already faulted reading %fs:0x28. */
    if ((flags & (CLONE_VM | CLONE_VFORK)) == CLONE_VM) flags |= CLONE_SETTLS;
    void *tls = NULL;
    if ((flags & CLONE_SETTLS) && lc_tcb_clone_child) stack_top = lc_tcb_clone_child(stack_top, &tls);

    /* The hooks are for a child with a copy of the memory: with CLONE_VM,
     * the child's locks are the caller's own. A child with a block of its
     * own runs on a heap state that the heap makes for it now, in a
     * mapping of its own: the kernel clears the word the heap gives for it
     * as the child exits or execs (CLONE_CHILD_CLEARTID), however it ends,
     * and the heap then gives the state back, with its pages; the child
     * gives the pages back itself when fn returns (clone_vm_entry). With
     * no clone, the word is cleared here. lc_kernel_clone has no child_tid
     * argument, so the caller's CLONE_CHILD_CLEARTID names no word of its
     * own: the clone's is the heap's, or NULL, as without the heap. */
    if (flags & CLONE_VM) {
        if (tls == NULL || !lc_heap_clone_child)
            return lc_clone_start(flags, stack_top, fn, arg, tls, NULL, NULL);
        int32_t *alive = lc_heap_clone_child(tls);
        if (alive == NULL) return -LC_ERR_NOMEM;
        uintptr_t top = ((uintptr_t)stack_top & ~(uintptr_t)15) - CLONE_START_SIZE;
        clone_start *start = (clone_start *)top;
        start->fn = fn;
        start->arg = arg;
        start->hooks = 0;
        lc_sysret pid = lc_clone_start(flags | CLONE_CHILD_CLEARTID, (void *)top, clone_vm_entry, start,
                                       tls, NULL, alive);
        if (pid < 0) __atomic_store_n(alive, 0, __ATOMIC_RELEASE);
        return pid;
    }

    uint32_t hooks = fork_prepare();
    lc_sysret pid;
    if (hooks == 0) {
        pid = lc_clone_start(flags, stack_top, fn, arg, tls, fork_child, NULL);
    } else {
        /* Stored in the caller's memory before the clone copies it, so the
         * child finds it in its copy of its own stack. */
        uintptr_t top = ((uintptr_t)stack_top & ~(uintptr_t)15) - CLONE_START_SIZE;
        clone_start *start = (clone_start *)top;
        start->fn = fn;
        start->arg = arg;
        start->hooks = hooks;
        pid = lc_clone_start(flags, (void *)top, clone_entry, start, tls, fork_child, NULL);
    }
    fork_parent(hooks);
    return pid;
}
