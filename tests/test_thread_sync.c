/*
 * test_thread_sync.c — tests for lightc mutex, condvar, rwlock,
 *                       barrier, once, and TLS primitives.
 */

#include "test.h"
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include <lightc/format.h>            /* the spinlock's tests: a /proc path */
#include "../src/thread_internal.h"   /* lc_spinlock_release_quiet, lc_spinlock_wake */

/* ===== Mutex: basic lock/unlock ===== */

static void test_mutex_lock_unlock(void) {
    lc_mutex m = LC_MUTEX_INIT;

    lc_mutex_lock(&m);
    lc_mutex_unlock(&m);

    /* Lock again to verify it can be reacquired after unlock */
    lc_mutex_lock(&m);
    lc_mutex_unlock(&m);

    TEST_ASSERT(1);
}

/* ===== Mutex: try_lock ===== */

static lc_mutex try_mutex = LC_MUTEX_INIT;
static _Atomic(int32_t) try_mutex_result;

static int32_t try_mutex_thread(void *arg) {
    (void)arg;
    /* Main thread holds the lock, so try_lock should fail */
    bool got_it = lc_mutex_try_lock(&try_mutex);
    atomic_store(&try_mutex_result, got_it ? 1 : 0);
    if (got_it) {
        lc_mutex_unlock(&try_mutex);
    }
    return 0;
}

static void test_mutex_try_lock(void) {
    try_mutex = (lc_mutex)LC_MUTEX_INIT;
    atomic_store(&try_mutex_result, -1);

    /* Lock the mutex */
    lc_mutex_lock(&try_mutex);

    /* Spawn thread that tries to acquire */
    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, try_mutex_thread, NULL));
    lc_thread_join(&t);

    /* Child should have failed */
    TEST_ASSERT_EQ(atomic_load(&try_mutex_result), 0);

    lc_mutex_unlock(&try_mutex);

    /* Now try_lock should succeed */
    TEST_ASSERT(lc_mutex_try_lock(&try_mutex));
    lc_mutex_unlock(&try_mutex);
}

/* ===== Mutex: contention ===== */

#define MUTEX_THREADS    4
#define MUTEX_INCS       10000

static lc_mutex contention_mutex = LC_MUTEX_INIT;
static int32_t  mutex_counter;

static int32_t mutex_increment(void *arg) {
    (void)arg;
    for (int i = 0; i < MUTEX_INCS; i++) {
        lc_mutex_lock(&contention_mutex);
        mutex_counter++;
        lc_mutex_unlock(&contention_mutex);
    }
    return 0;
}

static void test_mutex_contention(void) {
    lc_thread threads[MUTEX_THREADS];
    contention_mutex = (lc_mutex)LC_MUTEX_INIT;
    mutex_counter = 0;

    for (int i = 0; i < MUTEX_THREADS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&threads[i], mutex_increment, NULL));
    }

    for (int i = 0; i < MUTEX_THREADS; i++) {
        lc_thread_join(&threads[i]);
    }

    TEST_ASSERT_EQ(mutex_counter, MUTEX_THREADS * MUTEX_INCS);
}

/* ===== Condvar: signal ===== */

static lc_mutex    cv_mutex = LC_MUTEX_INIT;
static lc_condvar  cv       = LC_CONDVAR_INIT;
static int32_t     cv_flag;
static _Atomic(int32_t) cv_consumer_saw;

static int32_t condvar_consumer(void *arg) {
    (void)arg;
    lc_mutex_lock(&cv_mutex);
    while (cv_flag == 0) {
        lc_condvar_wait(&cv, &cv_mutex);
    }
    atomic_store(&cv_consumer_saw, cv_flag);
    lc_mutex_unlock(&cv_mutex);
    return 0;
}

