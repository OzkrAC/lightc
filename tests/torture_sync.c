/*
 * torture_sync — the synchronization primitives of <lightc/thread.h> under
 * invariant checks, for as long as LIGHTC_TORTURE_SECONDS says.
 *
 * One test for each primitive: lc_spinlock, lc_mutex, lc_condvar,
 * lc_rwlock, lc_barrier and lc_once. Each takes a sixth of the run and
 * spends it in rounds: a round starts up to four threads, which make a
 * fixed number of operations each, and the main thread joins them and
 * checks the exact totals the round must leave. Each round draws its own
 * shape from the run's seed: how many threads, two pairs of threads on two
 * objects or all of them on one, how often a hold is long, and whether the
 * main thread interrupts the threads with signals. What each test checks:
 *
 *   lc_spinlock, lc_mutex: one holder at a time, as a counter of holders
 *   that each holder raises and lowers and must find 0 and 1; eight words
 *   on two cache lines that each holder finds all equal to the count of
 *   holds so far and writes all with the next, forwards or backwards, so
 *   that a holder that saw a write of the last holder's but not another,
 *   as a weak release or acquire on arm64 could let it, sees them torn;
 *   and at the end of the round, the count of holds exact. Most holds are
 *   short, so that waiters take the lock as they spin; some last a few
 *   microseconds, some yield the CPU, and some sleep for tens of
 *   microseconds, long enough that the spinlock's waiters spin out and
 *   sleep on its futex. Some acquires are tries first, and some releases of
 *   the spinlock are its two halves of src/thread_internal.h, the quiet
 *   release and the wake a moment later. The test fails unless some hold
 *   found the lock's word marked with a sleeper, so the sleeping path ran.
 *
 *   lc_condvar: producers hand numbered items to consumers through a queue
 *   that a mutex guards, with a condvar for "not empty" and one for "not
 *   full", which they signal or broadcast, inside the mutex or after it.
 *   Each item comes out once, each producer's in order, and the round's
 *   sums are exact. In a pair, the queue holds one item, so each side waits
 *   for the other at every item, and a lost wake-up leaves both asleep for
 *   ever. lc_condvar has no wait with a time limit, so none is tested.
 *
 *   lc_rwlock: readers and writers at once, as counters of the readers and
 *   writers inside: a reader must find no writer, a writer no reader and
 *   no other writer, before and after its hold; readers check the guarded
 *   words, writers write them, and the count of writes is exact. The test
 *   fails unless two readers were ever in at once.
 *
 *   lc_barrier: thousands of generations of one barrier, which each round
 *   initializes again. Before each wait a thread writes the generation in
 *   its slot of that generation's row; after it, every thread's slot of the
 *   row must hold the generation, so no thread left before all came.
 *
 *   lc_once: batches of 64 fresh lc_onces, which every thread calls in turn,
 *   all at once, with a function that counts its runs and writes a value;
 *   some of its runs yield or sleep, so that the other callers sleep on the
 *   once. Each must run once, and each caller must see its value as
 *   lc_call_once returns.
 *
 * A breach of an invariant stops the round, and the test fails with a line
 * that says which, where and what was seen. A lost wake-up shows as a
 * round that stops: the main thread samples the threads' counts of
 * operations, and when none has moved for WATCHDOG_MS, the test fails with
 * the primitive's words and each thread's count, what it was doing and its
 * state in the kernel (/proc/self/task/TID/stat and wchan), and the
 * round's shape. Every round has a fixed amount of work, so a thread that
 * starves only waits for the others to finish theirs.
 *
 * The signals, in half the rounds: every few hundred microseconds the main
 * thread sends SIGURG to a thread that is running its own code or holding
 * a lock, not one inside a call that may sleep, and the handler spins for
 * up to 20 microseconds. So a holder, or a release halfway through, now
 * and then stalls at any instruction, as a preempted thread would, with
 * the threads that wait for it running on; on four CPUs that is what opens
 * the windows of a release that reads the word and then stores it. The
 * handler restarts what it interrupts (SA_RESTART), and is never sent to a
 * thread that sleeps in a primitive, which an interrupted futex wait could
 * wake when it ought to sleep on.
 *
 * LIGHTC_TORTURE_SECONDS is how long the whole run takes, 12 s unless it
 * says otherwise: ninja torture runs it so; the nightly workflow runs it for
 * an hour. Each test gets a sixth, at least one round, and a limit of its
 * share plus WATCHDOG_MS and TEST_MARGIN_MS, so that the watchdog fails a
 * stopped round before the limit kills the test. LIGHTC_TORTURE_SEED, a
 * decimal number, fixes the seed of the rounds' shapes, which the run
 * prints; unset, the clock picks it. Timing still differs from run to run,
 * so a seed gives the same shapes, not the same interleavings.
 *
 * At most four threads run beside the main one, sized for CI's runners of
 * 4 vCPUs. Under qemu-user every test runs, more slowly; the emulator
 * cannot show the reorderings of arm64's weak memory, which the nightly
 * workflow's native arm64 job is for.
 */

#include "test.h"
#include "torture.h"
#include <lightc/signal.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <lightc/format.h>
#include <stdatomic.h>
#include "../src/thread_internal.h"   /* lc_spinlock_release_quiet, lc_spinlock_wake */

#define WORKERS_MAX     4
#define DEFAULT_SECONDS 12
#define PRIMITIVES      6
#define WATCHDOG_MS     10000   /* no operation by any thread for this long fails the test */
#define TEST_MARGIN_MS  30000   /* a test's limit beyond its share and the watchdog's */
#define SAMPLE_MS       10      /* how often the watchdog adds up the counts */
#define JITTER_NS_MAX   20000   /* the longest a signal handler spins */
#define WORDS           4       /* guarded words on each of two cache lines */

static int64_t share_ms;        /* each test's share of the run */
static uint64_t run_seed;
static int64_t test_start_ns;   /* when the test's first round started */

/* --- Small helpers --- */

static inline uint64_t next_random(uint64_t *state) {
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1Dull;
}

static inline uint64_t mix(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x != 0 ? x : 0x9e3779b97f4a7c15ull;
}

static inline void spin_pause(void) {
#if defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#endif
}

static inline int64_t now_ns(void) {
    return lc_time_now_ns(LC_CLOCK_MONOTONIC);
}

/* Spins, reading the clock, until `ns` nanoseconds have passed. */
static void spin_for(int64_t ns) {
    int64_t end = now_ns() + ns;
    while (now_ns() < end) spin_pause();
}

static void yield_cpu(void) {
    (void)lc_syscall0(SYS_sched_yield);
}

static void say(const char *text) {
    _test_print_text(text);
}

