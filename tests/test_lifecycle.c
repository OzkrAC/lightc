/*
 * test_lifecycle.c — tests for lightc atexit registration, lc_exit and
 * returning from main.
 *
 * lc_exit and returning from main end the process, so those tests run in
 * a child: a forked one for lc_exit, a re-executed one for main.
 */

#include "test.h"
#include <lightc/lifecycle.h>
#include <lightc/signal.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>

/* ===== M3: lc_exit reentrancy guard =====
 *
 * lc_exit terminates the process, so we observe handler execution from a forked
 * child through a MAP_SHARED page, then reap the child and inspect the counts.
 *
 * The handler re-enters lc_exit exactly once. With the reentrancy guard the
 * re-entrant call terminates immediately, so the handler runs once (count == 1).
 * Without it, the re-entrant lc_exit re-runs the whole handler chain from the
 * top, so the handler runs twice (count == 2) — the double-close/double-free bug.
 */
static volatile int32_t *exit_counter;  /* [0] = executions, [1] = re-enter latch */

static void reentrant_exit_handler(void) {
    exit_counter[0]++;
    if (exit_counter[1] == 0) {
        exit_counter[1] = 1;
        lc_exit(0);  /* re-enter — noreturn */
    }
}

static void test_exit_reentrancy_guard(void) {
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_ASSERT(page != MAP_FAILED);
    exit_counter = (volatile int32_t *)page;
    exit_counter[0] = 0;
    exit_counter[1] = 0;

    lc_sysret pid = lc_kernel_fork();
    TEST_ASSERT(pid >= 0);
    if (pid == 0) {
        /* Child: register the re-entering handler and exit. lc_exit is noreturn,
         * so the child never falls back into the test harness. */
        (void)lc_atexit(reentrant_exit_handler);
        lc_exit(0);
    }

    /* Parent: reap the child, then check how many times the handler ran. */
    int32_t status = 0;
    lc_kernel_wait_for_child((int32_t)pid, &status, 0);

    TEST_ASSERT_EQ(exit_counter[0], 1);  /* handler ran exactly once */

    lc_kernel_unmap_memory(page, 4096);
}

/* ===== Shutdown signals =====
 *
 * lc_lifecycle_enable_shutdown_signals makes SIGTERM and SIGINT run the
 * exit handlers, through lc_exit(0). A forked child enables them and sends
 * itself SIGTERM. Its exit handler sends it SIGINT, which comes while the
 * handlers run and must be ignored, so that the handler goes on. */
static volatile int32_t *shutdown_counter;   /* [0] handler starts, [1] handler ends */

static void shutdown_exit_handler(void) {
    shutdown_counter[0]++;
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGINT);
    shutdown_counter[1]++;
}

static void test_shutdown_signal_runs_handlers(void) {
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(page != MAP_FAILED);
    shutdown_counter = (volatile int32_t *)page;

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        (void)lc_atexit(shutdown_exit_handler);
        lc_lifecycle_enable_shutdown_signals();
        (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);
        lc_kernel_exit(99);   /* not reached: the SIGTERM exits */
    }
    int32_t status = -1;
    (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    TEST_ASSERT_EQ(status & 0x7f, 0);   /* not ended by a signal */
    TEST_ASSERT_EQ(status, 0);          /* lc_exit(0) */
    TEST_ASSERT_EQ(shutdown_counter[0], 1);
    TEST_ASSERT_EQ(shutdown_counter[1], 1);   /* the SIGINT did not end it early */
    lc_kernel_unmap_memory(page, 4096);
}

/* ===== test_atexit_register ===== */

static void dummy_atexit_handler(void) {
    /* intentionally empty */
}

static void test_atexit_register(void) {
    TEST_ASSERT_OK(lc_atexit(dummy_atexit_handler));
}

/* ===== test_atexit_overflow ===== */

static void overflow_handler_0(void) {}
static void overflow_handler_1(void) {}

static void test_atexit_overflow(void) {
    /*
     * The test runs in a process of its own, whose table starts empty: what
     * test_atexit_register registered stayed in that test's process. Fill
     * every slot. We alternate between two different function pointers to
     * avoid any dedup the implementation might do.
     */
    int registered = 0;

    for (; registered < LC_MAX_ATEXIT_HANDLERS; registered++) {
        lc_atexit_func fn = (registered % 2 == 0)
            ? overflow_handler_0
            : overflow_handler_1;
        lc_result r = lc_atexit(fn);
        if (r.error != 0) {
            /* Registration failed before we expected — report it */
            TEST_ASSERT_OK(r);
            return;
        }
    }

    /* Table should now be full — next registration must fail */
    TEST_ASSERT_ERR(lc_atexit(dummy_atexit_handler));
}