static void test_condvar_signal(void) {
    cv_mutex = (lc_mutex)LC_MUTEX_INIT;
    cv       = (lc_condvar)LC_CONDVAR_INIT;
    cv_flag  = 0;
    atomic_store(&cv_consumer_saw, 0);

    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, condvar_consumer, NULL));

    /* Give consumer time to start waiting */
    lc_time_sleep_milliseconds(20);

    /* Set the flag and signal */
    lc_mutex_lock(&cv_mutex);
    cv_flag = 42;
    lc_condvar_signal(&cv);
    lc_mutex_unlock(&cv_mutex);

    lc_thread_join(&t);

    TEST_ASSERT_EQ(atomic_load(&cv_consumer_saw), 42);
}

/* ===== RWLock: multiple readers ===== */

#define RW_READERS 4

static lc_rwlock rw = LC_RWLOCK_INIT;
static _Atomic(int32_t) readers_inside;
static _Atomic(int32_t) max_readers_seen;

static int32_t rwlock_reader(void *arg) {
    (void)arg;
    lc_rwlock_read_lock(&rw);

    int32_t cur = atomic_fetch_add(&readers_inside, 1) + 1;

    /* Track the maximum number of concurrent readers */
    int32_t prev_max = atomic_load(&max_readers_seen);
    while (cur > prev_max) {
        if (atomic_compare_exchange_weak(&max_readers_seen, &prev_max, cur)) {
            break;
        }
    }

    /* Hold the lock briefly so other readers can overlap */
    lc_time_sleep_milliseconds(30);

    atomic_fetch_sub(&readers_inside, 1);
    lc_rwlock_read_unlock(&rw);
    return 0;
}

static void test_rwlock_multiple_readers(void) {
    rw = (lc_rwlock)LC_RWLOCK_INIT;
    atomic_store(&readers_inside, 0);
    atomic_store(&max_readers_seen, 0);

    lc_thread threads[RW_READERS];
    for (int i = 0; i < RW_READERS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&threads[i], rwlock_reader, NULL));
    }

    for (int i = 0; i < RW_READERS; i++) {
        lc_thread_join(&threads[i]);
    }

    /* At least 2 readers should have been inside concurrently */
    TEST_ASSERT(atomic_load(&max_readers_seen) >= 2);
}

/* ===== RWLock: writer excludes readers ===== */

static lc_rwlock  rw_excl = LC_RWLOCK_INIT;
static _Atomic(int32_t) reader_entered;
static _Atomic(int32_t) writer_released;

static int32_t rwlock_blocked_reader(void *arg) {
    (void)arg;
    /* Try to read-lock while writer holds it */
    lc_rwlock_read_lock(&rw_excl);
    /* If we get here, the writer must have released */
    atomic_store(&reader_entered, atomic_load(&writer_released));
    lc_rwlock_read_unlock(&rw_excl);
    return 0;
}

static void test_rwlock_writer_excludes(void) {
    rw_excl = (lc_rwlock)LC_RWLOCK_INIT;
    atomic_store(&reader_entered, 0);
    atomic_store(&writer_released, 0);

    /* Writer acquires lock */
    lc_rwlock_write_lock(&rw_excl);

    /* Spawn reader — it should block */
    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, rwlock_blocked_reader, NULL));

    lc_time_sleep_milliseconds(20);

    /* Reader should not have entered yet */
    TEST_ASSERT_EQ(atomic_load(&reader_entered), 0);

    /* Release writer */
    atomic_store(&writer_released, 1);
    lc_rwlock_write_unlock(&rw_excl);

    lc_thread_join(&t);

    /* Reader should have entered only after writer released */
    TEST_ASSERT_EQ(atomic_load(&reader_entered), 1);
}

/* ===== RWLock: writer contention (liveness + mutual exclusion) =====
 *
 * Drives the write-lock acquire path (CAS + futex) under heavy contention: many
 * writers repeatedly take the write lock, mutate a NON-atomic counter, and
 * release. If write_lock could sleep on a free lock (the H5 spurious-CAS
 * deadlock) the run would hang; if mutual exclusion were broken the unguarded
 * counter would lose increments and end up short.
 */