static void say_unsigned(uint64_t value) {
    lc_print_unsigned(TEST_FD, value);
}

static void say_signed(int64_t value) {
    lc_print_signed(TEST_FD, value);
}

/* --- The threads of a round --- */

/* What a thread is doing, for the signals and the watchdog. */
enum {
    PHASE_IDLE,     /* not started, or done */
    PHASE_RUN,      /* its own code, or holding a lock: a signal may come */
    PHASE_BLOCK,    /* in a call that may sleep: no signal */
};

typedef struct {
    _Alignas(128) _Atomic(uint64_t) ops;    /* operations made this round */
    _Atomic(uint32_t) phase;
    uint32_t index;
    uint32_t role;                          /* the primitive's: producer, consumer, ... */
    uint32_t object;                        /* which lock or queue it uses */
    uint64_t quota;                         /* operations to make this round */
    uint64_t random;
    lc_thread thread;
    /* What the primitive's work counts, for its checks and its summary. */
    uint64_t count[4];
    uint64_t sum[4];
    uint64_t seen_sleeper;                  /* holds that found the word marked with a sleeper */
    uint64_t long_holds;
    uint64_t max_inside;
} worker;

static worker workers[WORKERS_MAX];

typedef struct {
    uint64_t number;
    uint32_t threads;
    bool pairs;         /* two objects of two threads each, or one of all */
    bool jitter;
    uint32_t shape;     /* the primitive's own variant */
    uint64_t quota;
    uint32_t capacity;  /* lc_condvar's queue */
    uint32_t producers;
} round_plan;

static round_plan plan;
static _Atomic(int32_t) go;
static _Atomic(int32_t) stop;
static _Atomic(uint32_t) finished;

static inline void set_phase(worker *w, uint32_t phase) {
    atomic_store_explicit(&w->phase, phase, memory_order_relaxed);
}

static inline void count_op(worker *w, uint64_t done) {
    atomic_store_explicit(&w->ops, done, memory_order_relaxed);
}

static inline bool stopped(void) {
    return atomic_load_explicit(&stop, memory_order_relaxed) != 0;
}

/* Waits, spinning and yielding, for the main thread's word to start. */
static void wait_for_go(void) {
    while (atomic_load_explicit(&go, memory_order_acquire) == 0) yield_cpu();
}

static void worker_done(worker *w) {
    set_phase(w, PHASE_IDLE);
    atomic_fetch_add_explicit(&finished, 1, memory_order_release);
}

/* --- Breaches of an invariant: the first is kept --- */

static _Atomic(int32_t) breached;   /* 1 while the first is written, 2 once it is */
static const char *breach_what;
static uint64_t breach_seen, breach_wanted, breach_op;
static int32_t breach_thread;

static void breach(const worker *w, uint64_t op, const char *what, uint64_t seen, uint64_t wanted) {
    int32_t expected = 0;
    if (atomic_compare_exchange_strong(&breached, &expected, 1)) {
        breach_what = what;
        breach_seen = seen;
        breach_wanted = wanted;
        breach_op = op;
        breach_thread = w != NULL ? (int32_t)w->index : -1;
        atomic_store_explicit(&breached, 2, memory_order_release);
    }
    atomic_store_explicit(&stop, 1, memory_order_relaxed);
}

/* --- Guarded words: four on each of two cache lines --- */

typedef struct {
    _Alignas(128) volatile uint64_t a[WORDS];
    _Alignas(128) volatile uint64_t b[WORDS];
} guarded_words;

/* True when all eight are the same, which it gives in *value; else the
 * first that differs from the first word in *torn. */
static inline bool words_read(const guarded_words *g, uint64_t *value, uint64_t *torn) {
    uint64_t v = g->a[0];
    *value = v;
    for (int i = 1; i < WORDS; i++)
        if (g->a[i] != v) return *torn = g->a[i], false;
    for (int i = 0; i < WORDS; i++)
        if (g->b[i] != v) return *torn = g->b[i], false;
    return true;
}

static inline void words_write(guarded_words *g, uint64_t value, bool backwards) {
    if (backwards) {
        for (int i = WORDS - 1; i >= 0; i--) g->b[i] = value;
        for (int i = WORDS - 1; i >= 0; i--) g->a[i] = value;
    } else {
        for (int i = 0; i < WORDS; i++) g->a[i] = value;
        for (int i = 0; i < WORDS; i++) g->b[i] = value;
    }
}

static void words_clear(guarded_words *g) {
    words_write(g, 0, false);
}

/* How long a hold lasts, from a random number: `shape` 0 makes every hold
 * short; 1 makes one in 16 last a few microseconds, one in 64 yield and
 * one in 256 sleep; 2 makes one in 8 yield and one in 8 sleep. Returns
 * true for a sleep. */
static bool hold(uint32_t shape, uint64_t r) {
    uint32_t pick = (uint32_t)(r >> 40) & 255;
    if (shape == 0) return false;
    if (shape == 1) {
        if (pick == 0) {
            lc_time_sleep_microseconds(10 + (int64_t)(r >> 56) % 60);
            return true;
        }
        if ((pick & 63) == 1) yield_cpu();
        else if ((pick & 15) == 2) spin_for(500 + (int64_t)(r >> 52) % 2500);
        return false;
    }
    if ((pick & 7) == 0) {
        lc_time_sleep_microseconds(10 + (int64_t)(r >> 56) % 60);
        return true;
    }
    if ((pick & 7) == 1) yield_cpu();
    return false;
}

/* =====================================================================
 * The signals
 * ===================================================================== */

static _Atomic(uint64_t) jitter_count;
static _Atomic(uint64_t) jitter_sent;

static void on_jitter(int signo, const lc_signal_info *info, void *context) {
    (void)signo;
    (void)info;
    (void)context;
    uint64_t n = atomic_fetch_add_explicit(&jitter_count, 1, memory_order_relaxed);
    spin_for((int64_t)(mix(n ^ run_seed) % JITTER_NS_MAX));
}

static bool jitter_installed(void) {
    return lc_signal_action(LC_SIGURG, on_jitter, lc_signal_set_empty(), LC_SIGNAL_RESTART).error == 0;
}

/* =====================================================================
 * What each primitive gives the driver
 * ===================================================================== */

typedef struct {
    const char *name;
    void (*plan)(round_plan *p, uint64_t r);   /* the shape of a round */
    void (*setup)(void);                       /* fresh objects and roles */
    lc_thread_func work;
    bool (*check)(void);                       /* the round's totals, after the join */
    void (*dump)(void);                        /* the objects' words, for the watchdog */
    bool (*summary)(void);                     /* the test's totals; false fails it */
} torture_kind;

