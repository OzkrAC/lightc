#include <lightc/thread.h>
#include <lightc/syscall.h>
#include <lightc/memory.h>
#include <lightc/fault.h>    /* lc_chaos_point, in the faultinject build */
#include "kernel.h"          /* CLONE_* */
#include "thread_internal.h" /* lc_thread_live_count, lc_thread_fork_child */
#include "signal_internal.h" /* lc_signal_stack_size */
#include "tcb.h"             /* the thread's control block, which holds its TLS slots */

/*
 * clone flags for thread creation:
 *   CLONE_VM            — share memory space
 *   CLONE_FS            — share filesystem info
 *   CLONE_FILES         — share file descriptors
 *   CLONE_SIGHAND       — share signal handlers
 *   CLONE_THREAD        — same thread group
 *   CLONE_SYSVSEM       — share SysV semaphore undo
 *   CLONE_PARENT_SETTID — kernel stores tid at parent_tid before returning to parent
 *   CLONE_CHILD_CLEARTID — kernel clears child_tid to 0 on exit + futex wake
 *   CLONE_SETTLS        — kernel sets the child's thread pointer to its control block
 */
#define CLONE_THREAD_FLAGS (CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | \
                            CLONE_THREAD | CLONE_SYSVSEM | \
                            CLONE_PARENT_SETTID | CLONE_CHILD_CLEARTID | \
                            CLONE_SETTLS)

/* Implemented in arch-specific assembly (arch/{x86_64,aarch64}/thread.S) */
extern int64_t lc_thread_start(uint64_t flags, uint8_t *stack_top,
                               int32_t *parent_tid, int32_t *child_tid,
                               void *tls,
                               lc_thread_func func, void *arg);

/* From heap.c — gives back the calling thread's heap state as it exits,
 * or that of a dead thread's block, for its join */
extern void lc_heap_thread_exit(void);
extern void lc_heap_local_release(lc_tcb *tcb);

static void tls_run_destructors(void);

/*
 * The count of live threads, which src/thread_internal.h describes, and
 * the generation of the process: lc_thread_fork_child starts a new one in
 * a fork's child. A thread is counted in the generation of its create, and
 * takes itself off, or a join takes it off, only in that generation, so a
 * thread counted before a fork never takes off one that the child's count
 * does not hold. The generation changes only in a child of one thread,
 * before it can make another.
 */
static _Atomic(uint32_t) thread_live = 0;
static _Atomic(uint32_t) thread_generation = 0;

/*
 * The start block at the top of each thread's stack mapping, above the
 * thread's control block. lc_thread_create_with_stack writes func, arg and
 * generation before the clone and starts the thread in thread_entry with
 * its address; the thread writes result and state as it ends; the join
 * reads them once the kernel has cleared `alive`, and then unmaps the
 * mapping, block and all.
 */
typedef struct {
    lc_thread_func    func;
    void             *arg;
    uint32_t          generation;  /* thread_generation at the create */
    _Atomic(uint32_t) state;       /* THREAD_RETURNED and THREAD_UNCOUNTED, set by the thread */
    int32_t           result;      /* what func returned, once THREAD_RETURNED is set */
} thread_start;

enum {
    THREAD_RETURNED  = 1,   /* func returned, and result holds its value */
    THREAD_UNCOUNTED = 2,   /* the thread has taken itself off thread_live */
};

/*
 * The top of the mapping, from its end down: the start block, the
 * thread's control block, aligned as it must be, and the room for its heap
 * local (LC_TCB_HEAP_SPACE), 64-byte aligned, whose bottom is the stack's
 * top. THREAD_TOP_SIZE bounds the three with their padding, so that the
 * stack below them is at least what the create was asked for; it is under
 * a page, which the thread touches anyway.
 */
#define THREAD_START_SIZE ((sizeof(thread_start) + 15) & ~(size_t)15)
#define THREAD_TOP_SIZE   (THREAD_START_SIZE + sizeof(lc_tcb) + _Alignof(lc_tcb) + LC_TCB_HEAP_SPACE + 64)