#define RW_WRITERS 4
#define RW_INCS    20000

static lc_rwlock rw_contend = LC_RWLOCK_INIT;
static int64_t   rw_guarded_counter;   /* protected by rw_contend's write lock */

static int32_t rwlock_writer(void *arg) {
    (void)arg;
    for (int i = 0; i < RW_INCS; i++) {
        lc_rwlock_write_lock(&rw_contend);
        rw_guarded_counter++;          /* exclusive — deliberately non-atomic */
        lc_rwlock_write_unlock(&rw_contend);
    }
    return 0;
}

static void test_rwlock_writer_contention(void) {
    rw_contend = (lc_rwlock)LC_RWLOCK_INIT;
    rw_guarded_counter = 0;

    lc_thread threads[RW_WRITERS];
    for (int i = 0; i < RW_WRITERS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&threads[i], rwlock_writer, NULL));
    }
    for (int i = 0; i < RW_WRITERS; i++) {
        lc_thread_join(&threads[i]);
    }

    /* Every increment happened exactly once under exclusive access. */
    TEST_ASSERT_EQ(rw_guarded_counter, (int64_t)RW_WRITERS * RW_INCS);

    /* The lock is fully released and immediately re-acquirable. */
    lc_rwlock_write_lock(&rw_contend);
    lc_rwlock_write_unlock(&rw_contend);
}

/* ===== Barrier: sync ===== */

#define BARRIER_THREADS 4

static lc_barrier barrier;
static _Atomic(int32_t) barrier_counter;
static _Atomic(int32_t) barrier_post_values[BARRIER_THREADS];

static int32_t barrier_thread(void *arg) {
    int idx = (int)(intptr_t)arg;

    /* Increment counter before the barrier */
    atomic_fetch_add(&barrier_counter, 1);

    /* Wait for all threads */
    lc_barrier_wait(&barrier);

    /* After barrier, all threads should see counter == BARRIER_THREADS */
    atomic_store(&barrier_post_values[idx], atomic_load(&barrier_counter));
    return 0;
}

static void test_barrier_sync(void) {
    atomic_store(&barrier_counter, 0);
    for (int i = 0; i < BARRIER_THREADS; i++) {
        atomic_store(&barrier_post_values[i], 0);
    }
    lc_barrier_init(&barrier, BARRIER_THREADS);

    lc_thread threads[BARRIER_THREADS];
    for (int i = 0; i < BARRIER_THREADS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&threads[i], barrier_thread, (void *)(intptr_t)i));
    }

    for (int i = 0; i < BARRIER_THREADS; i++) {
        lc_thread_join(&threads[i]);
    }

    /* Every thread should have seen counter == BARRIER_THREADS after the barrier */
    for (int i = 0; i < BARRIER_THREADS; i++) {
        TEST_ASSERT_EQ(atomic_load(&barrier_post_values[i]), BARRIER_THREADS);
    }
}

/* ===== Once: single execution ===== */

#define ONCE_THREADS 8

static lc_once once_flag = LC_ONCE_INIT;
static _Atomic(int32_t) once_counter;

static void once_init_func(void) {
    atomic_fetch_add(&once_counter, 1);
}

static int32_t once_thread(void *arg) {
    (void)arg;
    lc_call_once(&once_flag, once_init_func);
    return 0;
}

static void test_once_single_execution(void) {
    once_flag = (lc_once)LC_ONCE_INIT;
    atomic_store(&once_counter, 0);

    lc_thread threads[ONCE_THREADS];
    for (int i = 0; i < ONCE_THREADS; i++) {
        TEST_ASSERT_OK(lc_thread_create(&threads[i], once_thread, NULL));
    }

    for (int i = 0; i < ONCE_THREADS; i++) {
        lc_thread_join(&threads[i]);
    }

    /* Function should have been called exactly once */
    TEST_ASSERT_EQ(atomic_load(&once_counter), 1);
}