static const char *phase_name(uint32_t phase) {
    switch (phase) {
    case PHASE_RUN:   return "running";
    case PHASE_BLOCK: return "in the primitive";
    default:          return "not running";
    }
}

/* Prints the state letter of thread tid and where it waits in the kernel,
 * from /proc/self/task/TID/stat and wchan, as far as they can be read. */
static void say_kernel_state(int32_t tid) {
    char path[64], text[512];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/task/");
    lc_format_add_signed(&f, tid);
    lc_format_add_text(&f, "/stat");
    lc_format_finish(&f);
    lc_sysret fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd >= 0) {
        lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text);
        lc_kernel_close_file((int32_t)fd);
        lc_sysret close = -1;
        for (lc_sysret i = 0; i < n; i++)
            if (text[i] == ')') close = i;
        if (close >= 0 && close + 2 < n) {
            say(", kernel state ");
            lc_print_char(TEST_FD, text[close + 2]);
        }
    }
    f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/self/task/");
    lc_format_add_signed(&f, tid);
    lc_format_add_text(&f, "/wchan");
    lc_format_finish(&f);
    fd = lc_kernel_open_file(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd >= 0) {
        lc_sysret n = lc_kernel_read_all((int32_t)fd, text, sizeof text - 1);
        lc_kernel_close_file((int32_t)fd);
        if (n > 0 && !(n == 1 && text[0] == '0')) {
            say(", waiting in ");
            lc_print_string(TEST_FD, text, (size_t)n);
        }
    }
}

static void say_plan(const torture_kind *k) {
    say("  round ");
    say_unsigned(plan.number);
    say(" of ");
    say(k->name);
    say(": ");
    say_unsigned(plan.threads);
    say(plan.pairs ? " threads in pairs" : " threads on one object");
    say(", shape ");
    say_unsigned(plan.shape);
    say(", quota ");
    say_unsigned(plan.quota);
    say(plan.jitter ? ", with signals" : ", no signals");
    say("; seed ");
    say_unsigned(run_seed);
    lc_print_newline(TEST_FD);
}

static void say_threads(void) {
    for (uint32_t i = 0; i < plan.threads; i++) {
        worker *w = &workers[i];
        say("  thread ");
        say_unsigned(i);
        say(" (tid ");
        say_signed(w->thread.tid);
        say(", role ");
        say_unsigned(w->role);
        say(", object ");
        say_unsigned(w->object);
        say("): ");
        say_unsigned(atomic_load(&w->ops));
        say(" of ");
        say_unsigned(w->quota);
        say(" operations, ");
        say(phase_name(atomic_load(&w->phase)));
        if (atomic_load(&w->phase) != PHASE_IDLE) say_kernel_state(w->thread.tid);
        lc_print_newline(TEST_FD);
    }
}

/* Watches a round until its threads are done. False when an invariant
 * broke or no thread moved for WATCHDOG_MS: the test has failed, saying
 * why, and the threads are left as they are, for the process's end. */
static bool watch(const torture_kind *k, uint64_t *random) {
    int32_t pid = lc_kernel_get_process_id();
    uint64_t last_total = 0;
    int64_t last_move = now_ns(), last_sample = last_move;
    for (;;) {
        if (atomic_load_explicit(&breached, memory_order_acquire) == 2) {
            _test_print_location(__FILE__, __LINE__);
            say("FAIL: ");
            say(k->name);
            say(": ");
            say(breach_what);
            say(": saw ");
            say_unsigned(breach_seen);
            say(", wanted ");
            say_unsigned(breach_wanted);
            say(", in thread ");
            say_signed(breach_thread);
            say(" at operation ");
            say_unsigned(breach_op);
            say(", ");
            say_signed((now_ns() - test_start_ns) / 1000000);
            say(" ms into the test");
            lc_print_newline(TEST_FD);
            _test_current_failed++;
            if (_test_in_case_process()) _test_report->failed++;
            say_plan(k);
            k->dump();
            say_threads();
            return false;
        }
        if (atomic_load_explicit(&finished, memory_order_acquire) == plan.threads) return true;

        if (plan.jitter) {
            /* The first thread from a random one on that runs its own code
             * or holds a lock. */
            lc_time_sleep_microseconds(50 + (int64_t)(next_random(random) % 200));
            uint32_t first = (uint32_t)(next_random(random) % plan.threads);
            for (uint32_t i = 0; i < plan.threads; i++) {
                worker *w = &workers[(first + i) % plan.threads];
                if (atomic_load_explicit(&w->phase, memory_order_relaxed) != PHASE_RUN) continue;
                if (lc_kernel_send_thread_signal(pid, w->thread.tid, LC_SIGURG) == 0)
                    atomic_fetch_add_explicit(&jitter_sent, 1, memory_order_relaxed);
                break;
            }
        } else {
            lc_time_sleep_milliseconds(1);
        }

        int64_t now = now_ns();
        if (now - last_sample < SAMPLE_MS * 1000000ll) continue;
        last_sample = now;
        uint64_t total = 0;
        for (uint32_t i = 0; i < plan.threads; i++)
            total += atomic_load_explicit(&workers[i].ops, memory_order_relaxed);
        if (total != last_total) {
            last_total = total;
            last_move = now;
            continue;
        }
        if (now - last_move < WATCHDOG_MS * 1000000ll) continue;
        _test_print_location(__FILE__, __LINE__);
        say("FAIL: ");
        say(k->name);
        say(": no thread made an operation for ");
        say_signed((now - last_move) / 1000000);
        say(" ms, as after a lost wake-up, ");
        say_signed((now - test_start_ns) / 1000000);
        say(" ms into the test\n");
        _test_current_failed++;
        if (_test_in_case_process()) _test_report->failed++;
        say_plan(k);
        k->dump();
        say_threads();
        return false;
    }
}

