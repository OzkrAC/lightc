/*
 * thread_internal.h — what src/thread.c gives the library's other sources
 * and its tests, and no program may use: the count of live threads of
 * lc_thread_create, and the hook that sets it right in a fork's child;
 * and the release of a spinlock in two halves, its wake apart.
 *
 * No lightc header declares these, so they are no public function, and
 * api/index.md has no row for them; liblightc.a defines them, as it does
 * the heap's hooks. A test reaches them by including "../src/thread_internal.h".
 */

#ifndef LIGHTC_SRC_THREAD_INTERNAL_H
#define LIGHTC_SRC_THREAD_INTERNAL_H

#include <stdint.h>
#include <lightc/thread.h>   /* lc_spinlock */

/*
 * The number of threads of lc_thread_create in this process that have not
 * yet passed their exit path's decrement. A create counts its thread
 * before the clone, so the thread can never be uncounted while it runs,
 * and a create whose clone fails takes it off again. A thread whose
 * function returns runs its TLS destructors, blocks every signal, gives
 * its heap state back, and only then takes itself off: so once the count
 * no longer holds a thread, that thread runs no more code of the program's
 * and takes no signal, not even a process-directed one under SIG_DFL. A
 * thread that ends itself with its own SYS_exit stays counted until a join
 * of its handle takes it off. The main thread, and children of
 * lc_kernel_clone or a raw clone, are never counted; in a fork's child the
 * forking thread is the child's main thread, and is not counted there
 * either, whichever thread it was in the parent.
 *
 * So 0 means that no lc_thread runs beside the caller, if the caller is
 * not one; an lc_thread that reads it counts itself. The count is never
 * below the number of lc_threads that may still run code of the program's
 * or take a signal: it is above it by the creates in progress, the threads
 * that have blocked every signal on their way out, and those that ended
 * themselves and wait for a join.
 */
[[nodiscard]] uint32_t lc_thread_live_count(void);

/*
 * The fork hook of the thread module: run in the child of lc_kernel_fork,
 * and of lc_kernel_clone without CLONE_VM, before anything else, as the
 * heap's lc_heap_fork_child is. The child has one thread, the one that
 * made the clone, so it sets the count to 0, and starts a new generation:
 * a thread counted before the fork, such as the forking thread itself when
 * it is an lc_thread, then never takes itself off, in its exit path or at
 * a join, so the count of the child holds only the threads it created.
 * src/process.c's fork_child is to call it through a weak reference, as
 * it calls the heap's, so that a program that links no thread.o, and has
 * no lc_thread, runs none.
 */
void lc_thread_fork_child(void);

/*
 * The release of an lc_spinlock in two halves, for a caller that holds
 * another lock as it releases this one and makes no system call under a
 * lock, as the heap's fork hooks are to: lc_spinlock_release is the two in
 * one.
 *
 * lc_spinlock_release_quiet releases `lock` as lc_spinlock_release does,
 * but makes no system call: it returns true when a thread may be asleep on
 * the lock, as the word was CONTENDED. The caller then owes that thread a
 * wake, and makes it with lc_spinlock_wake once it holds no other lock.
 * Until then the sleeper sleeps on, and any other thread may take the
 * lock, which is free: one that takes it and releases it before the wake
 * finds no CONTENDED and wakes nobody, and the thread the wake wakes stores
 * CONTENDED again if it finds the lock taken. In the child of a fork no
 * thread is asleep on the lock, as the parent's waiters are not copied, so
 * the child drops the wake.
 */
[[nodiscard]] bool lc_spinlock_release_quiet(lc_spinlock *lock);
void lc_spinlock_wake(lc_spinlock *lock);

#endif /* LIGHTC_SRC_THREAD_INTERNAL_H */