/* ===== TLS: isolation between threads ===== */

static lc_tls_key tls_key;
static _Atomic(intptr_t) child_tls_value;

static int32_t tls_child_thread(void *arg) {
    (void)arg;

    /* Set the TLS key to a different value in the child */
    lc_tls_set(tls_key, (void *)(intptr_t)0xBBBB);
    atomic_store(&child_tls_value, (intptr_t)lc_tls_get(tls_key));

    return 0;
}

static void test_tls_isolation(void) {
    atomic_store(&child_tls_value, 0);

    bool ok = lc_tls_key_create(&tls_key);
    TEST_ASSERT(ok);

    /* Main thread sets value */
    lc_tls_set(tls_key, (void *)(intptr_t)0xAAAA);

    /* Verify main thread can read it back */
    TEST_ASSERT_EQ((intptr_t)lc_tls_get(tls_key), (intptr_t)0xAAAA);

    /* Spawn child that sets the same key to a different value */
    lc_thread t;
    TEST_ASSERT_OK(lc_thread_create(&t, tls_child_thread, NULL));
    lc_thread_join(&t);

    /* Child should have seen its own value */
    TEST_ASSERT_EQ(atomic_load(&child_tls_value), (intptr_t)0xBBBB);

    /* Main thread's value should be unchanged */
    TEST_ASSERT_EQ((intptr_t)lc_tls_get(tls_key), (intptr_t)0xAAAA);
}

/* ===== Spinlock: spins, then sleeps on a private futex =====
 *
 * lc_spinlock's word is 0 when free, 1 when held, and 2 when held with a
 * waiter that may be asleep on it as a private futex: only a waiter stores
 * 2, as it goes to sleep, after it has spun for a few microseconds, and
 * only a release that finds 2 makes a system call, a futex wake of one
 * waiter. These tests check the states, that waiters behind a long hold
 * sleep instead of spinning, that no wake is lost under contention, and
 * the two halves of the release that src/thread_internal.h gives the
 * heap's fork hooks.
 */

#define CLOCK_THREAD_CPUTIME_ID 3   /* <linux/time.h>: the calling thread's CPU time */

/* The state letter of thread tid of this process, from field 3 of
 * /proc/self/task/<tid>/stat, as 'R' or 'S', or 0 when it cannot be read. */
static char spinlock_thread_state(int32_t tid) {
    char path[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/task/");
    lc_format_add_signed(&f, tid);
    lc_format_add_text(&f, "/stat");
    lc_format_finish(&f);
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return 0;
    char text[512];
    lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text);
    lc_kernel_close_file((int32_t)fd);
    /* "tid (comm) S ...": the name may hold ") ", so the last ')' ends it. */
    lc_sysret close = -1;
    for (lc_sysret i = 0; i < n; i++)
        if (text[i] == ')') close = i;
    if (close < 0 || close + 2 >= n) return 0;
    return text[close + 2];
}

