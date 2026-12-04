#ifndef LIGHTC_THREAD_H
#define LIGHTC_THREAD_H

#include "types.h"
#include <stdatomic.h>

/*
 * Threading — built on raw clone syscall, no pthreads.
 *
 * Each thread gets its own mmap'd stack.
 * Join uses futex (kernel wakes us when the thread exits).
 *
 * Every sync object here is process-private: lc_spinlock, lc_mutex,
 * lc_condvar, lc_rwlock, lc_barrier and lc_once are for the threads of one
 * process. Each waits on a private futex when it sleeps, which only a
 * thread of the same process can wake: in MAP_SHARED memory that two
 * processes share, a waiter in one process is never woken by the other and
 * can block for ever. Between processes, use a futex of your own with the
 * shared flag (lc_kernel_futex_wait and lc_kernel_futex_wake).
 */

#define LC_DEFAULT_STACK_SIZE (1024 * 1024) /* 1 MiB */
#define LC_THREAD_MIN_STACK_SIZE (16 * 1024) /* the least lc_thread_create_with_stack takes */

/*
 * Get the least stack that a thread of lc_thread_create_with_stack gets on
 * this machine, in bytes: the larger of LC_THREAD_MIN_STACK_SIZE and twice
 * the AT_MINSIGSTKSZ of the auxiliary vector, the most a signal frame
 * takes here, so that a frame that a signal pushes on the thread's stack
 * takes at most half of it. That is 23904 bytes on an x86_64 machine with
 * AMX, whose AT_MINSIGSTKSZ is 11952, and more on an aarch64 one with a
 * large SME state; on a kernel that gives no AT_MINSIGSTKSZ, as x86_64's
 * before Linux 5.14, whose frames are small, it is
 * LC_THREAD_MIN_STACK_SIZE.
 *
 * LC_THREAD_MIN_STACK_SIZE stays a constant, the least stack_size that a
 * program may ask for on every machine, and the one a program can size
 * an array or a static assertion by; this is what a thread gets at run
 * time, as a smaller stack_size is raised to it. It makes no system call,
 * takes no lock and writes nothing.
 */
size_t lc_thread_min_stack_size(void);

/* Thread function signature: takes one argument, and returns the thread's
 * result, which lc_thread_join_result gives the joiner. */
typedef int32_t (*lc_thread_func)(void *arg);

typedef struct {
    int32_t          tid;         /* thread ID (set by kernel) */
    void            *stack_base;  /* mmap'd stack base */
    size_t           stack_size;  /* stack size in bytes */
    _Atomic(int32_t) alive;       /* tid while running, 0 when exited (cleared by kernel) */
} lc_thread;

/* Create a new thread running func(arg), on a stack of
 * LC_DEFAULT_STACK_SIZE, as lc_thread_create_with_stack makes one. value =
 * tid on success. When it fails, *thread is all zeros, and joining it
 * returns at once. */
[[nodiscard]] lc_result lc_thread_create(lc_thread *thread, lc_thread_func func, void *arg);

/*
 * Create a new thread with a custom stack size. value = tid on success.
 * stack_size is at least LC_THREAD_MIN_STACK_SIZE; one below
 * lc_thread_min_stack_size() is raised to it, and the stack is rounded up
 * to a whole number of pages. A smaller one, or one so large that the
 * mapping does not fit in a size_t, fails with LC_ERR_INVAL.
 *
 * lightc maps the stack itself, with a guard page below it, and the
 * mapping holds more beside it, none taken from stack_size: above the
 * stack, about 2.7 KiB of room for the thread's heap state, its control
 * block, which holds its TLS slots, and the block that keeps its result,
 * with no guard page between them and the stack's top; below its guard
 * page, the thread's alternate signal stack, which the thread sets with
 * sigaltstack before func runs, with a guard page of its own below it.
 * That stack is max(AT_MINSIGSTKSZ, 8 KiB) + 32 KiB, rounded up to a page,
 * and the crash handler of lc_on_crash runs on it, so it runs on an
 * overflow of the thread's stack too. As with lc_thread_create, a failed
 * create leaves *thread all zeros.
 */
[[nodiscard]] lc_result lc_thread_create_with_stack(lc_thread *thread, lc_thread_func func, void *arg,
                                 size_t stack_size);

/*
 * Wait for a thread to finish. Frees the thread's stack. The join of a
 * thread that ended itself with its own SYS_exit first gives back the heap
 * state the thread left in its control block, as the thread's return
 * would have: it takes the heap's lock and makes madvise, and munmap for a
 * segment it empties, and in a debug build may write a heap diagnostic. So
 * a signal handler that allocates must not interrupt such a join, as it
 * must not interrupt a heap call. A join in a fork's child, of a thread
 * created before the fork, gives back nothing: the fork did.
 */
void lc_thread_join(lc_thread *thread);

/*
 * Wait for a thread to finish, free its stack as lc_thread_join does, and
 * return what its function returned, in .value. The result is kept in a
 * block at the top of the thread's stack mapping, of either create, which
 * the join reads before it unmaps the mapping. A thread that ended itself
 * with its own SYS_exit returned nothing: it is joined all the same, with
 * the heap state it left, as lc_thread_join says, and the error is
 * LC_ERR_NODATA. A handle that holds no thread, because its
 * create failed or it was joined already, gives LC_ERR_SRCH at once, so
 * only the first join of a thread gets its result.
 */
[[nodiscard]] lc_result lc_thread_join_result(lc_thread *thread);

/*
 * Spinlock — spins, then sleeps on a private futex.
 * Good for short critical sections: a waiter spins for a few microseconds,
 * reading the word with PAUSE (x86_64) or YIELD (aarch64) between reads, and
 * takes the lock as soon as it is free; behind a holder that keeps it longer
 * it sleeps in the kernel instead, and the release that frees the lock wakes
 * one sleeper. So only contention makes a system call: a futex wait for the
 * waiter that sleeps, and a futex wake for the release it waits on.
 * Process-private, as every sync object here (see the top of this file).
 */