/* Runs rounds of kind `k` for its share of the run. */
static void torture(const torture_kind *k) {
    TEST_REQUIRE(jitter_installed());
    uint64_t random = run_seed;
    for (const char *c = k->name; *c != '\0'; c++) random = mix(random ^ (uint8_t)*c);
    int64_t start = now_ns();
    test_start_ns = start;
    uint64_t rounds = 0, ops = 0;
    for (;; rounds++) {
        if (rounds > 0 && now_ns() - start >= share_ms * 1000000ll) break;
        plan = (round_plan){ .number = rounds };
        k->plan(&plan, next_random(&random));
        for (uint32_t i = 0; i < WORKERS_MAX; i++) {
            worker *w = &workers[i];
            *w = (worker){ .index = i, .quota = plan.quota, .random = mix(next_random(&random) + i) };
        }
        k->setup();
        atomic_store(&go, 0);
        atomic_store(&stop, 0);
        atomic_store(&finished, 0);
        atomic_store(&breached, 0);

        uint32_t created = 0;
        while (created < plan.threads &&
               lc_thread_create(&workers[created].thread, k->work, &workers[created]).error == 0)
            created++;
        if (created < plan.threads) {
            atomic_store(&stop, 1);
            atomic_store_explicit(&go, 1, memory_order_release);
            for (uint32_t i = 0; i < created; i++) lc_thread_join(&workers[i].thread);
            TEST_ASSERT_EQ(created, plan.threads);
            return;
        }
        atomic_store_explicit(&go, 1, memory_order_release);
        if (!watch(k, &random)) return;
        for (uint32_t i = 0; i < plan.threads; i++) lc_thread_join(&workers[i].thread);
        if (!k->check()) {
            say_plan(k);
            k->dump();
            return;
        }
        for (uint32_t i = 0; i < plan.threads; i++) ops += atomic_load(&workers[i].ops);
    }
    say("  ");
    say(k->name);
    say(": ");
    say_unsigned(rounds);
    say(" rounds, ");
    say_unsigned(ops);
    say(" operations in ");
    say_signed((now_ns() - start) / 1000000);
    say(" ms, ");
    say_unsigned(atomic_load(&jitter_sent));
    say(" signals\n");
    TEST_ASSERT(k->summary());
}

/* A failed total of a round's check, printed as the watchdog would. */
static bool check_equal(const char *what, uint64_t seen, uint64_t wanted) {
    if (seen == wanted) return true;
    _test_print_location(__FILE__, __LINE__);
    say("FAIL: ");
    say(what);
    say(": ");
    say_unsigned(seen);
    say(", wanted ");
    say_unsigned(wanted);
    lc_print_newline(TEST_FD);
    _test_current_failed++;
    if (_test_in_case_process()) _test_report->failed++;
    return false;
}

/* =====================================================================
 * lc_spinlock and lc_mutex
 * ===================================================================== */

typedef struct {
    _Alignas(128) lc_spinlock spin;
    _Alignas(128) lc_mutex mutex;
    _Alignas(128) _Atomic(int32_t) holders;
    guarded_words words;
    uint64_t total;     /* plain, under the lock */
} lock_cell;

static lock_cell cells[2];
static bool on_spinlock;         /* which of the two the test runs */
static uint64_t lock_seen_sleeper, lock_long_holds, lock_holds;

/* The first round has four threads on one lock with holds that sleep, so
 * that even a run of one round takes the spinlock's sleeping path. */
static void lock_plan(round_plan *p, uint64_t r) {
    p->pairs = (r & 1) != 0;
    p->threads = p->pairs ? ((r >> 1) & 1 ? 4 : 2) : 2 + (uint32_t)((r >> 1) % 3);
    p->jitter = ((r >> 3) & 1) != 0;
    p->shape = (uint32_t)((r >> 4) % 3);
    if (p->number == 0) {
        p->pairs = false;
        p->threads = 4;
        p->shape = 2;
    }
    p->quota = p->shape == 0 ? 20000 : p->shape == 1 ? 10000 : 1500;
}

static void lock_setup(void) {
    for (int i = 0; i < 2; i++) {
        lock_cell *c = &cells[i];
        c->spin = (lc_spinlock)LC_SPINLOCK_INIT;
        c->mutex = (lc_mutex)LC_MUTEX_INIT;
        atomic_store(&c->holders, 0);
        words_clear(&c->words);
        c->total = 0;
    }
    for (uint32_t i = 0; i < plan.threads; i++) workers[i].object = plan.pairs ? i / 2 : 0;
}

static inline uint32_t lock_word(lock_cell *c) {
    return on_spinlock ? atomic_load_explicit(&c->spin.state, memory_order_relaxed)
                       : atomic_load_explicit(&c->mutex.state, memory_order_relaxed);
}

static inline void lock_take(lock_cell *c, uint64_t r) {
    bool try_first = (r & 7) == 0;
    if (on_spinlock) {
        if (!(try_first && lc_spinlock_try_acquire(&c->spin))) lc_spinlock_acquire(&c->spin);
    } else {
        if (!(try_first && lc_mutex_try_lock(&c->mutex))) lc_mutex_lock(&c->mutex);
    }
}

/* One release in 16 of the spinlock is its two halves, with a moment
 * between them in which the lock is free and another thread may take it. */
static inline void lock_give(lock_cell *c, uint64_t r) {
    if (!on_spinlock) {
        lc_mutex_unlock(&c->mutex);
    } else if (((r >> 3) & 15) == 0) {
        if (lc_spinlock_release_quiet(&c->spin)) {
            for (int i = 0; i < 16; i++) spin_pause();
            lc_spinlock_wake(&c->spin);
        }
    } else {
        lc_spinlock_release(&c->spin);
    }
}

static int32_t lock_work(void *arg) {
    worker *w = arg;
    lock_cell *c = &cells[w->object];
    wait_for_go();
    uint64_t op = 0;
    for (; op < w->quota && !stopped(); op++) {
        uint64_t r = next_random(&w->random);
        set_phase(w, PHASE_BLOCK);
        lock_take(c, r);
        set_phase(w, PHASE_RUN);
        int32_t h = atomic_fetch_add_explicit(&c->holders, 1, memory_order_relaxed);
        if (h != 0) breach(w, op, "two holders at once", (uint64_t)h + 1, 1);
        uint64_t v, torn;
        if (!words_read(&c->words, &v, &torn)) breach(w, op, "the guarded words torn", torn, v);
        if (v != c->total) breach(w, op, "the guarded words behind the count", v, c->total);
        if (lock_word(c) == 2) w->seen_sleeper++;
        if (hold(plan.shape, r)) w->long_holds++;
        words_write(&c->words, v + 1, (r >> 7) & 1);
        c->total = v + 1;
        h = atomic_fetch_sub_explicit(&c->holders, 1, memory_order_relaxed);
        if (h != 1) breach(w, op, "a holder beside this one", (uint64_t)h, 1);
        lock_give(c, r);
        count_op(w, op + 1);
    }
    worker_done(w);
    return 0;
}

static bool lock_check(void) {
    uint64_t want[2] = { 0, 0 };
    for (uint32_t i = 0; i < plan.threads; i++) {
        want[workers[i].object] += workers[i].quota;
        lock_seen_sleeper += workers[i].seen_sleeper;
        lock_long_holds += workers[i].long_holds;
        lock_holds += workers[i].quota;
    }
    bool ok = true;
    for (int i = 0; i < (plan.pairs && plan.threads > 2 ? 2 : 1); i++) {
        lock_cell *c = &cells[i];
        uint64_t v, torn;
        ok &= check_equal("the guarded words torn at the end", words_read(&c->words, &v, &torn), 1);
        ok &= check_equal("holds counted in the guarded words", v, want[i]);
        ok &= check_equal("holds counted under the lock", c->total, want[i]);
        ok &= check_equal("holders at the end", (uint64_t)atomic_load(&c->holders), 0);
        ok &= check_equal("the lock's word at the end", lock_word(c), 0);
    }
    return ok;
}