static_assert(THREAD_TOP_SIZE <= 4096, "the top of a thread's mapping fits a page");

/* The start block of the mapping at [base, base + size). */
static thread_start *thread_start_of(void *base, size_t size) {
    return (thread_start *)((uint8_t *)base + size - THREAD_START_SIZE);
}

/* The control block of the mapping at [base, base + size), below its
 * start block. */
static lc_tcb *thread_tcb_of(void *base, size_t size) {
    uintptr_t below = (uintptr_t)thread_start_of(base, size) - sizeof(lc_tcb);
    return (lc_tcb *)(below & ~(uintptr_t)(_Alignof(lc_tcb) - 1));
}

/*
 * The entry of every thread of lc_thread_create, which runs on the control
 * block the create carved for it: set the thread's alternate signal stack,
 * recorded there, which a thread of a CLONE_VM clone starts without, so
 * that the crash handler of lc_on_crash runs on it; run the
 * thread's function and keep what it returned in the start block; run the
 * TLS destructors, which may still allocate, free and use every key; block
 * every signal, so that no handler runs on the thread after it has given
 * its heap state back and a process-directed signal goes to another thread
 * from here on; give the heap state back; and take the thread off the live
 * count, the last thing it does before thread.S makes SYS_exit with the
 * status the function returned. A thread that makes its own SYS_exit skips
 * all of this after its function, and leaves its heap state in its block,
 * for the join to give back before it unmaps the mapping.
 */
static int32_t thread_entry(void *arg) {
    thread_start *start = arg;
    lc_tcb *tcb = lc_tcb_self();
    /* When a fault rule fails it, the thread runs without one, as a raw
     * clone's does: a crash handler then runs on the thread's stack. */
    lc_signal_stack alternate = {
        .base = tcb->signal_stack, .flags = 0, .size = tcb->signal_stack_size,
    };
    (void)lc_kernel_set_signal_stack(&alternate, NULL);

    int32_t status = start->func(start->arg);
    start->result = status;
    atomic_store_explicit(&start->state, THREAD_RETURNED, memory_order_release);

    tls_run_destructors();

    /* Not SIGKILL and SIGSTOP, which the kernel never blocks. When a fault
     * rule fails it, the thread still exits. */
    uint64_t every_signal = UINT64_MAX;
    (void)lc_kernel_set_signal_mask(LC_SIG_BLOCK, &every_signal, NULL);

    lc_heap_thread_exit();

    if (start->generation == atomic_load_explicit(&thread_generation, memory_order_relaxed)) {
        atomic_store_explicit(&start->state, THREAD_RETURNED | THREAD_UNCOUNTED,
                              memory_order_release);
        atomic_fetch_sub_explicit(&thread_live, 1, memory_order_release);
    }
    return status;
}

uint32_t lc_thread_live_count(void) {
    return atomic_load_explicit(&thread_live, memory_order_acquire);
}

void lc_thread_fork_child(void) {
    atomic_store_explicit(&thread_live, 0, memory_order_relaxed);
    atomic_fetch_add_explicit(&thread_generation, 1, memory_order_relaxed);
}

size_t lc_thread_min_stack_size(void) {
    size_t least = LC_THREAD_MIN_STACK_SIZE;
    lc_result frame = lc_auxv_get(LC_AT_MINSIGSTKSZ);
    if (frame.error == 0 && (uint64_t)frame.value <= SIZE_MAX / 2 &&
        2 * (size_t)frame.value > least)
        least = 2 * (size_t)frame.value;
    return least;
}

lc_result lc_thread_create(lc_thread *thread, lc_thread_func func, void *arg) {
    return lc_thread_create_with_stack(thread, func, arg, LC_DEFAULT_STACK_SIZE);
}