typedef struct {
    _Atomic(uint32_t) state; /* 0 = unlocked, 1 = locked, 2 = locked + a waiter may sleep */
} lc_spinlock;

#define LC_SPINLOCK_INIT { 0 }

/* Wait until the lock is acquired: spin for a few microseconds, then sleep
 * on the lock's futex until a release wakes this thread. */
void lc_spinlock_acquire(lc_spinlock *lock);

/* Release the lock, and wake one thread asleep on it if there is one. */
void lc_spinlock_release(lc_spinlock *lock);

/* Try to acquire without blocking. Returns true if acquired. */
bool lc_spinlock_try_acquire(lc_spinlock *lock);

/*
 * Mutex — futex-based, sleeps on contention.
 * Good for all critical section lengths. Prefer over spinlock unless
 * the critical section is known to be very short (<100ns).
 * Process-private, as every sync object here (see the top of this file).
 */

typedef struct {
    _Atomic(uint32_t) state; /* 0 = unlocked, 1 = locked, 2 = locked + waiters */
} lc_mutex;

#define LC_MUTEX_INIT { 0 }

/* Wait until the mutex is acquired. */
void lc_mutex_lock(lc_mutex *m);

/* Release the mutex. */
void lc_mutex_unlock(lc_mutex *m);

/* Try to acquire without blocking. Returns true if acquired. */
bool lc_mutex_try_lock(lc_mutex *m);

/*
 * Condition Variable — futex-based.
 * Always use with a mutex. Callers must re-check their predicate after wait.
 */

typedef struct {
    _Atomic(uint32_t) seq; /* sequence counter */
} lc_condvar;

#define LC_CONDVAR_INIT { 0 }

/* Release mutex, sleep until signaled, re-acquire mutex. */
void lc_condvar_wait(lc_condvar *cv, lc_mutex *m);

/* Wake one waiting thread. */
void lc_condvar_signal(lc_condvar *cv);

/* Wake all waiting threads. */
void lc_condvar_broadcast(lc_condvar *cv);

/*
 * Read-Write Lock — futex-based.
 * Multiple readers OR one writer.
 */

typedef struct {
    _Atomic(uint32_t) state; /* bit 31 = write-locked, bits 0-30 = reader count */
} lc_rwlock;

#define LC_RWLOCK_INIT { 0 }

/* Wait until the lock is held for reading. */
void lc_rwlock_read_lock(lc_rwlock *rw);

/* Release a hold for reading. */
void lc_rwlock_read_unlock(lc_rwlock *rw);

/* Wait until the lock is held for writing. */
void lc_rwlock_write_lock(lc_rwlock *rw);

/* Release the hold for writing. */
void lc_rwlock_write_unlock(lc_rwlock *rw);

/*
 * Barrier — N threads must arrive before any proceed.
 */

typedef struct {
    _Atomic(uint32_t) count;
    _Atomic(uint32_t) phase;
    uint32_t          threshold;
} lc_barrier;

/* Set up a barrier for `thread_count` threads. */
void lc_barrier_init(lc_barrier *b, uint32_t thread_count);

/* Wait until every thread of the barrier has arrived. */
void lc_barrier_wait(lc_barrier *b);

/*
 * Once — thread-safe one-time initialization.
 */

typedef struct {
    _Atomic(uint32_t) state; /* 0 = pending, 1 = running, 2 = done */
} lc_once;

#define LC_ONCE_INIT { 0 }

typedef void (*lc_once_func)(void);

/* Call `func` once for `once`: other callers wait until it has returned. */
void lc_call_once(lc_once *once, lc_once_func func);

/*
 * Thread-Local Storage — keyed per-thread data.
 * Every slot of a new thread is NULL, even when the kernel gave it the id of
 * a thread that has exited.
 */

#define LC_TLS_MAX_KEYS 64

typedef uint32_t lc_tls_key;

/* Allocate a new TLS key. Returns true on success. */
bool lc_tls_key_create(lc_tls_key *key);

/* Set per-thread value for a key. */
void lc_tls_set(lc_tls_key key, void *value);

/* Get per-thread value for a key. Returns NULL if unset or key invalid. */
void *lc_tls_get(lc_tls_key key);

/*
 * TLS destructors. When the function of a thread of lc_thread_create
 * returns, before the thread gives its heap state back, each key that has
 * a destructor and a value other than NULL in that thread has its value
 * set to NULL and its destructor called with the value, key by key in the
 * order the keys were created. A destructor may allocate, free and set any
 * key. A value it sets for a key with a destructor is destroyed in turn,
 * later in the same pass or in another pass over the keys, for at most
 * LC_TLS_DESTRUCTOR_ITERATIONS passes, as POSIX allows; one still set after
 * the last is dropped. No destructor runs for a thread that
 * lc_thread_create did not start, such as the main thread, whose end ends
 * the process, or a child of lc_kernel_clone, nor for one that ends itself
 * with its own SYS_exit.
 */
#define LC_TLS_DESTRUCTOR_ITERATIONS 4

/* What runs a key's value at a thread's exit; it is never called with NULL. */
typedef void (*lc_tls_destructor)(void *value);

/* Allocate a new TLS key whose destructor runs at a thread's exit, for each
 * thread that holds a value for it. Returns true on success, false when
 * every key is taken. A NULL destructor makes a key as lc_tls_key_create
 * does. */
[[nodiscard]] bool lc_tls_key_create_with_destructor(lc_tls_key *key, lc_tls_destructor destructor);

#endif /* LIGHTC_THREAD_H */