static void lock_dump(void) {
    for (int i = 0; i < 2; i++) {
        lock_cell *c = &cells[i];
        uint32_t word = lock_word(c);
        say(on_spinlock ? "  lc_spinlock " : "  lc_mutex ");
        say_signed(i);
        say(": word ");
        say_unsigned(word);
        say(word == 0 ? " (free)" : word == 1 ? " (held)" : word == 2 ? " (held, a waiter may sleep)" : " (?)");
        say(", holders ");
        say_signed(atomic_load(&c->holders));
        say(", holds ");
        say_unsigned(c->total);
        lc_print_newline(TEST_FD);
    }
}

static bool lock_summary(void) {
    say("  ");
    say_unsigned(lock_holds);
    say(" holds, ");
    say_unsigned(lock_long_holds);
    say(" of them asleep, ");
    say_unsigned(lock_seen_sleeper);
    say(" found a sleeper marked on the word\n");
    return lock_seen_sleeper > 0;
}

static const torture_kind spinlock_kind = {
    "lc_spinlock", lock_plan, lock_setup, lock_work, lock_check, lock_dump, lock_summary,
};

static const torture_kind mutex_kind = {
    "lc_mutex", lock_plan, lock_setup, lock_work, lock_check, lock_dump, lock_summary,
};

static void test_spinlock(void) {
    on_spinlock = true;
    torture(&spinlock_kind);
}

static void test_mutex(void) {
    on_spinlock = false;
    torture(&mutex_kind);
}

/* =====================================================================
 * lc_condvar
 * ===================================================================== */

#define QUEUE_MAX 4

enum { PRODUCER = 1, CONSUMER = 2 };

typedef struct {
    _Alignas(128) lc_mutex mutex;
    lc_condvar not_empty;
    lc_condvar not_full;
    uint32_t capacity, count, head;
    uint64_t items[QUEUE_MAX];
    uint64_t pushed, taken, expected;   /* under the mutex */
} queue;

static queue queues[2];
static uint64_t condvar_items, condvar_rounds_paired;

static void condvar_plan(round_plan *p, uint64_t r) {
    p->pairs = (r & 1) != 0;
    p->jitter = ((r >> 1) & 1) != 0;
    if (p->pairs) {
        p->threads = (r >> 2) & 1 ? 4 : 2;
        p->capacity = 1;
        p->producers = 1;
        p->quota = 3000;
    } else {
        p->threads = (r >> 2) & 1 ? 4 : 3;
        p->capacity = 1 + (uint32_t)((r >> 3) % QUEUE_MAX);
        p->producers = p->threads == 4 ? 2 : 1 + (uint32_t)((r >> 5) & 1);
        p->quota = 5000;
    }
    p->shape = (uint32_t)((r >> 6) & 3);   /* bit 0: more broadcasts; bit 1: holds that yield */
}

static void condvar_setup(void) {
    for (int i = 0; i < 2; i++) {
        queue *q = &queues[i];
        q->mutex = (lc_mutex)LC_MUTEX_INIT;
        q->not_empty = (lc_condvar)LC_CONDVAR_INIT;
        q->not_full = (lc_condvar)LC_CONDVAR_INIT;
        q->capacity = plan.capacity;
        q->count = q->head = 0;
        q->pushed = q->taken = q->expected = 0;
    }
    for (uint32_t i = 0; i < plan.threads; i++) {
        worker *w = &workers[i];
        if (plan.pairs) {
            w->object = i / 2;
            w->role = i % 2 == 0 ? PRODUCER : CONSUMER;
        } else {
            w->object = 0;
            w->role = i < plan.producers ? PRODUCER : CONSUMER;
        }
        if (w->role == PRODUCER) queues[w->object].expected += w->quota;
    }
}

/* A wake of `cv`: a broadcast one time in 8, or in 2 in shape 1 and 3. */
static inline void condvar_wake(lc_condvar *cv, uint64_t r) {
    if ((r & (plan.shape & 1 ? 1 : 7)) == 0) lc_condvar_broadcast(cv);
    else lc_condvar_signal(cv);
}

static void produce(worker *w, queue *q) {
    for (uint64_t seq = 1; seq <= w->quota && !stopped(); seq++) {
        uint64_t r = next_random(&w->random);
        set_phase(w, PHASE_BLOCK);
        lc_mutex_lock(&q->mutex);
        while (q->count == q->capacity && !stopped()) lc_condvar_wait(&q->not_full, &q->mutex);
        set_phase(w, PHASE_RUN);
        if (q->count == q->capacity) {   /* stopped */
            lc_mutex_unlock(&q->mutex);
            break;
        }
        q->items[(q->head + q->count) % q->capacity] = ((uint64_t)w->index << 40) | seq;
        q->count++;
        q->pushed++;
        if ((plan.shape & 2) && (r >> 8 & 15) == 0) yield_cpu();
        bool after = ((r >> 4) & 3) == 0;
        if (!after) condvar_wake(&q->not_empty, r);
        lc_mutex_unlock(&q->mutex);
        if (after) condvar_wake(&q->not_empty, r);
        count_op(w, seq);
    }
}

static void consume(worker *w, queue *q) {
    uint64_t last[WORKERS_MAX] = { 0 };
    uint64_t op = 0;
    for (;;) {
        uint64_t r = next_random(&w->random);
        set_phase(w, PHASE_BLOCK);
        lc_mutex_lock(&q->mutex);
        while (q->count == 0 && q->taken < q->expected && !stopped())
            lc_condvar_wait(&q->not_empty, &q->mutex);
        set_phase(w, PHASE_RUN);
        if (q->count == 0) {   /* all taken, or stopped */
            lc_mutex_unlock(&q->mutex);
            break;
        }
        uint64_t item = q->items[q->head];
        q->head = (q->head + 1) % q->capacity;
        q->count--;
        q->taken++;
        bool all_taken = q->taken == q->expected;
        if ((plan.shape & 2) && (r >> 8 & 15) == 0) yield_cpu();
        bool after = ((r >> 4) & 3) == 0;
        if (!after) condvar_wake(&q->not_full, r);
        if (all_taken) lc_condvar_broadcast(&q->not_empty);   /* the other consumers end */
        lc_mutex_unlock(&q->mutex);
        if (after) condvar_wake(&q->not_full, r);

        uint32_t from = (uint32_t)(item >> 40);
        uint64_t seq = item & ((1ull << 40) - 1);
        if (from >= WORKERS_MAX || workers[from].role != PRODUCER || workers[from].object != w->object) {
            breach(w, op, "an item of no producer of this queue", item, 0);
            break;
        }
        if (seq <= last[from]) breach(w, op, "an item out of its producer's order, or again", seq, last[from] + 1);
        if (plan.pairs && seq != last[from] + 1) breach(w, op, "an item of a pair's producer missed", seq, last[from] + 1);
        last[from] = seq;
        w->count[from]++;
        w->sum[from] += seq;
        count_op(w, ++op);
    }
}