lc_result lc_thread_create_with_stack(lc_thread *thread, lc_thread_func func, void *arg,
                                      size_t stack_size) {
    /* The handle is all zeros until the thread runs, and stays so when the
     * create fails: a join of it then returns at once and unmaps nothing,
     * where stale or uninitialised fields made it unmap a mapping of
     * someone else's or wait for ever on `alive`. */
    thread->tid        = 0;
    thread->stack_base = NULL;
    thread->stack_size = 0;
    atomic_store_explicit(&thread->alive, 0, memory_order_relaxed);

    /* A stack smaller than LC_THREAD_MIN_STACK_SIZE has no room for the
     * thread's first calls, and the guard page above all would leave none:
     * the thread would fault, and take the process with it. One that a
     * signal frame of this machine's would take more than half of is
     * raised, so that a signal that comes while the thread is deep in its
     * stack still finds room for its frame. */
    if (stack_size < LC_THREAD_MIN_STACK_SIZE) return lc_err(LC_ERR_INVAL);
    size_t least = lc_thread_min_stack_size();
    if (stack_size < least) stack_size = least;

    /*
     * The mapping, from its lowest address: a guard page, the alternate
     * signal stack, a guard page, the stack, the room for the thread's heap
     * local, its control block, and the start block. Each
     * guard is one real page: mprotect rounds a sub-page length up to a
     * full page, so using the kernel's actual page size keeps a guard from
     * eating into a stack on 16K/64K-page aarch64 kernels. The stack's
     * overflow faults in the guard between the two stacks, and the
     * handler of that fault, on the alternate stack, faults in the bottom
     * one if it runs past its stack. The top blocks come on top of the
     * stack, and the alternate stack and its guard below it, not out of
     * it, so the stack is at least stack_size. The total is a whole number
     * of pages, so the mapping's end is aligned to a page, and the stack's
     * top, the bottom of the room for the heap local, to 64 bytes, with no
     * guard page between them. A size near SIZE_MAX, whose total would
     * wrap to a small one, fails.
     */
    size_t guard_size = lc_runtime_page_size();
    size_t signal_size = lc_signal_stack_size();      /* whole pages */
    size_t total_size;
    if (__builtin_add_overflow(stack_size, guard_size, &total_size) ||
        __builtin_add_overflow(total_size, signal_size, &total_size) ||
        __builtin_add_overflow(total_size, guard_size, &total_size) ||
        __builtin_add_overflow(total_size, THREAD_TOP_SIZE, &total_size) ||
        __builtin_add_overflow(total_size, guard_size - 1, &total_size))
        return lc_err(LC_ERR_INVAL);
    total_size &= ~(guard_size - 1);

    uint8_t *stack = lc_kernel_map_memory(NULL, total_size,
                                          PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS,
                                          -1, 0);
    if (stack == MAP_FAILED) return lc_err(LC_ERR_NOMEM);

    /* The two guard pages. If we cannot establish them, fail rather than
     * hand out an unguarded stack. */
    if (lc_kernel_protect_memory(stack, guard_size, PROT_NONE) < 0 ||
        lc_kernel_protect_memory(stack + guard_size + signal_size, guard_size, PROT_NONE) < 0) {
        lc_kernel_unmap_memory(stack, total_size);
        return lc_err(LC_ERR_NOMEM);
    }

    thread->stack_base = stack;
    thread->stack_size = total_size;

    /* The start block, the control block and the room for the heap local,
     * at the top. The fresh mapping has all zeros but what is written
     * here; the clone makes these stores visible to the child. The block
     * is a new thread's (lc_tcb_init), with its alternate stack and the
     * room for its local, and its thread pointer goes to the clone's
     * CLONE_SETTLS, so the thread runs on it from its first instruction.
     * On x86_64 lc_tcb_init copies the creator's canary of the stack
     * protector into it, so that the thread's code built with it,
     * thread_entry first, checks its frames with the canary every thread
     * of the process has.
     * Stack grows downward — pass the top, below the room. */
    thread_start *start = thread_start_of(stack, total_size);
    start->func = func;
    start->arg = arg;
    start->generation = atomic_load_explicit(&thread_generation, memory_order_relaxed);
    lc_tcb *tcb = thread_tcb_of(stack, total_size);
    lc_tcb_init(tcb);
    tcb->signal_stack = stack + guard_size;
    tcb->signal_stack_size = signal_size;
    uint8_t *stack_top = (uint8_t *)(((uintptr_t)tcb - LC_TCB_HEAP_SPACE) & ~(uintptr_t)63);
    tcb->heap_space = stack_top;

    /* Counted before the clone, so that the thread, which may run and end
     * before the clone returns here, never takes off a count not yet
     * there. */
    atomic_fetch_add_explicit(&thread_live, 1, memory_order_relaxed);

    /* Both parent_tid and child_tid point to thread->alive:
     *   CLONE_PARENT_SETTID → kernel stores tid here before returning to parent
     *   CLONE_CHILD_CLEARTID → kernel clears this to 0 on thread exit + futex wake */
    int64_t tid = lc_thread_start(CLONE_THREAD_FLAGS, stack_top,
                                  (int32_t *)&thread->alive,
                                  (int32_t *)&thread->alive,
                                  (void *)lc_tcb_thread_pointer(tcb),
                                  thread_entry, start);
    if (tid < 0) {
        atomic_fetch_sub_explicit(&thread_live, 1, memory_order_relaxed);
        thread->stack_base = NULL;  /* so a join cannot unmap it a second time */
        thread->stack_size = 0;
        lc_kernel_unmap_memory(stack, total_size);
        return lc_err((int32_t)(-tid));
    }

    thread->tid = (int32_t)tid;
    return lc_ok(thread->tid);
}