/* ===== returning from main runs the handlers and ends the whole process =====
 *
 * Returning from main must run the lc_atexit handlers, as lc_exit does, and
 * then end every thread, as exit_group does. The test re-executes this
 * binary (/proc/self/exe) with MAIN_RETURN_MODE as argv[1] and the number
 * of the write end of a pipe as argv[2]. In that mode main registers a
 * handler that writes MAIN_RETURN_MARK to the pipe, starts a worker that
 * sleeps for a minute, waits until the worker runs, and returns
 * MAIN_RETURN_STATUS. The child must exit with that status within 1 s, and
 * the mark must be in the pipe. If _start ended only the main thread
 * (SYS_exit), the sleeping worker would keep the process alive: the parent
 * then kills the child after 1 s and the test fails. If _start made the
 * exit_group without running the handlers, the pipe is empty.
 *
 * Under qemu-user without a binfmt handler for the guest arch, the host
 * kernel cannot exec the binary and execve fails with ENOEXEC: the child
 * prints SKIP: then. Natively, re-executing the running binary cannot fail
 * that way, and any other exec failure is a test failure.
 */
#define MAIN_RETURN_MODE        "--main-returns-with-sleeping-thread"
#define MAIN_RETURN_STATUS      7
#define MAIN_RETURN_MARK        'H'
#define MAIN_RETURN_SKIPPED     77    /* exec failed with ENOEXEC */
#define MAIN_RETURN_NO_FD       97    /* argv[2] is not a file descriptor's number */
#define MAIN_RETURN_NO_HANDLER  98    /* child could not register its handler */
#define MAIN_RETURN_NO_THREAD   99    /* child could not start its worker */
#define MAIN_RETURN_NO_EXEC     127   /* forked child could not exec the suite */
#define ERRNO_NOEXEC            8     /* ENOEXEC: exec format error */

static _Atomic(int32_t) main_return_worker_running;
static int32_t main_return_fd = -1;   /* where the handler writes its mark */

static int32_t main_return_sleeping_worker(void *arg) {
    (void)arg;
    atomic_store(&main_return_worker_running, 1);
    lc_timespec minute = { .seconds = 60, .nanoseconds = 0 };
    lc_kernel_sleep(&minute);
    return 0;
}

static void main_return_atexit_handler(void) {
    char mark = MAIN_RETURN_MARK;
    (void)lc_kernel_write_bytes(main_return_fd, &mark, 1);
}

/* main in MAIN_RETURN_MODE: return while the worker sleeps. */
static int main_return_child(const char *fd_text) {
    int32_t fd = 0;
    for (const char *c = fd_text; *c != '\0'; c++) {
        if (*c < '0' || *c > '9' || fd > 100000) return MAIN_RETURN_NO_FD;
        fd = fd * 10 + (*c - '0');
    }
    main_return_fd = fd;
    if (lc_atexit(main_return_atexit_handler).error)
        return MAIN_RETURN_NO_HANDLER;
    lc_thread worker;
    if (lc_thread_create(&worker, main_return_sleeping_worker, NULL).error)
        return MAIN_RETURN_NO_THREAD;
    while (atomic_load(&main_return_worker_running) == 0)
        lc_time_sleep_milliseconds(1);
    return MAIN_RETURN_STATUS;
}