/* The states, and try_acquire: one compare-and-swap of 0 to 1. */
static void test_spinlock_states_and_try_acquire(void) {
    lc_spinlock lock = LC_SPINLOCK_INIT;
    TEST_ASSERT_EQ(sizeof(lc_spinlock), sizeof(uint32_t));
    TEST_ASSERT_EQ(atomic_load(&lock.state), 0u);

    lc_spinlock_acquire(&lock);
    TEST_ASSERT_EQ(atomic_load(&lock.state), 1u);    /* taken with no waiter */
    TEST_ASSERT(!lc_spinlock_try_acquire(&lock));
    TEST_ASSERT_EQ(atomic_load(&lock.state), 1u);    /* a failed try writes nothing */
    lc_spinlock_release(&lock);
    TEST_ASSERT_EQ(atomic_load(&lock.state), 0u);

    TEST_ASSERT(lc_spinlock_try_acquire(&lock));
    TEST_ASSERT_EQ(atomic_load(&lock.state), 1u);
    lc_spinlock_release(&lock);
    TEST_ASSERT_EQ(atomic_load(&lock.state), 0u);

    /* Held with a waiter asleep: a try fails and leaves the 2, and the
     * release frees the lock, with a wake that here finds nobody. */
    atomic_store(&lock.state, 2u);
    TEST_ASSERT(!lc_spinlock_try_acquire(&lock));
    TEST_ASSERT_EQ(atomic_load(&lock.state), 2u);
    lc_spinlock_release(&lock);
    TEST_ASSERT_EQ(atomic_load(&lock.state), 0u);
    TEST_ASSERT(lc_spinlock_try_acquire(&lock));
    lc_spinlock_release(&lock);
}

/*
 * 8 waiters behind a holder that sleeps 50 ms: each spins for a few
 * microseconds and then sleeps, so all 8 together take under 5 ms of CPU,
 * where a lock that only spun took 50 ms or more each, as many CPUs as
 * they had. Each waiter reads its own CPU time from the kernel's accounting
 * of its thread, CLOCK_THREAD_CPUTIME_ID, just before it calls acquire and
 * just after its release, and adds the difference to the total: so the
 * total holds the spin, the sleep and wake, the take and the release, the
 * futex calls among them, and no thread's start or exit, nor any of the
 * holder, which is the test's own thread and reads no clock of its own.
 * Under qemu-user the clock is the host thread's, which counts the
 * emulator's own work too.
 */
#define SLEEPY_WAITERS      8
#define SLEEPY_HOLD_MS      50
#define SLEEPY_CPU_BOUND_NS 5000000

static lc_spinlock      sleepy_lock = LC_SPINLOCK_INIT;
static _Atomic(int32_t) sleepy_started;    /* waiters about to call acquire */
static _Atomic(int32_t) sleepy_released;   /* the holder is about to release */
static _Atomic(int32_t) sleepy_early;      /* waiters that took the lock before that */
static _Atomic(int32_t) sleepy_no_clock;   /* waiters whose clock read 0 */
static _Atomic(int64_t) sleepy_cpu_ns;
static int32_t          sleepy_inside;     /* under sleepy_lock */

static int32_t sleepy_waiter(void *arg) {
    (void)arg;
    int64_t before = lc_time_now_ns(CLOCK_THREAD_CPUTIME_ID);
    atomic_fetch_add(&sleepy_started, 1);
    lc_spinlock_acquire(&sleepy_lock);
    if (atomic_load(&sleepy_released) == 0) atomic_fetch_add(&sleepy_early, 1);
    sleepy_inside++;
    lc_spinlock_release(&sleepy_lock);
    int64_t after = lc_time_now_ns(CLOCK_THREAD_CPUTIME_ID);
    if (before <= 0 || after <= 0) atomic_fetch_add(&sleepy_no_clock, 1);
    atomic_fetch_add(&sleepy_cpu_ns, after - before);
    return 0;
}