/*
 * Waits until the kernel has cleared alive to 0 (CLONE_CHILD_CLEARTID), and
 * claims the stack. With the claim, reads the start block and takes the
 * thread off the live count if it ended without doing so itself, as one
 * that made its own SYS_exit, gives back the heap state such a thread left
 * in its control block (lc_heap_local_release), unless the join is in a
 * fork's child and the create was before the fork, then unmaps the
 * mapping, where that state was. Returns what a join
 * gives: the function's value, LC_ERR_NODATA when the thread did not return
 * from it, or LC_ERR_SRCH when the handle holds no stack to claim.
 */
static lc_result thread_join(lc_thread *thread) {
    /* Use futex to sleep instead of busy-spinning. */
    int32_t tid = thread->tid;
    while (atomic_load_explicit(&thread->alive, memory_order_acquire) != 0) {
        lc_kernel_futex_wait((int32_t *)&thread->alive, tid);
    }

    /* Free the stack exactly once. Claim it with an atomic exchange so a second
     * (or concurrent) join is a no-op — unmapping an already-freed range would
     * tear down whatever a later mmap has since reused that address for, causing
     * a delayed SIGSEGV elsewhere. */
    void *stack = __atomic_exchange_n(&thread->stack_base, NULL, __ATOMIC_ACQ_REL);
    if (stack == NULL) return lc_err(LC_ERR_SRCH);

    thread_start *start = thread_start_of(stack, thread->stack_size);
    uint32_t state = atomic_load_explicit(&start->state, memory_order_acquire);
    int32_t result = start->result;
    bool this_generation =
        start->generation == atomic_load_explicit(&thread_generation, memory_order_relaxed);
    if (!(state & THREAD_UNCOUNTED) && this_generation)
        atomic_fetch_sub_explicit(&thread_live, 1, memory_order_release);

    /* NULL unless the thread used the heap after its exit's release, or
     * made no exit of thread_entry's: no page then names the local, whose
     * room the munmap takes, nor can a later thread's local there be taken
     * for this one's (src/heap.c). Only in the generation of the create:
     * in a fork's child, the heap's fork hook has already orphaned the
     * pages of every thread but the forking one and given back their
     * reserves, so that no page names this local, which still lists them,
     * and a release would give them back a second time, under the child's
     * own blocks. */
    lc_tcb *tcb = thread_tcb_of(stack, thread->stack_size);
    if (tcb->heap != NULL && this_generation) lc_heap_local_release(tcb);

    lc_kernel_unmap_memory(stack, thread->stack_size);
    if (!(state & THREAD_RETURNED)) return lc_err(LC_ERR_NODATA);
    return lc_ok(result);
}

void lc_thread_join(lc_thread *thread) {
    (void)thread_join(thread);
}

lc_result lc_thread_join_result(lc_thread *thread) {
    return thread_join(thread);
}