static int32_t condvar_work(void *arg) {
    worker *w = arg;
    wait_for_go();
    if (w->role == PRODUCER) produce(w, &queues[w->object]);
    else consume(w, &queues[w->object]);
    worker_done(w);
    return 0;
}

static bool condvar_check(void) {
    bool ok = true;
    for (uint32_t p = 0; p < plan.threads; p++) {
        if (workers[p].role != PRODUCER) continue;
        uint64_t count = 0, sum = 0, q = workers[p].quota;
        for (uint32_t c = 0; c < plan.threads; c++) {
            count += workers[c].count[p];
            sum += workers[c].sum[p];
        }
        ok &= check_equal("items of a producer taken", count, q);
        ok &= check_equal("the sum of a producer's items taken", sum, q * (q + 1) / 2);
        condvar_items += count;
    }
    for (int i = 0; i < (plan.pairs && plan.threads > 2 ? 2 : 1); i++) {
        queue *q = &queues[i];
        ok &= check_equal("items left in the queue", q->count, 0);
        ok &= check_equal("items pushed", q->pushed, q->expected);
        ok &= check_equal("items taken", q->taken, q->expected);
        ok &= check_equal("the queue's mutex at the end", atomic_load(&q->mutex.state), 0);
    }
    if (plan.pairs) condvar_rounds_paired++;
    return ok;
}

static void condvar_dump(void) {
    for (int i = 0; i < 2; i++) {
        queue *q = &queues[i];
        say("  queue ");
        say_signed(i);
        say(": mutex word ");
        say_unsigned(atomic_load(&q->mutex.state));
        say(", not_empty seq ");
        say_unsigned(atomic_load(&q->not_empty.seq));
        say(", not_full seq ");
        say_unsigned(atomic_load(&q->not_full.seq));
        say(", ");
        say_unsigned(q->count);
        say(" of ");
        say_unsigned(q->capacity);
        say(" items in it, ");
        say_unsigned(q->pushed);
        say(" pushed, ");
        say_unsigned(q->taken);
        say(" taken of ");
        say_unsigned(q->expected);
        lc_print_newline(TEST_FD);
    }
}

static bool condvar_summary(void) {
    say("  ");
    say_unsigned(condvar_items);
    say(" items handed over, ");
    say_unsigned(condvar_rounds_paired);
    say(" rounds in pairs\n");
    return condvar_items > 0;
}

static const torture_kind condvar_kind = {
    "lc_condvar", condvar_plan, condvar_setup, condvar_work, condvar_check, condvar_dump, condvar_summary,
};

static void test_condvar(void) {
    torture(&condvar_kind);
}

/* =====================================================================
 * lc_rwlock
 * ===================================================================== */

static struct {
    _Alignas(128) lc_rwlock lock;
    _Alignas(128) _Atomic(int32_t) readers;
    _Alignas(128) _Atomic(int32_t) writers;
    guarded_words words;
    uint64_t total;     /* plain, under the write lock */
} rw;

static uint64_t rw_reads, rw_writes, rw_max_readers;

/* Shape: the share of writes, 1 in 2, 8 or 64, or 3: thread 0 writes and
 * the others read. The first round has four threads and a write in 8, so
 * that even a run of one round has readers in together and writers. */
static void rwlock_plan(round_plan *p, uint64_t r) {
    p->pairs = false;
    p->threads = p->number == 0 ? 4 : 2 + (uint32_t)(r % 3);
    p->jitter = ((r >> 2) & 1) != 0;
    p->shape = p->number == 0 ? 1 : (uint32_t)((r >> 3) & 3);
    p->quota = 20000;
}

static void rwlock_setup(void) {
    rw.lock = (lc_rwlock)LC_RWLOCK_INIT;
    atomic_store(&rw.readers, 0);
    atomic_store(&rw.writers, 0);
    words_clear(&rw.words);
    rw.total = 0;
}

static inline bool rwlock_writes(const worker *w, uint64_t r) {
    switch (plan.shape) {
    case 0:  return (r & 1) == 0;
    case 1:  return (r & 7) == 0;
    case 2:  return (r & 63) == 0;
    default: return w->index == 0;
    }
}

/* A hold of a reader or a writer: one in 16 a few microseconds, one in 64
 * a yield, one in 512 a sleep. */
static void rwlock_hold(uint64_t r) {
    uint32_t pick = (uint32_t)(r >> 20) & 511;
    if (pick == 0) lc_time_sleep_microseconds(20 + (int64_t)(r >> 56) % 50);
    else if ((pick & 63) == 1) yield_cpu();
    else if ((pick & 15) == 2) spin_for(500 + (int64_t)(r >> 52) % 2500);
}