static void test_spinlock_waiters_sleep_behind_a_long_hold(void) {
    lc_spinlock_acquire(&sleepy_lock);
    lc_thread threads[SLEEPY_WAITERS];
    int32_t created = 0;
    while (created < SLEEPY_WAITERS &&
           lc_thread_create(&threads[created], sleepy_waiter, NULL).error == 0)
        created++;
    TEST_ASSERT_EQ(created, SLEEPY_WAITERS);

    /* The hold starts once every waiter is about to call acquire. */
    int64_t start = lc_time_start_timer();
    while (atomic_load(&sleepy_started) < created && lc_time_elapsed_milliseconds(start) < 5000)
        lc_time_sleep_milliseconds(1);
    TEST_ASSERT_EQ(atomic_load(&sleepy_started), created);
    lc_time_sleep_milliseconds(SLEEPY_HOLD_MS);
    atomic_store(&sleepy_released, 1);
    lc_spinlock_release(&sleepy_lock);
    for (int32_t i = 0; i < created; i++) lc_thread_join(&threads[i]);

    int64_t cpu = atomic_load(&sleepy_cpu_ns);
    _test_print_text("  ");
    lc_print_signed(TEST_FD, created);
    _test_print_text(" waiters behind a 50 ms hold: ");
    lc_print_signed(TEST_FD, cpu / 1000);
    _test_print_text(" us of CPU in all; bound 5000 us\n");
    TEST_ASSERT_EQ(sleepy_inside, created);
    TEST_ASSERT_EQ(atomic_load(&sleepy_early), 0);
    TEST_ASSERT_EQ(atomic_load(&sleepy_no_clock), 0);
    TEST_ASSERT(cpu > 0);
    TEST_ASSERT(cpu < SLEEPY_CPU_BOUND_NS);
}

/*
 * No lost wake-up: STRESS_THREADS threads, twice the 4 CPUs of CI's
 * runners, each take and release the lock STRESS_ROUNDS times around a
 * counter that only the lock guards, read and written back in two steps.
 * Every STRESS_YIELD_EVERY-th hold of each yields the CPU with the lock
 * held, so that others spin out and sleep, and the word reaches 2; the
 * holder notes when it sees 2 there. The test waits for every thread to
 * finish, and a thread asleep with nobody to wake it never does: it fails
 * then, naming how many are left, before the joins that would wait for
 * ever. It takes 30 ms on 4 CPUs and 50 ms on 2. In the faultinject build
 * with LC_CHAOS set, the chaos point in each acquire yields or spins with
 * the lock held, which serializes about 25 us an acquire: 20000 rounds took
 * 3.9 s there, on 4 CPUs as on 2, so that build runs a quarter of them.
 */
#define STRESS_THREADS     8
#ifdef LC_FAULTINJECT
#define STRESS_ROUNDS      5000
#else
#define STRESS_ROUNDS      20000
#endif
#define STRESS_YIELD_EVERY 64
#define STRESS_WAIT_MS     8000

static lc_spinlock      stress_lock = LC_SPINLOCK_INIT;
static int64_t          stress_counter;          /* under stress_lock */
static _Atomic(int32_t) stress_saw_contended;
static _Atomic(int32_t) stress_finished;

static int32_t stress_worker(void *arg) {
    (void)arg;
    for (int32_t round = 0; round < STRESS_ROUNDS; round++) {
        lc_spinlock_acquire(&stress_lock);
        int64_t counter = stress_counter;
        if (round % STRESS_YIELD_EVERY == 0) (void)lc_syscall0(SYS_sched_yield);
        stress_counter = counter + 1;
        if (atomic_load_explicit(&stress_lock.state, memory_order_relaxed) == 2u)
            atomic_store_explicit(&stress_saw_contended, 1, memory_order_relaxed);
        lc_spinlock_release(&stress_lock);
    }
    atomic_fetch_add(&stress_finished, 1);
    return 0;
}

static void test_spinlock_stress_loses_no_wake(void) {
    lc_thread threads[STRESS_THREADS];
    int32_t created = 0;
    while (created < STRESS_THREADS &&
           lc_thread_create(&threads[created], stress_worker, NULL).error == 0)
        created++;
    TEST_ASSERT_EQ(created, STRESS_THREADS);

    int64_t start = lc_time_start_timer();
    while (atomic_load(&stress_finished) < created &&
           lc_time_elapsed_milliseconds(start) < STRESS_WAIT_MS)
        lc_time_sleep_milliseconds(1);
    int32_t left = created - atomic_load(&stress_finished);
    if (left != 0) {
        _test_print_text("  threads that never finished: ");
        lc_print_signed(TEST_FD, left);
        lc_print_newline(TEST_FD);
    }
    TEST_REQUIRE(left == 0);
    for (int32_t i = 0; i < created; i++) lc_thread_join(&threads[i]);

    TEST_ASSERT_EQ(stress_counter, (int64_t)created * STRESS_ROUNDS);
    TEST_ASSERT_EQ(atomic_load(&stress_lock.state), 0u);
    TEST_ASSERT_EQ(atomic_load(&stress_saw_contended), 1);   /* the futex path ran */
}