/*
 * Every lock and wait below is process-private: they wait and wake with
 * FUTEX_PRIVATE_FLAG, which spares the kernel the page lookup of a shared
 * futex. A private futex wakes no waiter of another process, so none of
 * them works between processes that share it in MAP_SHARED memory.
 * lc_thread_join keeps the shared lc_kernel_futex_wait: the kernel's
 * CLONE_CHILD_CLEARTID wake is a shared one, which a private wait never
 * sees.
 */
static inline lc_sysret futex_wait_private(int32_t *addr, int32_t expected) {
    return lc_syscall6(SYS_futex, (int64_t)addr, FUTEX_WAIT | FUTEX_PRIVATE_FLAG,
                       expected, 0, 0, 0);
}

static inline lc_sysret futex_wake_private(int32_t *addr, int32_t count) {
    return lc_syscall6(SYS_futex, (int64_t)addr, FUTEX_WAKE | FUTEX_PRIVATE_FLAG,
                       count, 0, 0, 0);
}

/* --- Spinlock (spins, then sleeps on a private futex) --- */

/*
 * The word: SPINLOCK_FREE, SPINLOCK_HELD, or SPINLOCK_CONTENDED, held with
 * a thread that may be asleep on it. Only a waiter stores CONTENDED, just
 * before it sleeps, and only a release that finds it there makes a system
 * call, a futex wake of one waiter.
 *
 * Taking it. lc_spinlock_acquire and lc_spinlock_try_acquire take a free
 * lock with one compare-and-swap of FREE to HELD, with acquire order when
 * it succeeds, so that the holder's accesses stay after it and it sees all
 * that the last holder wrote before its release; a failed swap takes
 * nothing, and is relaxed. When the swap fails, spinlock_wait spins: it
 * reads the word with a relaxed load, which orders nothing as it takes
 * nothing, and tries the swap again only when it reads FREE, so that the
 * waiters read their own copy of the line rather than write it under the
 * holder (test and test-and-set). Between reads it runs PAUSE on x86_64,
 * YIELD on aarch64, which tell the core that it spins. After SPINLOCK_SPINS
 * reads it sleeps: it exchanges the word for CONTENDED, acquire, which takes
 * the lock if it was free, and otherwise waits on the futex while the word
 * is CONTENDED. A thread that wakes exchanges again, and so takes the lock
 * as CONTENDED, as other waiters may still sleep on it: its release wakes
 * the next. The kernel compares the word with CONTENDED as it queues the
 * waiter, so a release between the exchange and the sleep makes the wait
 * return at once.
 *
 * Releasing it. lc_spinlock_release exchanges the word for FREE, release, so
 * that the holder's accesses are done before any thread can see the lock
 * free, and wakes one waiter when the word was CONTENDED. It must be an
 * exchange, a read and a write in one: a release that read the word and
 * then stored FREE could miss a CONTENDED stored between the two, and the
 * waiter that stored it would sleep with nobody to wake it. That is the
 * one cost over a lock that never sleeps, whose release is a plain store:
 * on x86_64 a second locked instruction in each acquire and release.
 *
 * SPINLOCK_SPINS is about as long as a sleep and a wake would cost, a few
 * microseconds, so that a waiter behind a short critical section never
 * makes a system call, and one behind a long one spins at most about as
 * long as its sleep costs before it sleeps. PAUSE takes about 140 cycles on
 * Intel cores since Skylake: about 50 ns on a laptop core of 2017, where a
 * futex call that wakes nobody costs 0.7 us, so 100 reads take 5 us there;
 * less on older or AMD cores, whose PAUSE is shorter. Many arm64 cores
 * take YIELD as a NOP, so a read there takes a few cycles, and 1000 take
 * about 1 us.
 *
 * The futex calls order themselves: the kernel compares the word under the
 * lock of the futex's queue as it queues a waiter, and a wake takes a full
 * barrier before it looks at the queue, so either the release's exchange
 * comes first and the wait returns at once, or the waiter is queued first
 * and the wake finds it.
 */