static int32_t rwlock_work(void *arg) {
    worker *w = arg;
    wait_for_go();
    uint64_t op = 0;
    for (; op < w->quota && !stopped(); op++) {
        uint64_t r = next_random(&w->random);
        uint64_t v, torn;
        set_phase(w, PHASE_BLOCK);
        if (rwlock_writes(w, r)) {
            lc_rwlock_write_lock(&rw.lock);
            set_phase(w, PHASE_RUN);
            int32_t writers = atomic_fetch_add_explicit(&rw.writers, 1, memory_order_relaxed);
            if (writers != 0) breach(w, op, "two writers at once", (uint64_t)writers + 1, 1);
            int32_t readers = atomic_load_explicit(&rw.readers, memory_order_relaxed);
            if (readers != 0) breach(w, op, "a writer in beside readers", (uint64_t)readers, 0);
            if (!words_read(&rw.words, &v, &torn)) breach(w, op, "the guarded words torn", torn, v);
            if (v != rw.total) breach(w, op, "the guarded words behind the count", v, rw.total);
            rwlock_hold(r);
            words_write(&rw.words, v + 1, (r >> 9) & 1);
            rw.total = v + 1;
            readers = atomic_load_explicit(&rw.readers, memory_order_relaxed);
            if (readers != 0) breach(w, op, "a reader in beside a writer", (uint64_t)readers, 0);
            writers = atomic_fetch_sub_explicit(&rw.writers, 1, memory_order_relaxed);
            if (writers != 1) breach(w, op, "a writer beside this one", (uint64_t)writers, 1);
            lc_rwlock_write_unlock(&rw.lock);
            w->count[1]++;
        } else {
            lc_rwlock_read_lock(&rw.lock);
            set_phase(w, PHASE_RUN);
            int32_t inside = atomic_fetch_add_explicit(&rw.readers, 1, memory_order_relaxed) + 1;
            if ((uint64_t)inside > w->max_inside) w->max_inside = (uint64_t)inside;
            int32_t writers = atomic_load_explicit(&rw.writers, memory_order_relaxed);
            if (writers != 0) breach(w, op, "a reader in beside a writer", (uint64_t)writers, 0);
            if (!words_read(&rw.words, &v, &torn)) breach(w, op, "the guarded words torn under readers", torn, v);
            rwlock_hold(r);
            uint64_t again;
            if (!words_read(&rw.words, &again, &torn) || again != v)
                breach(w, op, "the guarded words changed under a reader", again, v);
            writers = atomic_load_explicit(&rw.writers, memory_order_relaxed);
            if (writers != 0) breach(w, op, "a writer in beside a reader", (uint64_t)writers, 0);
            atomic_fetch_sub_explicit(&rw.readers, 1, memory_order_relaxed);
            lc_rwlock_read_unlock(&rw.lock);
            w->count[0]++;
        }
        count_op(w, op + 1);
    }
    worker_done(w);
    return 0;
}

static bool rwlock_check(void) {
    uint64_t writes = 0;
    for (uint32_t i = 0; i < plan.threads; i++) {
        writes += workers[i].count[1];
        rw_reads += workers[i].count[0];
        if (workers[i].max_inside > rw_max_readers) rw_max_readers = workers[i].max_inside;
    }
    rw_writes += writes;
    uint64_t v, torn;
    bool ok = check_equal("the guarded words torn at the end", words_read(&rw.words, &v, &torn), 1);
    ok &= check_equal("writes counted in the guarded words", v, writes);
    ok &= check_equal("writes counted under the lock", rw.total, writes);
    ok &= check_equal("readers inside at the end", (uint64_t)atomic_load(&rw.readers), 0);
    ok &= check_equal("writers inside at the end", (uint64_t)atomic_load(&rw.writers), 0);
    ok &= check_equal("the lock's word at the end", atomic_load(&rw.lock.state), 0);
    return ok;
}

static void rwlock_dump(void) {
    uint32_t state = atomic_load(&rw.lock.state);
    say("  lc_rwlock: word ");
    lc_print_hex(TEST_FD, state);
    say((state & 0x80000000u) ? " (write-locked)" : " (not write-locked)");
    say(", reader count ");
    say_unsigned(state & 0x7fffffffu);
    say("; inside: ");
    say_signed(atomic_load(&rw.readers));
    say(" readers, ");
    say_signed(atomic_load(&rw.writers));
    say(" writers; writes ");
    say_unsigned(rw.total);
    lc_print_newline(TEST_FD);
}

static bool rwlock_summary(void) {
    say("  ");
    say_unsigned(rw_reads);
    say(" reads, ");
    say_unsigned(rw_writes);
    say(" writes, at most ");
    say_unsigned(rw_max_readers);
    say(" readers in at once\n");
    return rw_max_readers >= 2 && rw_writes > 0;
}

static const torture_kind rwlock_kind = {
    "lc_rwlock", rwlock_plan, rwlock_setup, rwlock_work, rwlock_check, rwlock_dump, rwlock_summary,
};

static void test_rwlock(void) {
    torture(&rwlock_kind);
}

/* =====================================================================
 * lc_barrier
 * ===================================================================== */

static lc_barrier barrier;
/* slots[g & 1][i * 16]: thread i's generation, each on a line of its own. */
static volatile uint64_t slots[2][WORKERS_MAX * 16];
static uint64_t barrier_generations;

/* Shape 0: a thread yields before one wait in 32 and sleeps before one in
 * 1024; 1: one thread sleeps before every 16th wait, a different one each
 * time, so the others sleep on the barrier. */
static void barrier_plan(round_plan *p, uint64_t r) {
    p->pairs = false;
    p->threads = 2 + (uint32_t)(r % 3);
    p->jitter = ((r >> 2) & 1) != 0;
    p->shape = (uint32_t)((r >> 3) & 1);
    p->quota = 4000;
}

static void barrier_setup(void) {
    lc_barrier_init(&barrier, plan.threads);
    for (int row = 0; row < 2; row++)
        for (int i = 0; i < WORKERS_MAX * 16; i++) slots[row][i] = 0;
}

static int32_t barrier_work(void *arg) {
    worker *w = arg;
    wait_for_go();
    for (uint64_t g = 1; g <= w->quota && !stopped(); g++) {
        uint64_t r = next_random(&w->random);
        slots[g & 1][w->index * 16] = g;
        if (plan.shape == 0) {
            if ((r & 1023) == 0) lc_time_sleep_microseconds(20 + (int64_t)(r >> 56) % 50);
            else if ((r & 31) == 1) yield_cpu();
        } else if (g % 16 == 0 && (g / 16) % plan.threads == w->index) {
            lc_time_sleep_microseconds(20 + (int64_t)(r >> 56) % 50);
        }
        set_phase(w, PHASE_BLOCK);
        lc_barrier_wait(&barrier);
        set_phase(w, PHASE_RUN);
        for (uint32_t i = 0; i < plan.threads; i++) {
            uint64_t seen = slots[g & 1][i * 16];
            if (seen != g) breach(w, g, "a thread past the barrier before another came", seen, g);
        }
        count_op(w, g);
    }
    worker_done(w);
    return 0;
}

static bool barrier_check(void) {
    for (uint32_t i = 0; i < plan.threads; i++) barrier_generations += atomic_load(&workers[i].ops);
    bool ok = check_equal("threads at the barrier at the end", atomic_load(&barrier.count), 0);
    ok &= check_equal("the barrier's generations", atomic_load(&barrier.phase), plan.quota);
    return ok;
}

static void barrier_dump(void) {
    say("  lc_barrier: count ");
    say_unsigned(atomic_load(&barrier.count));
    say(", phase ");
    say_unsigned(atomic_load(&barrier.phase));
    say(", threshold ");
    say_unsigned(barrier.threshold);
    lc_print_newline(TEST_FD);
}

static bool barrier_summary(void) {
    say("  ");
    say_unsigned(barrier_generations);
    say(" passes of a barrier\n");
    return barrier_generations > 0;
}

static const torture_kind barrier_kind = {
    "lc_barrier", barrier_plan, barrier_setup, barrier_work, barrier_check, barrier_dump, barrier_summary,
};