static void test_main_return_ends_process(void) {
    int32_t pipe_fds[2];
    TEST_REQUIRE(lc_kernel_create_pipe(pipe_fds, 0) == 0);
    char fd_text[12];
    int32_t length = 0;
    for (int32_t fd = pipe_fds[1]; length == 0 || fd > 0; fd /= 10) fd_text[length++] = '0' + fd % 10;
    for (int32_t i = 0; i < length / 2; i++) {
        char c = fd_text[i];
        fd_text[i] = fd_text[length - 1 - i];
        fd_text[length - 1 - i] = c;
    }
    fd_text[length] = '\0';

    lc_sysret pid = lc_kernel_fork();
    TEST_ASSERT(pid >= 0);
    if (pid < 0) return;
    if (pid == 0) {
        char *argv[] = { "/proc/self/exe", MAIN_RETURN_MODE, fd_text, NULL };
        char *envp[] = { NULL };
        lc_sysret ret = lc_kernel_execute("/proc/self/exe", argv, envp);
        if (ret == -ERRNO_NOEXEC) {
            _test_print_text("SKIP: cannot re-execute the suite binary, execve(/proc/self/exe) = -8 "
                             "(ENOEXEC: no binfmt handler for this arch?)\n");
            lc_kernel_exit(MAIN_RETURN_SKIPPED);
        }
        _test_print_text("  execve(/proc/self/exe) = ");
        lc_print_signed(TEST_FD, ret);
        lc_print_newline(TEST_FD);
        lc_kernel_exit(MAIN_RETURN_NO_EXEC);
    }
    (void)lc_kernel_close_file(pipe_fds[1]);

    int32_t status = 0;
    lc_sysret reaped;
    int64_t start = lc_time_start_timer();
    while ((reaped = lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG)) == 0
           && lc_time_elapsed_milliseconds(start) < 1000)
        lc_time_sleep_milliseconds(5);

    if (reaped == 0) {
        _test_print_text("  child still running 1 s after main returned; killing it\n");
        lc_kernel_send_signal((int32_t)pid, SIGKILL);
        lc_kernel_wait_for_child((int32_t)pid, &status, 0);
    } else if (status == (MAIN_RETURN_SKIPPED << 8)) {
        (void)lc_kernel_close_file(pipe_fds[0]);
        return;
    } else if (status != (MAIN_RETURN_STATUS << 8)) {
        _test_print_text("  child wait status = ");
        lc_print_signed(TEST_FD, status);
        lc_print_newline(TEST_FD);
    }

    /* The child has exited, and with it every copy of the write end. */
    char mark = 0;
    lc_sysret got = lc_kernel_read_bytes(pipe_fds[0], &mark, 1);
    (void)lc_kernel_close_file(pipe_fds[0]);

    TEST_ASSERT_EQ(reaped, pid);                          /* exited within 1 s */
    TEST_ASSERT_EQ(status, MAIN_RETURN_STATUS << 8);      /* with main's value */
    TEST_ASSERT_EQ(got, 1);                               /* its handler ran */
    TEST_ASSERT_EQ(mark, MAIN_RETURN_MARK);
}

/* ===== One owner for the exit =====
 *
 * The thread whose lc_exit comes first owns the exit. It runs the handlers,
 * popping them until none is left, so that a handler registered by a
 * handler runs next; an lc_exit on any other thread ends only that thread,
 * and an lc_atexit on any other returns LC_ERR_BUSY. Each test forks a
 * child that ends through lc_exit, whose handlers record what ran in a page
 * that it shares with the test. Every wait of a child, and of the test for
 * it, is bounded, by OWNER_WAIT_MS and OWNER_REAP_MS.
 */
#define OWNER_WAIT_MS   2000
#define OWNER_REAP_MS   5000
#define OWNER_CODE      3
#define OTHER_CODE      5
#define OWNER_NO_THREAD 99
#define OWNER_TRIALS    500
#define OWNER_TRIAL_MS  1000
#define OWNER_MAX_DELAY 2000
#define OWNER_NO_RESULT (-1)

_Static_assert(LC_MAX_ATEXIT_HANDLERS == 32, "one counting handler per slot below");

typedef struct {
    _Atomic(int32_t) runs;              /* handlers that ran, in order[] */
    _Atomic(int32_t) order[8];
    _Atomic(int32_t) chain_started;
    _Atomic(int32_t) other_running;
    _Atomic(int32_t) other_exiting;     /* the other thread is about to call lc_exit */
    _Atomic(int32_t) other_returned;    /* and its lc_exit returned, as it must not */
    _Atomic(int32_t) chain_finished;
    _Atomic(int32_t) result;            /* an lc_atexit's .error, or OWNER_NO_RESULT */
    _Atomic(int32_t) ran[LC_MAX_ATEXIT_HANDLERS];
    _Atomic(int32_t) asked;             /* registrations the other thread started */
    _Atomic(int32_t) taken;             /* those lc_atexit returned success for */
    _Atomic(int32_t) refused;           /* the error that stopped it, or 0 */
} owner_record;