enum {
    SPINLOCK_FREE      = 0,
    SPINLOCK_HELD      = 1,
    SPINLOCK_CONTENDED = 2,
};

#if defined(__x86_64__)
#define SPINLOCK_SPINS 100
#elif defined(__aarch64__)
#define SPINLOCK_SPINS 1000
#endif

static inline void spin_pause(void) {
#if defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#endif
}

static inline bool spinlock_take(lc_spinlock *lock) {
    uint32_t expected = SPINLOCK_FREE;
    return atomic_compare_exchange_strong_explicit(&lock->state, &expected, SPINLOCK_HELD,
                                                   memory_order_acquire, memory_order_relaxed);
}

/* Free the lock; true when a waiter may sleep on it, which is owed a wake. */
static inline bool spinlock_free(lc_spinlock *lock) {
    return atomic_exchange_explicit(&lock->state, SPINLOCK_FREE, memory_order_release) ==
           SPINLOCK_CONTENDED;
}

/* The slow path of lc_spinlock_acquire, out of line so that its fast path
 * stays one compare-and-swap and a return. */
[[gnu::noinline, gnu::cold]]
static void spinlock_wait(lc_spinlock *lock) {
    for (uint32_t spins = 0; spins < SPINLOCK_SPINS; spins++) {
        spin_pause();
        if (atomic_load_explicit(&lock->state, memory_order_relaxed) == SPINLOCK_FREE &&
            spinlock_take(lock))
            return;
    }
    while (atomic_exchange_explicit(&lock->state, SPINLOCK_CONTENDED, memory_order_acquire) !=
           SPINLOCK_FREE) {
        /* Returns at once when the word is no longer CONTENDED, and on a
         * signal; either way the exchange tries again. */
        (void)futex_wait_private((int32_t *)&lock->state, SPINLOCK_CONTENDED);
    }
}

void lc_spinlock_acquire(lc_spinlock *lock) {
    if (!spinlock_take(lock)) spinlock_wait(lock);
#ifdef LC_FAULTINJECT
    /* A chaos point with the lock held: a yield or spin here keeps every
     * thread that wants the lock waiting, so the heap's critical sections
     * last longer, and a fork or a signal comes in one more often. */
    lc_chaos_point();
#endif
}

void lc_spinlock_release(lc_spinlock *lock) {
    if (spinlock_free(lock)) (void)futex_wake_private((int32_t *)&lock->state, 1);
}

bool lc_spinlock_try_acquire(lc_spinlock *lock) {
    bool taken = spinlock_take(lock);
#ifdef LC_FAULTINJECT
    /* As in lc_spinlock_acquire, once the lock is taken: the heap's free
     * into an abandoned page takes it so, and other frees then find it
     * taken more often. */
    if (taken) lc_chaos_point();
#endif
    return taken;
}

bool lc_spinlock_release_quiet(lc_spinlock *lock) {
    return spinlock_free(lock);
}

void lc_spinlock_wake(lc_spinlock *lock) {
    (void)futex_wake_private((int32_t *)&lock->state, 1);
}

/* --- Mutex (futex-based, 3-state) --- */

void lc_mutex_lock(lc_mutex *m) {
    /* Fast path: uncontended */
    uint32_t expected = 0;
    if (atomic_compare_exchange_strong_explicit(&m->state, &expected, 1,
                                                memory_order_acquire, memory_order_relaxed)) {
        return;
    }

    /* Slow path: set to contended (2) and wait */
    while (atomic_exchange_explicit(&m->state, 2, memory_order_acquire) != 0) {
        futex_wait_private((int32_t *)&m->state, 2);
    }
}

void lc_mutex_unlock(lc_mutex *m) {
    uint32_t prev = atomic_fetch_sub_explicit(&m->state, 1, memory_order_release);
    if (prev == 2) {
        /* There were waiters — wake one */
        atomic_store_explicit(&m->state, 0, memory_order_release);
        futex_wake_private((int32_t *)&m->state, 1);
    }
}

bool lc_mutex_try_lock(lc_mutex *m) {
    uint32_t expected = 0;
    return atomic_compare_exchange_strong_explicit(&m->state, &expected, 1,
                                                   memory_order_acquire, memory_order_relaxed);
}