static void test_barrier(void) {
    torture(&barrier_kind);
}

/* =====================================================================
 * lc_once
 * ===================================================================== */

#define ONCES 64

static lc_once onces[ONCES];
static _Atomic(uint32_t) once_runs[ONCES];
static volatile uint64_t once_values[ONCES];
static volatile uint32_t once_next;      /* written only by the function that runs */
static uint64_t once_tag;                /* what this batch's values hold, besides the index */
static uint32_t once_shape;
static uint64_t once_batches, once_calls;

/* The gate between batches, of the test's own atomics, not of a primitive
 * under test: the last thread to arrive checks the batch and starts the
 * next. */
static _Atomic(uint32_t) gate_arrived;
static _Atomic(uint32_t) gate_batch;

/* Runs once per lc_once: as the threads call the onces in the same order,
 * only the first that is not done can be running, so this knows which it
 * is from once_next. */
static void once_function(void) {
    uint32_t i = once_next;
    if (i >= ONCES) {
        breach(NULL, i, "the once function ran more often than there are onces", i, ONCES - 1);
        return;
    }
    atomic_fetch_add_explicit(&once_runs[i], 1, memory_order_relaxed);
    if (once_shape == 1 && (i & 7) == 3) yield_cpu();
    if ((i & 31) == 17) lc_time_sleep_microseconds(20);
    once_values[i] = once_tag ^ i;
    once_next = i + 1;
}

static void once_plan(round_plan *p, uint64_t r) {
    p->pairs = false;
    p->threads = 2 + (uint32_t)(r % 3);
    p->jitter = ((r >> 2) & 1) != 0;
    p->shape = (uint32_t)((r >> 3) & 1);
    p->quota = 100;   /* batches */
}

static void once_reset(uint64_t batch) {
    for (int i = 0; i < ONCES; i++) {
        onces[i] = (lc_once)LC_ONCE_INIT;
        atomic_store_explicit(&once_runs[i], 0, memory_order_relaxed);
        once_values[i] = 0;
    }
    once_next = 0;
    once_tag = mix(batch + 1) & ~(uint64_t)0xff;
}

static void once_setup(void) {
    once_shape = plan.shape;
    once_reset(0);
    atomic_store(&gate_arrived, 0);
    atomic_store(&gate_batch, 0);
}

/* Waits at the gate after batch `batch`; the last to come checks it and
 * starts the next. */
static void once_gate(worker *w, uint64_t batch) {
    uint32_t arrived = atomic_fetch_add_explicit(&gate_arrived, 1, memory_order_acq_rel) + 1;
    if (arrived == plan.threads) {
        for (uint32_t i = 0; i < ONCES; i++) {
            uint32_t runs = atomic_load_explicit(&once_runs[i], memory_order_relaxed);
            if (runs != 1) breach(w, batch, "an lc_once's function did not run once", runs, 1);
        }
        if (once_next != ONCES) breach(w, batch, "lc_once functions run", once_next, ONCES);
        once_reset(batch + 1);
        atomic_store_explicit(&gate_arrived, 0, memory_order_relaxed);
        atomic_store_explicit(&gate_batch, (uint32_t)batch + 1, memory_order_release);
        return;
    }
    while (atomic_load_explicit(&gate_batch, memory_order_acquire) == (uint32_t)batch && !stopped())
        yield_cpu();
}

static int32_t once_work(void *arg) {
    worker *w = arg;
    wait_for_go();
    for (uint64_t batch = 0; batch < w->quota && !stopped(); batch++) {
        for (uint32_t i = 0; i < ONCES && !stopped(); i++) {
            set_phase(w, PHASE_BLOCK);
            lc_call_once(&onces[i], once_function);
            set_phase(w, PHASE_RUN);
            uint32_t runs = atomic_load_explicit(&once_runs[i], memory_order_relaxed);
            if (runs != 1) breach(w, batch, "an lc_once returned with its function run other than once", runs, 1);
            uint64_t value = once_values[i];
            if (value != (once_tag ^ i)) breach(w, batch, "an lc_once returned before its function's write", value, once_tag ^ i);
            w->count[0]++;
            count_op(w, batch * ONCES + i + 1);
        }
        once_gate(w, batch);
    }
    worker_done(w);
    return 0;
}

static bool once_check(void) {
    for (uint32_t i = 0; i < plan.threads; i++) once_calls += workers[i].count[0];
    once_batches += plan.quota;
    return check_equal("batches of lc_once", atomic_load(&gate_batch), plan.quota);
}

static void once_dump(void) {
    say("  lc_once: batch ");
    say_unsigned(atomic_load(&gate_batch));
    say(", ");
    say_unsigned(atomic_load(&gate_arrived));
    say(" threads at its gate, function next for once ");
    say_unsigned(once_next);
    uint32_t i = once_next < ONCES ? once_next : ONCES - 1;
    say(", whose word is ");
    say_unsigned(atomic_load(&onces[i].state));
    lc_print_newline(TEST_FD);
}

static bool once_summary(void) {
    say("  ");
    say_unsigned(once_batches);
    say(" batches of ");
    say_unsigned(ONCES);
    say(" lc_onces, ");
    say_unsigned(once_calls);
    say(" calls\n");
    return once_calls > 0;
}

static const torture_kind once_kind = {
    "lc_once", once_plan, once_setup, once_work, once_check, once_dump, once_summary,
};

static void test_once(void) {
    torture(&once_kind);
}

/* =====================================================================
 * main
 * ===================================================================== */

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);
    uint64_t seconds = torture_seconds(DEFAULT_SECONDS);
    run_seed = torture_env_number("LIGHTC_TORTURE_SEED", 0, UINT64_MAX);
    if (run_seed == 0) run_seed = mix((uint64_t)now_ns());
    share_ms = (int64_t)(seconds * 1000 / PRIMITIVES);
    say("torture_sync: ");
    say_unsigned(seconds);
    say(" s in all, ");
    say_signed(share_ms);
    say(" ms a primitive; LIGHTC_TORTURE_SEED=");
    say_unsigned(run_seed);
    lc_print_newline(TEST_FD);

    int64_t limit = share_ms + WATCHDOG_MS + TEST_MARGIN_MS;
    TEST_RUN_TIMEOUT(test_spinlock, limit);
    TEST_RUN_TIMEOUT(test_mutex, limit);
    TEST_RUN_TIMEOUT(test_condvar, limit);
    TEST_RUN_TIMEOUT(test_rwlock, limit);
    TEST_RUN_TIMEOUT(test_barrier, limit);
    TEST_RUN_TIMEOUT(test_once, limit);
    return test_main();
}