static owner_record *owner;

enum { RAN_FIRST = 1, RAN_SECOND, RAN_LATE, RAN_OTHER };

static bool owner_map(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(owner_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return false;
    owner = page;
    atomic_store(&owner->result, OWNER_NO_RESULT);
    return true;
}

static void owner_note(int32_t which) {
    int32_t n = atomic_fetch_add(&owner->runs, 1);
    if (n < 8) atomic_store(&owner->order[n], which);
}

/* Wait in a child, for at most OWNER_WAIT_MS, while *word is `value`. */
static void owner_wait_while(_Atomic(int32_t) *word, int32_t value) {
    int64_t start = lc_time_start_timer();
    while (atomic_load(word) == value && lc_time_elapsed_milliseconds(start) < OWNER_WAIT_MS)
        lc_time_sleep_microseconds(100);
}

/* Fork a child that runs body(arg), which ends it, and wait for it for at
 * most OWNER_REAP_MS: its wait status, -1 when it had to be killed, or -2
 * when it could not be forked. */
static int32_t owner_run_child(void (*body)(uint32_t), uint32_t arg) {
    lc_sysret pid = lc_kernel_fork();
    if (pid < 0) return -2;
    if (pid == 0) {
        body(arg);
        lc_kernel_exit(0);
    }
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= OWNER_REAP_MS) {
            (void)lc_kernel_send_signal((int32_t)pid, SIGKILL);
            (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(20);
    }
}

/* --- lc_exit on another thread while the owner runs the handlers --- */

static void owner_start_chain(void) {           /* runs first */
    atomic_store(&owner->chain_started, 1);
}

static void owner_flush_slowly(void) {          /* runs second */
    owner_wait_while(&owner->other_exiting, 0);
    lc_time_sleep_milliseconds(20);
    atomic_store(&owner->chain_finished, 1);
}

static int32_t owner_other_exits(void *arg) {
    (void)arg;
    owner_wait_while(&owner->chain_started, 0);
    atomic_store(&owner->other_exiting, 1);
    lc_exit(OTHER_CODE);
}

static void owner_exit_beside_an_exiting_thread(uint32_t arg) {
    (void)arg;
    (void)lc_atexit(owner_flush_slowly);
    (void)lc_atexit(owner_start_chain);
    lc_thread other;
    if (lc_thread_create(&other, owner_other_exits, NULL).error)
        lc_kernel_exit(OWNER_NO_THREAD);
    lc_exit(OWNER_CODE);
}

static void test_exit_on_another_thread_lets_handlers_finish(void) {
    TEST_REQUIRE(owner_map());
    int32_t status = owner_run_child(owner_exit_beside_an_exiting_thread, 0);
    TEST_REQUIRE(status != (OWNER_NO_THREAD << 8));
    TEST_ASSERT_EQ(status, OWNER_CODE << 8);            /* the owner's code */
    TEST_ASSERT_EQ(atomic_load(&owner->other_exiting), 1);
    TEST_ASSERT_EQ(atomic_load(&owner->chain_finished), 1);
    TEST_ASSERT_EQ(atomic_load(&owner->other_returned), 0);
}

/* --- A handler registers another --- */

static void owner_late(void)  { owner_note(RAN_LATE); }
static void owner_first(void) { owner_note(RAN_FIRST); }

static void owner_second(void) {
    owner_note(RAN_SECOND);
    atomic_store(&owner->result, lc_atexit(owner_late).error);
}

static void owner_register_in_a_handler(uint32_t arg) {
    (void)arg;
    (void)lc_atexit(owner_first);
    (void)lc_atexit(owner_second);
    lc_exit(0);
}

static void test_atexit_in_a_handler_runs_next(void) {
    TEST_REQUIRE(owner_map());
    TEST_ASSERT_EQ(owner_run_child(owner_register_in_a_handler, 0), 0);
    TEST_ASSERT_EQ(atomic_load(&owner->result), 0);
    TEST_ASSERT_EQ(atomic_load(&owner->runs), 3);
    TEST_ASSERT_EQ(atomic_load(&owner->order[0]), RAN_SECOND);
    TEST_ASSERT_EQ(atomic_load(&owner->order[1]), RAN_LATE);
    TEST_ASSERT_EQ(atomic_load(&owner->order[2]), RAN_FIRST);
}

/* --- lc_exit on the owner's thread goes on with the chain --- */

static void owner_exit_again(void) {            /* runs first */
    owner_note(RAN_SECOND);
    lc_exit(OTHER_CODE);
}

static void owner_exit_in_a_handler(uint32_t arg) {
    (void)arg;
    (void)lc_atexit(owner_first);
    (void)lc_atexit(owner_exit_again);
    lc_exit(OWNER_CODE);
}

static void test_exit_in_a_handler_goes_on_with_the_chain(void) {
    TEST_REQUIRE(owner_map());
    /* The inner lc_exit runs the rest of the chain and exits with its code. */
    TEST_ASSERT_EQ(owner_run_child(owner_exit_in_a_handler, 0), OTHER_CODE << 8);
    TEST_ASSERT_EQ(atomic_load(&owner->runs), 2);
    TEST_ASSERT_EQ(atomic_load(&owner->order[0]), RAN_SECOND);
    TEST_ASSERT_EQ(atomic_load(&owner->order[1]), RAN_FIRST);
}

/* --- lc_atexit on another thread once the exit has begun --- */

static void owner_others_handler(void) { owner_note(RAN_OTHER); }

static int32_t owner_other_registers(void *arg) {
    (void)arg;
    owner_wait_while(&owner->chain_started, 0);
    atomic_store(&owner->result, lc_atexit(owner_others_handler).error);
    return 0;
}

static void owner_let_the_other_register(void) {
    owner_note(RAN_FIRST);
    atomic_store(&owner->chain_started, 1);
    owner_wait_while(&owner->result, OWNER_NO_RESULT);
}

static void owner_exit_beside_a_registering_thread(uint32_t arg) {
    (void)arg;
    (void)lc_atexit(owner_let_the_other_register);
    lc_thread other;
    if (lc_thread_create(&other, owner_other_registers, NULL).error)
        lc_kernel_exit(OWNER_NO_THREAD);
    lc_exit(0);
}

static void test_atexit_on_another_thread_during_exit_is_busy(void) {
    TEST_REQUIRE(owner_map());
    int32_t status = owner_run_child(owner_exit_beside_a_registering_thread, 0);
    TEST_REQUIRE(status != (OWNER_NO_THREAD << 8));
    TEST_ASSERT_EQ(status, 0);
    TEST_ASSERT_EQ(atomic_load(&owner->result), LC_ERR_BUSY);
    TEST_ASSERT_EQ(atomic_load(&owner->runs), 1);       /* not the other's handler */
}

/* --- lc_exit while another thread registers --- */

#define OWNER_COUNTER(i)                                                    \
    static void owner_counter_##i(void) { atomic_fetch_add(&owner->ran[i], 1); }
#define OWNER_COUNTER_NAME(i) owner_counter_##i,
#define OWNER_EACH_SLOT(m)                                                  \
    m(0)  m(1)  m(2)  m(3)  m(4)  m(5)  m(6)  m(7)  m(8)  m(9)  m(10) m(11) \
    m(12) m(13) m(14) m(15) m(16) m(17) m(18) m(19) m(20) m(21) m(22) m(23) \
    m(24) m(25) m(26) m(27) m(28) m(29) m(30) m(31)

OWNER_EACH_SLOT(OWNER_COUNTER)

static const lc_atexit_func owner_counter[LC_MAX_ATEXIT_HANDLERS] = {
    OWNER_EACH_SLOT(OWNER_COUNTER_NAME)
};

static _Atomic(int32_t) owner_go;       /* set in a child only */

/* The other thread: register owner_counter[0], [1], ... until refused. */
static int32_t owner_registrar(void *arg) {
    (void)arg;
    atomic_store(&owner->other_running, 1);
    while (!atomic_load_explicit(&owner_go, memory_order_acquire)) {}
    for (int32_t i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++) {
        atomic_store(&owner->asked, i + 1);
        lc_result r = lc_atexit(owner_counter[i]);
        if (r.error != 0) {
            atomic_store(&owner->refused, r.error);
            break;
        }
        atomic_store(&owner->taken, i + 1);
    }
    return 0;
}

static void owner_exit_while_registering(uint32_t delay) {
    lc_thread other;
    if (lc_thread_create(&other, owner_registrar, NULL).error)
        lc_kernel_exit(OWNER_NO_THREAD);
    while (!atomic_load(&owner->other_running)) {}
    atomic_store_explicit(&owner_go, 1, memory_order_release);
    for (volatile uint32_t i = 0; i < delay; i++) {}
    lc_exit(0);
}

static void test_exit_while_another_thread_registers(void) {
    TEST_REQUIRE(owner_map());
    uint32_t seed = 12345;
    int32_t trials = 0, failed = 0;
    int64_t start = lc_time_start_timer();
    while (trials < OWNER_TRIALS && lc_time_elapsed_milliseconds(start) < OWNER_TRIAL_MS &&
           failed == 0) {
        seed = seed * 1103515245u + 12345u;
        atomic_store(&owner->other_running, 0);
        atomic_store(&owner->asked, 0);
        atomic_store(&owner->taken, 0);
        atomic_store(&owner->refused, 0);
        for (int32_t i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++) atomic_store(&owner->ran[i], 0);
        int32_t status = owner_run_child(owner_exit_while_registering,
                                         (seed >> 8) % OWNER_MAX_DELAY);
        TEST_REQUIRE(status != (OWNER_NO_THREAD << 8));
        trials++;

        /* Each handler that lc_atexit took ran once. The one in flight at
         * the exit_group ran once if it was taken, and none ran that was
         * refused or not asked for. */
        int32_t asked = atomic_load(&owner->asked);
        int32_t taken = atomic_load(&owner->taken);
        int32_t refused = atomic_load(&owner->refused);
        bool right = status == 0 && (refused == 0 || refused == LC_ERR_BUSY);
        for (int32_t i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++) {
            int32_t ran = atomic_load(&owner->ran[i]);
            if (i < taken ? ran != 1 : i < asked && refused == 0 ? ran > 1 : ran != 0)
                right = false;
        }
        if (!right) {
            failed++;
            _test_print_text("  trial ");
            lc_print_signed(TEST_FD, trials);
            _test_print_text(": wait status ");
            lc_print_signed(TEST_FD, status);
            _test_print_text(", the other thread took ");
            lc_print_signed(TEST_FD, taken);
            _test_print_text(" of ");
            lc_print_signed(TEST_FD, asked);
            _test_print_text(", error ");
            lc_print_signed(TEST_FD, refused);
            _test_print_text(", runs");
            for (int32_t i = 0; i < asked && i < LC_MAX_ATEXIT_HANDLERS; i++) {
                _test_print_text(" ");
                lc_print_signed(TEST_FD, atomic_load(&owner->ran[i]));
            }
            lc_print_newline(TEST_FD);
        }
    }
    TEST_ASSERT_EQ(failed, 0);
}

/* --- lc_atexit refuses NULL --- */

static void test_atexit_refuses_null(void) {
    TEST_ASSERT_EQ(lc_atexit(NULL).error, LC_ERR_INVAL);
    /* It took no slot: all of them are still free. */
    for (int32_t i = 0; i < LC_MAX_ATEXIT_HANDLERS; i++)
        TEST_ASSERT_OK(lc_atexit(dummy_atexit_handler));
    TEST_ASSERT_EQ(lc_atexit(dummy_atexit_handler).error, LC_ERR_FULL);
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;

    if (argc > 2 && lc_string_equal(argv[1], lc_string_length(argv[1]),
                                    MAIN_RETURN_MODE, sizeof(MAIN_RETURN_MODE) - 1))
        return main_return_child(argv[2]);

    test_init(argc, argv);

    /* Each test runs in a process of its own, so the table that
     * test_atexit_overflow fills is empty again in the next test. */
    TEST_RUN(test_exit_reentrancy_guard);
    TEST_RUN(test_shutdown_signal_runs_handlers);

    TEST_RUN(test_atexit_register);
    TEST_RUN(test_atexit_overflow);
    TEST_RUN(test_main_return_ends_process);

    TEST_RUN(test_exit_on_another_thread_lets_handlers_finish);
    TEST_RUN(test_atexit_in_a_handler_runs_next);
    TEST_RUN(test_exit_in_a_handler_goes_on_with_the_chain);
    TEST_RUN(test_atexit_on_another_thread_during_exit_is_busy);
    TEST_RUN(test_exit_while_another_thread_registers);
    TEST_RUN(test_atexit_refuses_null);

    return test_main();
}