/* --- Condition Variable (sequence-counter futex) --- */

void lc_condvar_wait(lc_condvar *cv, lc_mutex *m) {
    uint32_t seq = atomic_load_explicit(&cv->seq, memory_order_acquire);
    lc_mutex_unlock(m);
    futex_wait_private((int32_t *)&cv->seq, (int32_t)seq);
    lc_mutex_lock(m);
}

void lc_condvar_signal(lc_condvar *cv) {
    atomic_fetch_add_explicit(&cv->seq, 1, memory_order_release);
    futex_wake_private((int32_t *)&cv->seq, 1);
}

void lc_condvar_broadcast(lc_condvar *cv) {
    atomic_fetch_add_explicit(&cv->seq, 1, memory_order_release);
    futex_wake_private((int32_t *)&cv->seq, 2147483647);
}

/* --- Read-Write Lock --- */

#define RWLOCK_WRITE_BIT 0x80000000u

void lc_rwlock_read_lock(lc_rwlock *rw) {
    for (;;) {
        uint32_t state = atomic_load_explicit(&rw->state, memory_order_acquire);
        if (state & RWLOCK_WRITE_BIT) {
            /* Writer holds lock — wait */
            futex_wait_private((int32_t *)&rw->state, (int32_t)state);
            continue;
        }
        uint32_t expected = state;
        if (atomic_compare_exchange_weak_explicit(&rw->state, &expected, state + 1,
                                                   memory_order_acquire, memory_order_relaxed)) {
            return;
        }
    }
}

void lc_rwlock_read_unlock(lc_rwlock *rw) {
    uint32_t prev = atomic_fetch_sub_explicit(&rw->state, 1, memory_order_release);
    if (prev == 1) {
        /* Last reader — wake a waiting writer */
        futex_wake_private((int32_t *)&rw->state, 1);
    }
}

void lc_rwlock_write_lock(lc_rwlock *rw) {
    for (;;) {
        uint32_t expected = 0;
        /* Strong CAS: it fails only when the lock is genuinely held (state != 0),
         * so `expected` is always non-zero on the wait path below. A weak CAS
         * could fail spuriously with state == 0, and futex_wait(&state, 0) on a
         * free lock would sleep with no unlock pending to wake it — a deadlock. */
        if (atomic_compare_exchange_strong_explicit(&rw->state, &expected, RWLOCK_WRITE_BIT,
                                                     memory_order_acquire, memory_order_relaxed)) {
            return;
        }
        /* Only sleep while the lock is still held with the value we observed.
         * If it was released between the CAS and here, futex_wait returns
         * immediately (value mismatch) and we retry. */
        futex_wait_private((int32_t *)&rw->state, (int32_t)expected);
    }
}

void lc_rwlock_write_unlock(lc_rwlock *rw) {
    atomic_store_explicit(&rw->state, 0, memory_order_release);
    /* Wake all — readers and writers compete */
    futex_wake_private((int32_t *)&rw->state, 2147483647);
}

/* --- Barrier --- */

void lc_barrier_init(lc_barrier *b, uint32_t thread_count) {
    atomic_store_explicit(&b->count, 0, memory_order_relaxed);
    atomic_store_explicit(&b->phase, 0, memory_order_relaxed);
    b->threshold = thread_count;
}

void lc_barrier_wait(lc_barrier *b) {
    uint32_t phase = atomic_load_explicit(&b->phase, memory_order_acquire);
    uint32_t old = atomic_fetch_add_explicit(&b->count, 1, memory_order_acq_rel);

    if (old + 1 == b->threshold) {
        /* Last thread — reset and advance phase */
        atomic_store_explicit(&b->count, 0, memory_order_relaxed);
        atomic_fetch_add_explicit(&b->phase, 1, memory_order_release);
        futex_wake_private((int32_t *)&b->phase, 2147483647);
    } else {
        /* Wait for phase to change */
        while (atomic_load_explicit(&b->phase, memory_order_acquire) == phase) {
            futex_wait_private((int32_t *)&b->phase, (int32_t)phase);
        }
    }
}