/*
 * The release in two halves: lc_spinlock_release_quiet frees the lock and
 * says that a waiter sleeps on it, without waking it; the sleeper sleeps
 * on, while the lock can be taken and released with no wake; and
 * lc_spinlock_wake then wakes it, and it takes the lock.
 */
static lc_spinlock      quiet_lock = LC_SPINLOCK_INIT;
static _Atomic(int32_t) quiet_taken;

static int32_t quiet_waiter(void *arg) {
    (void)arg;
    lc_spinlock_acquire(&quiet_lock);
    atomic_store(&quiet_taken, 1);
    lc_spinlock_release(&quiet_lock);
    return 0;
}

static void test_spinlock_quiet_release_leaves_the_wake_to_the_caller(void) {
    lc_spinlock_acquire(&quiet_lock);
    lc_thread t;
    TEST_REQUIRE_OK(lc_thread_create(&t, quiet_waiter, NULL));

    /* Until the waiter has stored 2 and sleeps in the kernel. */
    bool asleep = false;
    for (int64_t start = lc_time_start_timer(); lc_time_elapsed_milliseconds(start) < 5000;) {
        if (atomic_load(&quiet_lock.state) == 2u && spinlock_thread_state(t.tid) == 'S') {
            asleep = true;
            break;
        }
        lc_time_sleep_milliseconds(1);
    }
    TEST_ASSERT(asleep);

    TEST_ASSERT(lc_spinlock_release_quiet(&quiet_lock));     /* a wake is owed */
    TEST_ASSERT_EQ(atomic_load(&quiet_lock.state), 0u);
    TEST_ASSERT(lc_spinlock_try_acquire(&quiet_lock));       /* free meanwhile */
    TEST_ASSERT(!lc_spinlock_release_quiet(&quiet_lock));    /* held as 1: none owed */
    lc_time_sleep_milliseconds(20);
    TEST_ASSERT_EQ(atomic_load(&quiet_taken), 0);            /* still asleep */
    TEST_ASSERT_EQ(spinlock_thread_state(t.tid), 'S');

    lc_spinlock_wake(&quiet_lock);
    lc_thread_join(&t);
    TEST_ASSERT_EQ(atomic_load(&quiet_taken), 1);
    TEST_ASSERT_EQ(atomic_load(&quiet_lock.state), 0u);
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */

    /* Mutex */
    TEST_RUN(test_mutex_lock_unlock);
    TEST_RUN(test_mutex_try_lock);
    TEST_RUN(test_mutex_contention);

    /* Condvar */
    TEST_RUN(test_condvar_signal);

    /* RWLock */
    TEST_RUN(test_rwlock_multiple_readers);
    TEST_RUN(test_rwlock_writer_excludes);
    TEST_RUN(test_rwlock_writer_contention);

    /* Barrier */
    TEST_RUN(test_barrier_sync);

    /* Once */
    TEST_RUN(test_once_single_execution);

    /* TLS */
    TEST_RUN(test_tls_isolation);

    /* Spinlock */
    TEST_RUN(test_spinlock_states_and_try_acquire);
    TEST_RUN(test_spinlock_waiters_sleep_behind_a_long_hold);
    TEST_RUN(test_spinlock_stress_loses_no_wake);
    TEST_RUN(test_spinlock_quiet_release_leaves_the_wake_to_the_caller);

    return test_main();
}