/* --- Once --- */

void lc_call_once(lc_once *once, lc_once_func func) {
    /* Fast path: already done */
    if (atomic_load_explicit(&once->state, memory_order_acquire) == 2) return;

    uint32_t expected = 0;
    if (atomic_compare_exchange_strong_explicit(&once->state, &expected, 1,
                                                memory_order_acquire, memory_order_relaxed)) {
        /* We won — run the function */
        func();
        atomic_store_explicit(&once->state, 2, memory_order_release);
        futex_wake_private((int32_t *)&once->state, 2147483647);
        return;
    }

    /* Another thread is running it — wait */
    while (atomic_load_explicit(&once->state, memory_order_acquire) != 2) {
        futex_wait_private((int32_t *)&once->state, 1);
    }
}

/* --- Thread-Local Storage --- */

static _Atomic(uint32_t) tls_next_key = 0;

bool lc_tls_key_create(lc_tls_key *key) {
    uint32_t k = atomic_fetch_add_explicit(&tls_next_key, 1, memory_order_relaxed);
    if (k >= LC_TLS_MAX_KEYS) return false;
    *key = k;
    return true;
}

/*
 * Each key's destructor, NULL for a key without one, and whether any key
 * has one: until then a thread's exit looks at no slot. A key is never
 * freed, so its destructor never changes once its create has stored it,
 * before the create returns the key: a thread that has the key to set
 * sees the destructor at its exit.
 */
static _Atomic(lc_tls_destructor) tls_destructors[LC_TLS_MAX_KEYS];
static _Atomic(bool) tls_any_destructor = false;

bool lc_tls_key_create_with_destructor(lc_tls_key *key, lc_tls_destructor destructor) {
    uint32_t k = atomic_fetch_add_explicit(&tls_next_key, 1, memory_order_relaxed);
    if (k >= LC_TLS_MAX_KEYS) return false;
    atomic_store_explicit(&tls_destructors[k], destructor, memory_order_release);
    if (destructor != NULL) atomic_store_explicit(&tls_any_destructor, true, memory_order_release);
    *key = k;
    return true;
}

/*
 * The destructors of the calling thread, from thread_entry, before it gives
 * its heap state back. Each pass goes through the keys in the order they
 * were created; for each key with a destructor whose slot is not NULL, it
 * sets the slot to NULL, then calls the destructor with what the slot held.
 * A destructor may allocate, free and use any key: a slot it sets again,
 * of a key already passed, gets the next pass, and the passes stop after
 * one that called no destructor, or after LC_TLS_DESTRUCTOR_ITERATIONS. A
 * value left then is dropped with the slots, as POSIX leaves it.
 *
 * The slots are in the thread's control block, which every thread of
 * lc_thread_create has from its first instruction, all NULL then.
 */
static void tls_run_destructors(void) {
    if (!atomic_load_explicit(&tls_any_destructor, memory_order_acquire)) return;
    for (uint32_t pass = 0; pass < LC_TLS_DESTRUCTOR_ITERATIONS; pass++) {
        uint32_t keys = atomic_load_explicit(&tls_next_key, memory_order_relaxed);
        if (keys > LC_TLS_MAX_KEYS) keys = LC_TLS_MAX_KEYS;
        bool called = false;
        for (uint32_t k = 0; k < keys; k++) {
            lc_tls_destructor destructor =
                atomic_load_explicit(&tls_destructors[k], memory_order_acquire);
            if (destructor == NULL) continue;
            void **slots = lc_tcb_self()->tls_slots;
            void *value = slots[k];
            if (value == NULL) continue;
            slots[k] = NULL;
            destructor(value);
            called = true;
        }
        if (!called) return;
    }
}

void lc_tls_set(lc_tls_key key, void *value) {
    if (key >= LC_TLS_MAX_KEYS) return;
    lc_tcb_self()->tls_slots[key] = value;
}

void *lc_tls_get(lc_tls_key key) {
    if (key >= LC_TLS_MAX_KEYS) return NULL;
    return lc_tcb_self()->tls_slots[key];
}
