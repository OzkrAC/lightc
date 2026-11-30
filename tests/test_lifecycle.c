/*
 * test_lifecycle.c — tests for lightc atexit registration, lc_exit,
 * returning from main, lc_atfork, and the shutdown signals.
 *
 * lc_exit, returning from main and the shutdown signals end the process,
 * so those tests run in a child: a forked one for lc_exit and the signals,
 * a re-executed one for main and for the mask an exec'd image starts with.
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

/* ===== lc_atfork =====
 *
 * The hooks that lc_atfork registers run around the heap's in each fork of
 * lc_kernel_fork and each clone of lc_kernel_clone without CLONE_VM. Each
 * test registers in a process of its own, the one TEST_RUN forked, so each
 * starts with an empty table. What a child or a hook does is reported in
 * a MAP_SHARED page, which every process the test makes shares, and the
 * hooks allocate, so that a hook run while the heap's locks are held
 * would hang the test.
 */

#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/log.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK, CLONE_SIGHAND */

#define ATFORK_TRAIL 96

typedef struct {
    _Atomic(int32_t) prepares;           /* prepare hooks run, in any process */
    _Atomic(int32_t) parents;
    _Atomic(int32_t) children;
    _Atomic(int32_t) slot_children[LC_MAX_ATFORK_HANDLERS];
    int32_t          trail_length;       /* what the hooks of one process noted */
    char             trail[ATFORK_TRAIL];
    int32_t          child_trail_length; /* and those of the child */
    char             child_trail[ATFORK_TRAIL];
    int32_t          trail_at_return;    /* child_trail_length when the fork returned 0 */
    int32_t          wrong_thread;       /* a hook ran on another thread than it should */
    int32_t          failed_allocations;
    int32_t          fn_saw_child_hook;  /* lc_kernel_clone's fn, after the hooks */
    int32_t          hook_on_child_stack;
    int32_t          vm_fn_ran;
    int32_t          child_status;       /* what a child that checks found */
} atfork_report;

static volatile atfork_report *atfork_shared;
static int32_t atfork_forker_tid;   /* the thread that forks, in the parent */

static bool atfork_map_report(void) {
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return false;
    _Static_assert(sizeof(atfork_report) <= 4096, "the report fits its page");
    atfork_shared = page;
    atfork_forker_tid = lc_kernel_get_thread_id();
    return true;
}

/* A small and a large block, each written, then freed: a hook that ran
 * while the heap's locks were held would wait for ever here. */
static void atfork_allocate(void) {
    lc_result_ptr small = lc_heap_allocate(100);
    lc_result_ptr large = lc_heap_allocate(8192);
    if (lc_ptr_is_ok(small)) ((volatile uint8_t *)small.value)[99] = 1;
    if (lc_ptr_is_ok(large)) ((volatile uint8_t *)large.value)[8191] = 1;
    if (!lc_ptr_is_ok(small) || !lc_ptr_is_ok(large)) atfork_shared->failed_allocations++;
    lc_heap_free(small.value);
    lc_heap_free(large.value);
}

static void atfork_note(bool in_child, char what, int n) {
    volatile atfork_report *r = atfork_shared;
    if (in_child) {
        if (r->child_trail_length + 2 > ATFORK_TRAIL) return;
        r->child_trail[r->child_trail_length] = what;
        r->child_trail[r->child_trail_length + 1] = (char)('0' + n);
        r->child_trail_length += 2;
    } else {
        if (r->trail_length + 2 > ATFORK_TRAIL) return;
        r->trail[r->trail_length] = what;
        r->trail[r->trail_length + 1] = (char)('0' + n);
        r->trail_length += 2;
    }
}

static bool atfork_trail_is(const volatile char *trail, int32_t length, const char *want) {
    size_t n = lc_string_length(want);
    if ((size_t)length != n) return false;
    for (size_t i = 0; i < n; i++)
        if (trail[i] != want[i]) return false;
    return true;
}

static void atfork_print_trail(const char *what, const volatile char *trail, int32_t length) {
    _test_print_text("  ");
    _test_print_text(what);
    _test_print_text(": ");
    for (int32_t i = 0; i < length; i++) {
        char c = trail[i];
        lc_print_string(TEST_FD, &c, 1);
    }
    lc_print_newline(TEST_FD);
}

/* The prepare and parent hooks run on the forking thread; the child's on
 * the child's one thread, whose id is the child's pid. */
static void atfork_check_parent_thread(void) {
    if (lc_kernel_get_thread_id() != atfork_forker_tid) atfork_shared->wrong_thread++;
}

static void atfork_check_child_thread(void) {
    if (lc_kernel_get_thread_id() != lc_kernel_get_process_id()) atfork_shared->wrong_thread++;
}

/* Waits for child pid and returns its wait status. */
static int32_t atfork_reap(lc_sysret pid) {
    int32_t status = -1;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

/* --- The order of the hooks, and that each may allocate and log --- */

static int32_t atfork_log_fd = -1;

#define ATFORK_ORDER_HOOKS(n)                                           \
    static void atfork_order_prepare_##n(void) {                        \
        atfork_check_parent_thread();                                   \
        atfork_allocate();                                              \
        atfork_note(false, 'p', n);                                     \
        if (n == 1) lc_log(LC_LOG_INFO, "prepare");                     \
    }                                                                   \
    static void atfork_order_parent_##n(void) {                         \
        atfork_check_parent_thread();                                   \
        atfork_allocate();                                              \
        atfork_note(false, 'q', n);                                     \
        if (n == 1) lc_log(LC_LOG_INFO, "parent");                      \
    }                                                                   \
    static void atfork_order_child_##n(void) {                          \
        atfork_check_child_thread();                                    \
        atfork_allocate();                                              \
        atfork_note(true, 'c', n);                                      \
        if (n == 1) lc_log(LC_LOG_INFO, "child");                       \
    }
ATFORK_ORDER_HOOKS(0)
ATFORK_ORDER_HOOKS(1)
ATFORK_ORDER_HOOKS(2)

/* Whether the len bytes at text hold "tid:<tid>] <word>\n" exactly once. */
static bool atfork_logged_once(const char *text, size_t len, int32_t tid, const char *word) {
    char want[64];
    lc_format f = lc_format_start(want, sizeof want);
    lc_format_add_text(&f, "tid:");
    lc_format_add_unsigned(&f, (uint64_t)(uint32_t)tid);
    lc_format_add_text(&f, "] ");
    lc_format_add_text(&f, word);
    lc_format_add_char(&f, '\n');
    lc_format_finish(&f);
    size_t n = lc_format_length(&f);
    int found = 0;
    for (size_t i = 0; i + n <= len; i++)
        if (lc_bytes_compare(text + i, want, n) == 0) found++;
    return found == 1;
}

/* Prepare hooks run the last registered first, before the heap's; parent
 * and child hooks in the order of registration, after the heap's, the
 * child's before lc_kernel_fork returns 0 there. Each allocates, and logs
 * into a pipe, which the test then reads: one line from each. */
static void test_atfork_hooks_run_in_order(void) {
    TEST_REQUIRE(atfork_map_report());
    int32_t pipe_fds[2];
    TEST_REQUIRE_EQ(lc_kernel_create_pipe(pipe_fds, O_CLOEXEC | O_NONBLOCK), 0);
    atfork_log_fd = pipe_fds[1];
    lc_log_set_output(atfork_log_fd);
    TEST_REQUIRE_OK(lc_atfork(atfork_order_prepare_0, atfork_order_parent_0, atfork_order_child_0));
    TEST_REQUIRE_OK(lc_atfork(atfork_order_prepare_1, atfork_order_parent_1, atfork_order_child_1));
    TEST_REQUIRE_OK(lc_atfork(atfork_order_prepare_2, atfork_order_parent_2, atfork_order_child_2));

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        atfork_shared->trail_at_return = atfork_shared->child_trail_length;
        lc_kernel_exit(0);
    }
    TEST_ASSERT_EQ(atfork_reap(pid), 0);

    volatile atfork_report *r = atfork_shared;
    if (!atfork_trail_is(r->trail, r->trail_length, "p2p1p0q0q1q2"))
        atfork_print_trail("the parent's hooks ran", r->trail, r->trail_length);
    if (!atfork_trail_is(r->child_trail, r->child_trail_length, "c0c1c2"))
        atfork_print_trail("the child's hooks ran", r->child_trail, r->child_trail_length);
    TEST_ASSERT(atfork_trail_is(r->trail, r->trail_length, "p2p1p0q0q1q2"));
    TEST_ASSERT(atfork_trail_is(r->child_trail, r->child_trail_length, "c0c1c2"));
    TEST_ASSERT_EQ(r->trail_at_return, 6);    /* every child hook, before the return */
    TEST_ASSERT_EQ(r->wrong_thread, 0);
    TEST_ASSERT_EQ(r->failed_allocations, 0);

    char text[512];
    lc_sysret got = lc_kernel_read_bytes(pipe_fds[0], text, sizeof text);
    TEST_REQUIRE(got > 0);
    int lines = 0;
    for (lc_sysret i = 0; i < got; i++) lines += text[i] == '\n';
    TEST_ASSERT_EQ(lines, 3);
    TEST_ASSERT(atfork_logged_once(text, (size_t)got, atfork_forker_tid, "prepare"));
    TEST_ASSERT(atfork_logged_once(text, (size_t)got, atfork_forker_tid, "parent"));
    TEST_ASSERT(atfork_logged_once(text, (size_t)got, (int32_t)pid, "child"));
}

/* --- Counting hooks --- */

static void atfork_count_prepare(void) {
    atfork_allocate();
    atomic_fetch_add(&atfork_shared->prepares, 1);
}

static void atfork_count_parent(void) {
    atfork_allocate();
    atomic_fetch_add(&atfork_shared->parents, 1);
}

static void atfork_count_child(void) {
    atfork_allocate();
    atomic_fetch_add(&atfork_shared->children, 1);
}

/* --- lc_kernel_clone --- */

#define ATFORK_STACK (64 * 1024)
static uint8_t atfork_clone_stack[ATFORK_STACK];   /* each child has its own copy */
static uint8_t atfork_vm_stack[ATFORK_STACK];
static int32_t atfork_child_hook_ran;              /* in the child's copy */

static void atfork_clone_child_hook(void) {
    uint8_t here = 0;
    uintptr_t at = (uintptr_t)&here;
    if (at >= (uintptr_t)atfork_clone_stack && at < (uintptr_t)atfork_clone_stack + ATFORK_STACK)
        atfork_shared->hook_on_child_stack = 1;
    atfork_child_hook_ran = 1;
    atfork_count_child();
}

static int atfork_clone_fn(void *arg) {
    (void)arg;
    atfork_shared->fn_saw_child_hook = atfork_child_hook_ran;
    return 0;
}

static int atfork_vm_fn(void *arg) {
    (void)arg;
    atfork_shared->vm_fn_ran = 1;
    return 0;
}

/* lc_kernel_clone without CLONE_VM runs the hooks, the child's on the
 * child's stack before fn; with CLONE_VM it runs none. */
static void test_atfork_hooks_run_around_clone(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_REQUIRE_OK(lc_atfork(atfork_count_prepare, atfork_count_parent, atfork_clone_child_hook));

    lc_sysret pid = lc_kernel_clone(SIGCHLD, atfork_clone_stack + ATFORK_STACK, atfork_clone_fn, NULL);
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->children), 1);
    TEST_ASSERT_EQ(atfork_shared->fn_saw_child_hook, 1);
    TEST_ASSERT_EQ(atfork_shared->hook_on_child_stack, 1);
    TEST_ASSERT_EQ(atfork_shared->failed_allocations, 0);

    /* A vfork that shares the memory: no hook. Under qemu-user, which
     * makes it a fork, lc_kernel_clone still sees CLONE_VM. */
    pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, atfork_vm_stack + ATFORK_STACK,
                          atfork_vm_fn, NULL);
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atfork_shared->vm_fn_ran, 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->children), 1);
}

/* A clone that the kernel refuses runs the prepare and the parent hooks,
 * and no child's: CLONE_SIGHAND without CLONE_VM is EINVAL. */
static void test_atfork_failed_clone_runs_prepare_and_parent(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_REQUIRE_OK(lc_atfork(atfork_count_prepare, atfork_count_parent, atfork_count_child));
    lc_sysret pid = lc_kernel_clone(CLONE_SIGHAND | SIGCHLD, atfork_clone_stack + ATFORK_STACK,
                                    atfork_clone_fn, NULL);
    if (pid > 0) (void)atfork_reap(pid);
    TEST_ASSERT_EQ(pid, -LC_ERR_INVAL);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->children), 0);
}

/* --- The slots --- */

/* 16 registrations fit, and each runs; the 17th gives LC_ERR_FULL, also in
 * a child, which keeps its parent's. */
static void test_atfork_sixteen_slots(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_ASSERT_EQ(LC_MAX_ATFORK_HANDLERS, 16);
    for (int i = 0; i < LC_MAX_ATFORK_HANDLERS; i++)
        TEST_REQUIRE_OK(lc_atfork(atfork_count_prepare, atfork_count_parent, atfork_count_child));
    lc_result full = lc_atfork(atfork_count_prepare, atfork_count_parent, atfork_count_child);
    TEST_ASSERT_EQ(full.error, LC_ERR_FULL);

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        lc_result again = lc_atfork(atfork_count_prepare, NULL, NULL);
        atfork_shared->child_status = again.error;
        lc_kernel_exit(0);
    }
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), 16);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), 16);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->children), 16);
    TEST_ASSERT_EQ(atfork_shared->child_status, LC_ERR_FULL);
}

/* Any hook may be NULL, but not all three, which take no slot. */
static void test_atfork_null_hooks(void) {
    TEST_REQUIRE(atfork_map_report());
    lc_result none = lc_atfork(NULL, NULL, NULL);
    TEST_ASSERT_EQ(none.error, LC_ERR_INVAL);
    TEST_REQUIRE_OK(lc_atfork(atfork_count_prepare, NULL, NULL));
    TEST_REQUIRE_OK(lc_atfork(NULL, atfork_count_parent, NULL));
    TEST_REQUIRE_OK(lc_atfork(NULL, NULL, atfork_count_child));

    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) lc_kernel_exit(0);
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), 1);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->children), 1);

    /* The refused one took none of the 16. */
    for (int i = 3; i < LC_MAX_ATFORK_HANDLERS; i++)
        TEST_REQUIRE_OK(lc_atfork(NULL, NULL, atfork_count_child));
    TEST_ASSERT_EQ(lc_atfork(NULL, NULL, atfork_count_child).error, LC_ERR_FULL);
}

/* The child hook runs once in each child, of each fork. */
#define ATFORK_CHILDREN 50

static void test_atfork_child_hook_runs_once_per_child(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_REQUIRE_OK(lc_atfork(atfork_count_prepare, atfork_count_parent, atfork_count_child));
    int wrong = 0;
    for (int i = 0; i < ATFORK_CHILDREN; i++) {
        atomic_store(&atfork_shared->children, 0);
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) lc_kernel_exit(atomic_load(&atfork_shared->children) == 1 ? 0 : 1);
        if (atfork_reap(pid) != 0 || atomic_load(&atfork_shared->children) != 1) wrong++;
    }
    TEST_ASSERT_EQ(wrong, 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->prepares), ATFORK_CHILDREN);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->parents), ATFORK_CHILDREN);
}

/* A child keeps its parent's registrations, and its own are its own: a
 * grandchild runs the child hooks of both, and the parent's next fork
 * only its own. */
static void atfork_slot_child_0(void) { atomic_fetch_add(&atfork_shared->slot_children[0], 1); }
static void atfork_slot_child_1(void) { atomic_fetch_add(&atfork_shared->slot_children[1], 1); }

static void test_atfork_child_keeps_registrations(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_REQUIRE_OK(lc_atfork(NULL, NULL, atfork_slot_child_0));
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) {
        int32_t status = 1;
        if (lc_atfork(NULL, NULL, atfork_slot_child_1).error == 0) {
            lc_sysret grandchild = lc_kernel_fork();
            if (grandchild == 0) lc_kernel_exit(0);
            if (grandchild > 0) status = atfork_reap(grandchild);
        }
        lc_kernel_exit(status == 0 ? 0 : 1);
    }
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[0]), 2);   /* child, grandchild */
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[1]), 1);   /* grandchild */

    pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) lc_kernel_exit(0);
    TEST_ASSERT_EQ(atfork_reap(pid), 0);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[0]), 3);
    TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[1]), 1);
}

/* A hook that a prepare hook registers takes no part in that fork, so its
 * parent and child hooks do not run without its prepare hook: it runs
 * from the next fork. */
static int32_t atfork_late_prepares;
static int32_t atfork_late_parents;

static void atfork_late_prepare(void) { atfork_late_prepares++; }
static void atfork_late_parent(void) { atfork_late_parents++; }
static void atfork_late_child(void) { atomic_fetch_add(&atfork_shared->slot_children[1], 1); }

static void atfork_registering_prepare(void) {
    if (atomic_fetch_add(&atfork_shared->prepares, 1) == 0 &&
        lc_atfork(atfork_late_prepare, atfork_late_parent, atfork_late_child).error != 0)
        atfork_shared->child_status = -1;
}

static void test_atfork_hook_registered_in_a_fork_runs_from_the_next(void) {
    TEST_REQUIRE(atfork_map_report());
    TEST_REQUIRE_OK(lc_atfork(atfork_registering_prepare, NULL, atfork_slot_child_0));
    for (int fork = 1; fork <= 2; fork++) {
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) lc_kernel_exit(0);
        TEST_ASSERT_EQ(atfork_reap(pid), 0);
        TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[0]), fork);
        TEST_ASSERT_EQ(atfork_late_prepares, fork - 1);
        TEST_ASSERT_EQ(atfork_late_parents, fork - 1);
        TEST_ASSERT_EQ(atomic_load(&atfork_shared->slot_children[1]), fork - 1);
    }
    TEST_ASSERT_EQ(atfork_shared->child_status, 0);
}

/* --- Registration beside other threads and forks ---
 *
 * In each round a worker process starts RACE_THREADS threads, which make
 * RACE_ATTEMPTS registrations each, of hooks of their own, a little apart,
 * while the worker's main thread goes round the fork's hooks over and
 * over: mostly with a clone that the kernel refuses, CLONE_SIGHAND without
 * CLONE_VM, which runs the prepare and parent hooks and makes no process,
 * so that it looks at the slots many times while a registration goes on,
 * and every RACE_FORK_EVERY-th time with a fork, which runs the child's
 * too. Each time, every registration that had returned before it began
 * runs its hooks, and any other runs all of them or none: one that read a
 * slot before its hooks were stored, as when the count is published
 * first, runs a parent or child hook without its prepare. Of the 32
 * registrations, 16 take the slots and 16 get LC_ERR_FULL. The threads
 * start before the forks do, as qemu-user 8.2 hangs a child forked while
 * a thread starts one, at the child's own first thread start (see
 * regress/HEAP-fork-locks). */
#define RACE_THREADS    4
#define RACE_ATTEMPTS   8
#define RACE_IDS        (RACE_THREADS * RACE_ATTEMPTS)
#define RACE_ROUNDS     50
#define RACE_FORK_EVERY 32

typedef struct {
    _Atomic(int32_t) child_ran[RACE_IDS];
    int32_t          forks;
    int32_t          clones;        /* refused clones */
    int32_t          overlapped;    /* of both, made while registrations went on */
} atfork_race_report;

static volatile atfork_race_report *atfork_race;
static int32_t atfork_race_prepared[RACE_IDS];   /* the worker's; only its main thread forks */
static int32_t atfork_race_parented[RACE_IDS];
static _Atomic(int32_t) atfork_race_registered[RACE_IDS];
static _Atomic(int32_t) atfork_race_ready;
static _Atomic(int32_t) atfork_race_go;
static _Atomic(int32_t) atfork_race_done;
static _Atomic(int32_t) atfork_race_ok;
static _Atomic(int32_t) atfork_race_full;
static _Atomic(int32_t) atfork_race_other;

#define RACE_EACH(X)                                                    \
    X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11)       \
    X(12) X(13) X(14) X(15) X(16) X(17) X(18) X(19) X(20) X(21) X(22)   \
    X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31)
#define RACE_HOOKS(n)                                                   \
    static void atfork_race_prepare_##n(void) { atfork_race_prepared[n]++; } \
    static void atfork_race_parent_##n(void) { atfork_race_parented[n]++; }  \
    static void atfork_race_child_##n(void) { atomic_fetch_add(&atfork_race->child_ran[n], 1); }
RACE_EACH(RACE_HOOKS)
#define RACE_PREPARE(n) atfork_race_prepare_##n,
#define RACE_PARENT(n) atfork_race_parent_##n,
#define RACE_CHILD(n) atfork_race_child_##n,
static const lc_atfork_func atfork_race_prepares[RACE_IDS] = { RACE_EACH(RACE_PREPARE) };
static const lc_atfork_func atfork_race_parents[RACE_IDS] = { RACE_EACH(RACE_PARENT) };
static const lc_atfork_func atfork_race_children[RACE_IDS] = { RACE_EACH(RACE_CHILD) };

static int32_t atfork_race_thread(void *arg) {
    int32_t first = (int32_t)(intptr_t)arg * RACE_ATTEMPTS;
    atomic_fetch_add(&atfork_race_ready, 1);
    while (atomic_load(&atfork_race_go) == 0) {}
    for (int32_t id = first; id < first + RACE_ATTEMPTS; id++) {
        lc_result r = lc_atfork(atfork_race_prepares[id], atfork_race_parents[id],
                                atfork_race_children[id]);
        if (r.error == 0) {
            atomic_store_explicit(&atfork_race_registered[id], 1, memory_order_release);
            atomic_fetch_add(&atfork_race_ok, 1);
        } else if (r.error == LC_ERR_FULL) {
            atomic_fetch_add(&atfork_race_full, 1);
        } else {
            atomic_fetch_add(&atfork_race_other, 1);
        }
        lc_time_sleep_microseconds(50);
    }
    atomic_fetch_add(&atfork_race_done, 1);
    return 0;
}

static uint8_t atfork_race_stack[4096];   /* for the clones the kernel refuses */

/* One go round the hooks, with a fork or a refused clone: false when a
 * hook ran without the others of its registration, or a registration that
 * had returned before it began ran no hook. */
static bool atfork_race_once(bool fork) {
    int32_t before[RACE_IDS];
    for (int i = 0; i < RACE_IDS; i++) {
        before[i] = atomic_load_explicit(&atfork_race_registered[i], memory_order_acquire);
        atfork_race_prepared[i] = 0;
        atfork_race_parented[i] = 0;
        if (fork) atomic_store(&atfork_race->child_ran[i], 0);
    }
    if (fork) {
        lc_sysret pid = lc_kernel_fork();
        if (pid == 0) lc_kernel_exit(0);
        if (pid < 0 || atfork_reap(pid) != 0) return false;
        atfork_race->forks++;
    } else {
        lc_sysret pid = lc_kernel_clone(CLONE_SIGHAND | SIGCHLD, atfork_race_stack + sizeof atfork_race_stack,
                                        atfork_clone_fn, NULL);
        if (pid != -LC_ERR_INVAL) {
            if (pid > 0) (void)atfork_reap(pid);
            return false;
        }
        atfork_race->clones++;
    }
    bool whole = true;
    for (int i = 0; i < RACE_IDS; i++) {
        int32_t ran = atfork_race_prepared[i];
        if (ran > 1 || atfork_race_parented[i] != ran) whole = false;
        if (fork && atomic_load(&atfork_race->child_ran[i]) != ran) whole = false;
        if (before[i] && ran != 1) whole = false;
    }
    return whole;
}

/* A worker: 0 when every fork and clone ran whole registrations, and the
 * slots filled as they should. */
static int atfork_race_worker(void) {
    lc_thread threads[RACE_THREADS];
    for (int t = 0; t < RACE_THREADS; t++)
        if (lc_is_err(lc_thread_create(&threads[t], atfork_race_thread, (void *)(intptr_t)t)))
            return 2;
    while (atomic_load(&atfork_race_ready) < RACE_THREADS) lc_time_sleep_microseconds(50);
    atomic_store(&atfork_race_go, 1);
    bool whole = true;
    for (int32_t n = 1; atomic_load(&atfork_race_done) < RACE_THREADS; n++) {
        whole = atfork_race_once(n % RACE_FORK_EVERY == 0) && whole;
        atfork_race->overlapped++;
    }
    for (int t = 0; t < RACE_THREADS; t++) lc_thread_join(&threads[t]);
    whole = atfork_race_once(true) && whole;     /* every registration, after the threads */
    int32_t ran = 0;
    for (int i = 0; i < RACE_IDS; i++) ran += atfork_race_prepared[i];
    if (!whole) return 3;
    if (atomic_load(&atfork_race_ok) != LC_MAX_ATFORK_HANDLERS || ran != LC_MAX_ATFORK_HANDLERS) return 4;
    if (atomic_load(&atfork_race_full) != RACE_IDS - LC_MAX_ATFORK_HANDLERS) return 5;
    if (atomic_load(&atfork_race_other) != 0) return 6;
    return 0;
}

static void test_atfork_registers_beside_threads_and_forks(void) {
    void *page = lc_kernel_map_memory(NULL, 4096, PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    TEST_REQUIRE(page != MAP_FAILED);
    atfork_race = page;
    int failed = 0;
    for (int round = 0; round < RACE_ROUNDS; round++) {
        lc_sysret pid = lc_kernel_fork();
        TEST_REQUIRE(pid >= 0);
        if (pid == 0) lc_kernel_exit(atfork_race_worker());
        int32_t status = atfork_reap(pid);
        if (status != 0) {
            _test_print_text("  round ");
            lc_print_signed(TEST_FD, round);
            _test_print_text(": worker's wait status ");
            lc_print_signed(TEST_FD, status);
            lc_print_newline(TEST_FD);
            failed++;
        }
    }
    _test_print_text("  ");
    lc_print_signed(TEST_FD, atfork_race->forks);
    _test_print_text(" forks and ");
    lc_print_signed(TEST_FD, atfork_race->clones);
    _test_print_text(" refused clones in ");
    lc_print_signed(TEST_FD, RACE_ROUNDS);
    _test_print_text(" rounds, ");
    lc_print_signed(TEST_FD, atfork_race->overlapped);
    _test_print_text(" of them while threads registered\n");
    TEST_ASSERT_EQ(failed, 0);
}

/* ===== Shutdown signals =====
 *
 * lc_lifecycle_enable_shutdown_signals blocks SIGTERM and SIGINT, and
 * SIGHUP on opt-in, and starts a watcher thread, which takes the first
 * that the process is sent and calls lc_exit_by_signal with it: the exit
 * handlers run on the watcher, and the process ends by the signal. Each
 * test forks a child that sets the signals up and is to end, and that
 * notes in a page it shares with the test what its handlers did and what
 * it saw. Every wait of a child, and of the test for it, is bounded, by
 * SHUTDOWN_WAIT_MS and SHUTDOWN_REAP_MS: a child that is still waiting
 * then exits with SHUTDOWN_NOT_ENDED.
 */

#define SHUTDOWN_WAIT_MS        3000
#define SHUTDOWN_REAP_MS        6000
#define SHUTDOWN_NOT_ENDED      99      /* the child's wait to be ended ran out */
#define SHUTDOWN_SETUP_FAILED   98      /* the child could not set its test up */
#define SHUTDOWN_SKIPPED        77      /* the child could not exec its image (ENOEXEC) */

typedef struct {
    _Atomic(int32_t)  started;          /* exit handlers that began */
    _Atomic(int32_t)  finished;         /* those that ran to their end */
    _Atomic(int32_t)  handler_tid;      /* the thread the last of them ran on */
    _Atomic(int32_t)  main_tid;         /* the child's main thread */
    _Atomic(int32_t)  error;            /* what a call of the child returned */
    _Atomic(int32_t)  errors[4];
    _Atomic(int32_t)  signal;           /* a signal the child read */
    _Atomic(int32_t)  statuses[4];      /* wait statuses of the child's children */
    _Atomic(int32_t)  runs[4];          /* runs of a handler, by process */
    _Atomic(uint64_t) masks[4];         /* masks the child and its children read */
    _Atomic(int32_t)  trail_length;
    _Atomic(int32_t)  trail[8];         /* the handlers that ran, in order */
} shutdown_record;

static shutdown_record *shut;

static bool shutdown_map(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shutdown_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return false;
    shut = page;
    return true;
}

/* The bit of signal signo in a mask. */
static uint64_t sig_bit(int signo) {
    return (uint64_t)1 << (signo - 1);
}

#define SHUTDOWN_BITS (sig_bit(LC_SIGTERM) | sig_bit(LC_SIGINT))

/* The calling thread's mask, as rt_sigprocmask reads it. */
static uint64_t current_mask(void) {
    uint64_t mask = 0;
    (void)lc_kernel_set_signal_mask(LC_SIG_BLOCK, NULL, &mask);
    return mask;
}

/* Wait, for at most SHUTDOWN_WAIT_MS, for a signal to end the process,
 * then exit with SHUTDOWN_NOT_ENDED. */
static _Noreturn void shutdown_wait_to_be_ended(void) {
    lc_time_sleep_milliseconds(SHUTDOWN_WAIT_MS);
    lc_kernel_exit(SHUTDOWN_NOT_ENDED);
}

/* Fork a child that runs body, which ends it, and wait for it for at most
 * SHUTDOWN_REAP_MS: its wait status, -1 when it had to be killed, or -2
 * when it could not be forked. */
static int32_t shutdown_run(void (*body)(void)) {
    lc_sysret pid = lc_kernel_fork();
    if (pid < 0) return -2;
    if (pid == 0) {
        body();
        lc_kernel_exit(SHUTDOWN_NOT_ENDED);
    }
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child((int32_t)pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= SHUTDOWN_REAP_MS) {
            (void)lc_kernel_send_signal((int32_t)pid, SIGKILL);
            (void)lc_kernel_wait_for_child((int32_t)pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(50);
    }
}

/* Reap a child of the child, with no bound: the test's own bound covers it. */
static int32_t shutdown_reap(lc_sysret pid) {
    int32_t status = -1;
    if (pid <= 0) return -2;
    while (lc_kernel_wait_for_child((int32_t)pid, &status, 0) == -LC_ERR_INTR) {}
    return status;
}

/* The signal that ended a child, or 0 when it exited or was not reaped. */
static int32_t ended_by(int32_t status) {
    if (status < 0) return 0;
    int32_t signo = status & 0x7f;
    return signo == 0x7f ? 0 : signo;
}

/* Print how a child ended, when a check of it is to fail. */
static void shutdown_print_status(const char *what, int32_t status) {
    _test_print_text("  ");
    _test_print_text(what);
    if (status == -1) {
        _test_print_text(": still running after its bound, so killed\n");
        return;
    }
    if (ended_by(status) != 0) {
        _test_print_text(": killed by signal ");
        lc_print_signed(TEST_FD, ended_by(status));
    } else {
        _test_print_text(": exited with status ");
        lc_print_signed(TEST_FD, (status >> 8) & 0xff);
    }
    lc_print_newline(TEST_FD);
}

static void shutdown_note(int32_t which) {
    int32_t n = atomic_fetch_add(&shut->trail_length, 1);
    if (n < 8) atomic_store(&shut->trail[n], which);
}

/* An exit handler that notes that it ran, and on which thread. */
static void shutdown_handler(void) {
    atomic_fetch_add(&shut->started, 1);
    atomic_store(&shut->handler_tid, lc_kernel_get_thread_id());
    atomic_fetch_add(&shut->finished, 1);
}

/* --- A shutdown signal runs the handlers on the watcher, and ends the
 * process by that signal --- */

static int32_t shutdown_signo;      /* the signal the child sends itself */
static uint32_t shutdown_flags;     /* the flags it sets the signals up with */

static void child_sends_itself_a_shutdown_signal(void) {
    atomic_store(&shut->main_tid, lc_kernel_get_thread_id());
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_result r = lc_lifecycle_enable_shutdown_signals_ex(shutdown_flags);
    atomic_store(&shut->error, r.error);
    if (r.error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), shutdown_signo);
    shutdown_wait_to_be_ended();
}

/* Run that child for signo and flags: its wait status. */
static int32_t shutdown_by(int32_t signo, uint32_t flags) {
    atomic_store(&shut->started, 0);
    atomic_store(&shut->finished, 0);
    atomic_store(&shut->handler_tid, 0);
    shutdown_signo = signo;
    shutdown_flags = flags;
    return shutdown_run(child_sends_itself_a_shutdown_signal);
}

static void test_shutdown_signal_runs_handlers_on_the_watcher(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_by(LC_SIGTERM, 0);
    if (ended_by(status) != LC_SIGTERM) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(atomic_load(&shut->error), 0);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGTERM);       /* WIFSIGNALED, with 15 */
    TEST_ASSERT_EQ(atomic_load(&shut->started), 1);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
    /* On the watcher, not in a handler on the main thread. */
    TEST_ASSERT(atomic_load(&shut->handler_tid) != 0);
    TEST_ASSERT(atomic_load(&shut->handler_tid) != atomic_load(&shut->main_tid));
}

static void test_sigint_ends_the_process_by_sigint(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_by(LC_SIGINT, 0);
    if (ended_by(status) != LC_SIGINT) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGINT);        /* so a shell stops its script */
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
}

/* SIGHUP is a shutdown signal only with LC_SHUTDOWN_HANGUP: without it, it
 * keeps its default action, which ends the process with no handler run. */
static void test_sighup_is_a_shutdown_signal_on_opt_in(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_by(LC_SIGHUP, 0);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGHUP);
    TEST_ASSERT_EQ(atomic_load(&shut->started), 0);

    status = shutdown_by(LC_SIGHUP, LC_SHUTDOWN_HANGUP);
    if (ended_by(status) != LC_SIGHUP) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGHUP);
    TEST_ASSERT_EQ(atomic_load(&shut->started), 1);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
}

/* --- The setup refuses beside an lc_thread, and a second time --- */

static _Atomic(int32_t) busy_release;
static _Atomic(int32_t) busy_inner_error;

static int32_t busy_waiter(void *arg) {
    (void)arg;
    int64_t start = lc_time_start_timer();
    while (!atomic_load(&busy_release) && lc_time_elapsed_milliseconds(start) < SHUTDOWN_WAIT_MS)
        lc_time_sleep_milliseconds(1);
    return 0;
}

static int32_t busy_enabler(void *arg) {
    (void)arg;
    atomic_store(&busy_inner_error, lc_lifecycle_enable_shutdown_signals().error);
    return 0;
}

static void test_setup_is_busy_beside_an_lc_thread(void) {
    uint64_t before = current_mask();
    TEST_REQUIRE((before & SHUTDOWN_BITS) == 0);

    /* An lc_thread runs: refused, and nothing changed. */
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, busy_waiter, NULL));
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals().error, LC_ERR_BUSY);
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals_ex(LC_SHUTDOWN_HANGUP).error, LC_ERR_BUSY);
    TEST_ASSERT_EQ(lc_lifecycle_shutdown_fd(0).error, LC_ERR_BUSY);
    TEST_ASSERT_EQ(current_mask(), before);
    atomic_store(&busy_release, 1);
    lc_thread_join(&thread);

    /* The only lc_thread calls it: the main thread runs beside it. */
    TEST_REQUIRE_OK(lc_thread_create(&thread, busy_enabler, NULL));
    lc_thread_join(&thread);
    TEST_ASSERT_EQ(atomic_load(&busy_inner_error), LC_ERR_BUSY);

    /* None runs: set up, and every later call is refused. */
    TEST_ASSERT_OK(lc_lifecycle_enable_shutdown_signals());
    TEST_ASSERT_EQ(current_mask(), before | SHUTDOWN_BITS);
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals().error, LC_ERR_ALREADY);
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals_ex(LC_SHUTDOWN_HANGUP).error, LC_ERR_ALREADY);
    TEST_ASSERT_EQ(lc_lifecycle_shutdown_fd(0).error, LC_ERR_ALREADY);
    TEST_ASSERT_EQ(current_mask(), before | SHUTDOWN_BITS);

    /* The watcher is an lc_thread, and others can be made beside it. */
    atomic_store(&busy_release, 1);
    TEST_REQUIRE_OK(lc_thread_create(&thread, busy_waiter, NULL));
    lc_thread_join(&thread);
}

static void test_setup_refuses_other_flags(void) {
    uint64_t before = current_mask();
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals_ex(2).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals_ex(UINT32_MAX).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals_ex(LC_SIGNAL_FD_NONBLOCK).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_lifecycle_shutdown_fd(2).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(lc_lifecycle_shutdown_fd((uint32_t)LC_SIGNAL_FD_INHERIT << 1).error, LC_ERR_INVAL);
    TEST_ASSERT_EQ(current_mask(), before);

    /* Those set nothing up: one with SIGHUP does, now. */
    TEST_ASSERT_OK(lc_lifecycle_enable_shutdown_signals_ex(LC_SHUTDOWN_HANGUP));
    TEST_ASSERT_EQ(current_mask(), before | SHUTDOWN_BITS | sig_bit(LC_SIGHUP));
}

/* --- lc_lifecycle_shutdown_fd: the program reads the signals --- */

static void child_reads_its_shutdown_fd(void) {
    atomic_store(&shut->main_tid, lc_kernel_get_thread_id());
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_result fd = lc_lifecycle_shutdown_fd(LC_SHUTDOWN_HANGUP | LC_SIGNAL_FD_NONBLOCK);
    atomic_store(&shut->error, fd.error);
    if (fd.error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    atomic_store(&shut->masks[0], current_mask());

    lc_signal_info info[2];
    atomic_store(&shut->errors[0], (int32_t)lc_signal_fd_read((int32_t)fd.value, info, 2).value);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGHUP);
    lc_result got = lc_signal_fd_read((int32_t)fd.value, info, 2);
    atomic_store(&shut->errors[1], (int32_t)got.value);
    if (got.error || got.value != 1) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    atomic_store(&shut->signal, (int32_t)info[0].signal);
    lc_exit_by_signal((int)info[0].signal);
}

static void test_shutdown_fd_gives_the_signals_to_the_program(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_run(child_reads_its_shutdown_fd);
    if (ended_by(status) != LC_SIGHUP) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(atomic_load(&shut->error), 0);
    uint64_t want = SHUTDOWN_BITS | sig_bit(LC_SIGHUP);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[0]) & want, want);
    TEST_ASSERT_EQ(atomic_load(&shut->errors[0]), 0);    /* none pending, at once */
    TEST_ASSERT_EQ(atomic_load(&shut->errors[1]), 1);    /* then the one sent */
    TEST_ASSERT_EQ(atomic_load(&shut->signal), LC_SIGHUP);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGHUP);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
    /* No watcher: the handler ran on the thread that read the fd. */
    TEST_ASSERT_EQ(atomic_load(&shut->handler_tid), atomic_load(&shut->main_tid));
}

/* --- lc_exit_by_signal for each kind of signal --- */

static int32_t exit_signo;
static _Atomic(int32_t) term_handled;   /* the child's, read only by it */

static void on_term(int signo) {
    (void)signo;
    atomic_store(&term_handled, 1);
}

static void child_exits_by_signal(void) {
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_exit_by_signal(exit_signo);
}

/* The program handles SIGTERM and blocks it: lc_exit_by_signal still ends
 * the process by it, and the program's handler does not run. */
static void child_exits_by_a_handled_blocked_signal(void) {
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_signal_handle(LC_SIGTERM, on_term).error || lc_signal_block(LC_SIGTERM).error)
        lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);   /* pending, blocked */
    if (atomic_load(&term_handled)) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_exit_by_signal(LC_SIGTERM);
}

static void test_exit_by_signal_ends_the_process_by_it(void) {
    TEST_REQUIRE(shutdown_map());
    /* signo, and the wait status: a signal, or an exit status shifted. */
    static const struct { int32_t signo; int32_t status; } cases[] = {
        { LC_SIGUSR1,    LC_SIGUSR1 },
        { LC_SIGTERM,    LC_SIGTERM },
        { SIGKILL,       SIGKILL },     /* its action cannot be reset; tgkill ends it */
        { 40,            40 },          /* a real-time signal: its default ends it */
        { SIGCHLD,       (128 + SIGCHLD) << 8 },   /* ignored by default: exit_group */
        { 18,            (128 + 18) << 8 },        /* SIGCONT */
        { 20,            (128 + 20) << 8 },        /* SIGTSTP, which would stop it */
        { 19,            (128 + 19) << 8 },        /* SIGSTOP */
        { 0,             128 << 8 },               /* no signal */
        { 65,            ((128 + 65) & 0xff) << 8 },
        { -1,            127 << 8 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        atomic_store(&shut->finished, 0);
        exit_signo = cases[i].signo;
        int32_t status = shutdown_run(child_exits_by_signal);
        if (status != cases[i].status || atomic_load(&shut->finished) != 1) {
            _test_print_text("  lc_exit_by_signal(");
            lc_print_signed(TEST_FD, cases[i].signo);
            _test_print_text(")");
            shutdown_print_status("", status);
        }
        TEST_ASSERT_EQ(status, cases[i].status);
        TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
    }

    atomic_store(&shut->finished, 0);
    int32_t status = shutdown_run(child_exits_by_a_handled_blocked_signal);
    TEST_ASSERT_EQ(status, LC_SIGTERM);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
}

/* --- What comes while the exit runs --- */

/* A handler that sends the process signo, then waits to be ended. */
static int32_t second_signo;

static void handler_sends_a_second_signal(void) {
    atomic_fetch_add(&shut->started, 1);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), second_signo);
    lc_time_sleep_milliseconds(SHUTDOWN_WAIT_MS);
    atomic_fetch_add(&shut->finished, 1);
}

/* SIGTERM begins the exit on the watcher; its handler's SIGINT, a second
 * request, ends the process at once by its default action. */
static void child_gets_a_second_signal_during_the_exit(void) {
    second_signo = LC_SIGINT;
    if (lc_atexit(handler_sends_a_second_signal).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);
    shutdown_wait_to_be_ended();
}

static void test_second_shutdown_signal_during_the_exit_ends_it_at_once(void) {
    TEST_REQUIRE(shutdown_map());
    int64_t start = lc_time_start_timer();
    int32_t status = shutdown_run(child_gets_a_second_signal_during_the_exit);
    int64_t ms = lc_time_elapsed_milliseconds(start);
    if (ended_by(status) != LC_SIGINT) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGINT);
    TEST_ASSERT_EQ(atomic_load(&shut->started), 1);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 0);    /* cut short */
    TEST_ASSERT(ms < SHUTDOWN_WAIT_MS);
}

/* The main thread's lc_exit owns the exit; a SIGTERM that its handler
 * sends, while it runs, ends the process at once by SIGTERM. */
static void child_gets_a_signal_during_main_s_exit(void) {
    second_signo = LC_SIGTERM;
    if (lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_atexit(handler_sends_a_second_signal).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_exit(3);
}

static void test_shutdown_signal_during_another_threads_exit_ends_it_at_once(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_run(child_gets_a_signal_during_main_s_exit);
    if (ended_by(status) != LC_SIGTERM) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGTERM);
    TEST_ASSERT_EQ(atomic_load(&shut->started), 1);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 0);
}

/* Signals of the set pending as the exit begins come with the first: the
 * program reads none of its fd, so SIGTERM and SIGINT are both pending
 * when it calls lc_exit_by_signal(SIGTERM). The handlers finish, and the
 * process ends by SIGTERM, not SIGINT. */
static void slow_handler(void) {
    atomic_fetch_add(&shut->started, 1);
    lc_time_sleep_milliseconds(20);
    atomic_fetch_add(&shut->finished, 1);
}

static void child_exits_with_two_signals_pending(void) {
    if (lc_atexit(slow_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_lifecycle_shutdown_fd(0).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    int32_t pid = lc_kernel_get_process_id();
    (void)lc_kernel_send_signal(pid, LC_SIGTERM);
    (void)lc_kernel_send_signal(pid, LC_SIGINT);
    lc_exit_by_signal(LC_SIGTERM);
}

static void test_signals_pending_as_the_exit_begins_come_with_it(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_run(child_exits_with_two_signals_pending);
    if (ended_by(status) != LC_SIGTERM) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGTERM);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
}

/* --- The init of a pid namespace --- */

/* The kernel spares the init of a pid namespace a signal it sends itself
 * under SIG_DFL: lc_exit_by_signal then exits with 128 + the signal. */
static void child_is_an_init(void) {
    atomic_store(&shut->main_tid, lc_kernel_get_process_id());
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);
    shutdown_wait_to_be_ended();
}

static void test_init_of_a_pid_namespace_exits_with_128_and_the_signal(void) {
    TEST_REQUIRE(shutdown_map());
    lc_sysret r = lc_kernel_unshare(CLONE_NEWUSER | CLONE_NEWPID);
    if (r < 0) {
        /* No user namespace here: one is refused in a threaded process, as
         * under qemu-user, which runs threads of its own, or by policy. */
        _test_print_text("  unshare(CLONE_NEWUSER | CLONE_NEWPID) = ");
        lc_print_signed(TEST_FD, r);
        lc_print_newline(TEST_FD);
        TEST_SKIP("no pid namespace of our own");
    }
    int32_t status = shutdown_run(child_is_an_init);
    if (status != (128 + LC_SIGTERM) << 8) shutdown_print_status("the init", status);
    TEST_ASSERT_EQ(atomic_load(&shut->main_tid), 1);
    TEST_ASSERT_EQ(status, (128 + LC_SIGTERM) << 8);
    TEST_ASSERT_EQ(atomic_load(&shut->finished), 1);
}

/* --- What a child of fork, and an exec'd image, start with --- */

static uint8_t shutdown_clone_stack[64 * 1024];

static int clone_reads_its_mask(void *arg) {
    (void)arg;
    atomic_store(&shut->masks[2], current_mask());
    return 0;
}

/* The child's own block of SIGUSR1, and of extra, comes before the setup:
 * a fork's child and a clone's keep those blocked, and get back the
 * others that the setup blocked. The fork's child may set the signals up
 * again. With setup false, nothing is set up, and both keep the mask. */
static uint64_t mask_extra;
static bool mask_setup;

static void child_forks_after_the_setup(void) {
    uint64_t own = sig_bit(LC_SIGUSR1) | mask_extra;
    if (lc_kernel_set_signal_mask(LC_SIG_BLOCK, &own, NULL) < 0) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (mask_setup && lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    atomic_store(&shut->masks[0], current_mask());

    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        atomic_store(&shut->masks[1], current_mask());
        atomic_store(&shut->errors[0], lc_lifecycle_enable_shutdown_signals().error);
        atomic_store(&shut->masks[3], current_mask());
        lc_kernel_exit(0);
    }
    atomic_store(&shut->statuses[0], shutdown_reap(pid));
    pid = lc_kernel_clone(SIGCHLD, shutdown_clone_stack + sizeof shutdown_clone_stack,
                          clone_reads_its_mask, NULL);
    atomic_store(&shut->statuses[1], shutdown_reap(pid));
    lc_kernel_exit(0);
}

static void test_fork_and_clone_children_start_with_the_signals_unblocked(void) {
    TEST_REQUIRE(shutdown_map());
    uint64_t usr1 = sig_bit(LC_SIGUSR1);

    mask_setup = true;
    mask_extra = 0;
    TEST_ASSERT_EQ(shutdown_run(child_forks_after_the_setup), 0);
    TEST_ASSERT_EQ(atomic_load(&shut->statuses[0]), 0);
    TEST_ASSERT_EQ(atomic_load(&shut->statuses[1]), 0);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[0]) & (SHUTDOWN_BITS | usr1), SHUTDOWN_BITS | usr1);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[1]) & (SHUTDOWN_BITS | usr1), usr1);   /* fork */
    TEST_ASSERT_EQ(atomic_load(&shut->masks[2]) & (SHUTDOWN_BITS | usr1), usr1);   /* clone */
    TEST_ASSERT_EQ(atomic_load(&shut->errors[0]), 0);                              /* set up again */
    TEST_ASSERT_EQ(atomic_load(&shut->masks[3]) & (SHUTDOWN_BITS | usr1), SHUTDOWN_BITS | usr1);

    /* SIGTERM blocked by the program before the setup stays blocked. */
    mask_extra = sig_bit(LC_SIGTERM);
    TEST_ASSERT_EQ(shutdown_run(child_forks_after_the_setup), 0);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[1]) & (SHUTDOWN_BITS | usr1), sig_bit(LC_SIGTERM) | usr1);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[2]) & (SHUTDOWN_BITS | usr1), sig_bit(LC_SIGTERM) | usr1);
}

/* Without the setup, as in lightbox, which never calls it, a fork's and a
 * clone's child keep the caller's mask, the shutdown signals blocked by
 * the program among it. */
static void test_without_the_setup_children_keep_the_mask(void) {
    TEST_REQUIRE(shutdown_map());
    uint64_t want = SHUTDOWN_BITS | sig_bit(LC_SIGUSR1);
    mask_setup = false;
    mask_extra = SHUTDOWN_BITS;
    TEST_ASSERT_EQ(shutdown_run(child_forks_after_the_setup), 0);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[0]) & want, want);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[1]), atomic_load(&shut->masks[0]));   /* fork */
    TEST_ASSERT_EQ(atomic_load(&shut->masks[2]), atomic_load(&shut->masks[0]));   /* clone */
}

/*
 * An image that lc_kernel_execute starts gets the mask from before the
 * setup: the suite re-executes itself (/proc/self/exe) with
 * REPORT_MASK_MODE as argv[1] and a pipe's write end as argv[2], and in
 * that mode main writes its mask to the pipe. A failed exec leaves the
 * mask as it was. Under qemu-user without a binfmt handler the exec fails
 * with ENOEXEC, and the test skips, as test_main_return_ends_process does.
 */
#define REPORT_MASK_MODE "--report-mask"

static int report_mask(const char *fd_text) {
    int32_t fd = 0;
    for (const char *c = fd_text; *c != '\0'; c++) {
        if (*c < '0' || *c > '9' || fd > 100000) return 2;
        fd = fd * 10 + (*c - '0');
    }
    uint64_t mask = current_mask();
    return lc_kernel_write_bytes(fd, &mask, sizeof mask) == (lc_sysret)sizeof mask ? 0 : 3;
}

static int32_t exec_pipe[2];
static char exec_fd_text[12];

static void child_execs_after_the_setup(void) {
    uint64_t own = sig_bit(LC_SIGUSR1) | mask_extra;
    if (lc_kernel_set_signal_mask(LC_SIG_BLOCK, &own, NULL) < 0) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (mask_setup && lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    atomic_store(&shut->masks[0], current_mask());

    char *none[] = { NULL };
    char *nothing[] = { "/nonexistent-lightc", NULL };
    atomic_store(&shut->errors[0], (int32_t)lc_kernel_execute("/nonexistent-lightc", nothing, none));
    atomic_store(&shut->masks[1], current_mask());

    char *argv[] = { "/proc/self/exe", REPORT_MASK_MODE, exec_fd_text, NULL };
    lc_sysret r = lc_kernel_execute("/proc/self/exe", argv, none);
    atomic_store(&shut->errors[1], (int32_t)r);
    lc_kernel_exit(r == -LC_ERR_NOEXEC ? SHUTDOWN_SKIPPED : SHUTDOWN_SETUP_FAILED);
}

/* Run that child: false when its exec could not run the suite, so the
 * test skips; else *mask holds the image's mask. */
static bool exec_reports_mask(uint64_t *mask, int32_t *status) {
    if (lc_kernel_create_pipe(exec_pipe, 0) != 0) return false;
    int32_t length = 0;
    for (int32_t fd = exec_pipe[1]; length == 0 || fd > 0; fd /= 10) exec_fd_text[length++] = (char)('0' + fd % 10);
    for (int32_t i = 0; i < length / 2; i++) {
        char c = exec_fd_text[i];
        exec_fd_text[i] = exec_fd_text[length - 1 - i];
        exec_fd_text[length - 1 - i] = c;
    }
    exec_fd_text[length] = '\0';
    *status = shutdown_run(child_execs_after_the_setup);
    (void)lc_kernel_close_file(exec_pipe[1]);
    *mask = 0;
    lc_sysret got = lc_kernel_read_bytes(exec_pipe[0], mask, sizeof *mask);
    (void)lc_kernel_close_file(exec_pipe[0]);
    return *status != SHUTDOWN_SKIPPED << 8 && got == (lc_sysret)sizeof *mask;
}

static void test_exec_image_starts_with_the_signals_unblocked(void) {
    TEST_REQUIRE(shutdown_map());
    uint64_t usr1 = sig_bit(LC_SIGUSR1);
    mask_setup = true;
    mask_extra = 0;
    uint64_t image = 0;
    int32_t status = 0;
    bool ran = exec_reports_mask(&image, &status);
    /* The failed exec, whether or not the suite can run its image. */
    TEST_ASSERT_EQ(atomic_load(&shut->errors[0]), -LC_ERR_NOENT);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[1]), atomic_load(&shut->masks[0]));
    TEST_ASSERT_EQ(atomic_load(&shut->masks[0]) & (SHUTDOWN_BITS | usr1), SHUTDOWN_BITS | usr1);
    if (status == SHUTDOWN_SKIPPED << 8)
        TEST_SKIP("cannot re-execute the suite binary, execve(/proc/self/exe) = -8 "
                  "(ENOEXEC: no binfmt handler for this arch?)");
    TEST_ASSERT_EQ(status, 0);
    TEST_REQUIRE(ran);
    TEST_ASSERT_EQ(image & (SHUTDOWN_BITS | usr1), usr1);
}

static void test_without_the_setup_exec_keeps_the_mask(void) {
    TEST_REQUIRE(shutdown_map());
    uint64_t want = SHUTDOWN_BITS | sig_bit(LC_SIGUSR1);
    mask_setup = false;
    mask_extra = SHUTDOWN_BITS;
    uint64_t image = 0;
    int32_t status = 0;
    bool ran = exec_reports_mask(&image, &status);
    TEST_ASSERT_EQ(atomic_load(&shut->errors[0]), -LC_ERR_NOENT);
    TEST_ASSERT_EQ(atomic_load(&shut->masks[1]), atomic_load(&shut->masks[0]));
    if (status == SHUTDOWN_SKIPPED << 8)
        TEST_SKIP("cannot re-execute the suite binary, execve(/proc/self/exe) = -8 "
                  "(ENOEXEC: no binfmt handler for this arch?)");
    TEST_ASSERT_EQ(status, 0);
    TEST_REQUIRE(ran);
    TEST_ASSERT_EQ(image & want, want);
}

/* --- A fork made during an exit hands the exit to the child --- */

/* The child (C) registers A, then B, and calls lc_exit(3). B runs first,
 * and forks: in the grandchild (G) it registers H, which must be taken,
 * and calls lc_exit(5), which runs H, then A, those that C had not popped,
 * and exits 5. C reaps G, and its chain goes on with A, and exits 3. */
enum { RAN_A = 1, RAN_B, RAN_H };

static int32_t handover_child_pid;

static void handover_a(void) {
    shutdown_note(RAN_A);
    atomic_fetch_add(&shut->runs[lc_kernel_get_process_id() == handover_child_pid ? 0 : 1], 1);
}

static void handover_h(void) {
    shutdown_note(RAN_H);
}

static void handover_b(void) {
    shutdown_note(RAN_B);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        atomic_store(&shut->errors[0], lc_atexit(handover_h).error);
        lc_exit(5);
    }
    atomic_store(&shut->statuses[0], shutdown_reap(pid));
}

static void child_forks_in_a_handler(void) {
    handover_child_pid = lc_kernel_get_process_id();
    if (lc_atexit(handover_a).error || lc_atexit(handover_b).error)
        lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    lc_exit(3);
}

static void test_fork_in_a_handler_hands_the_exit_to_the_child(void) {
    TEST_REQUIRE(shutdown_map());
    atomic_store(&shut->errors[0], -1);
    TEST_ASSERT_EQ(shutdown_run(child_forks_in_a_handler), 3 << 8);
    TEST_ASSERT_EQ(atomic_load(&shut->statuses[0]), 5 << 8);     /* G's own lc_exit */
    TEST_ASSERT_EQ(atomic_load(&shut->errors[0]), 0);             /* G may register */
    TEST_ASSERT_EQ(atomic_load(&shut->runs[0]), 1);               /* A, once in C */
    TEST_ASSERT_EQ(atomic_load(&shut->runs[1]), 1);               /* and once in G */
    /* B in C; H, then A, in G, which C reaps before it goes on; A in C. */
    TEST_ASSERT_EQ(atomic_load(&shut->trail_length), 4);
    TEST_ASSERT_EQ(atomic_load(&shut->trail[0]), RAN_B);
    TEST_ASSERT_EQ(atomic_load(&shut->trail[1]), RAN_H);
    TEST_ASSERT_EQ(atomic_load(&shut->trail[2]), RAN_A);
    TEST_ASSERT_EQ(atomic_load(&shut->trail[3]), RAN_A);
}

/* --- The fault build: a setup that fails leaves the mask as it was --- */

#ifdef LC_FAULTINJECT
#include <lightc/fault.h>

static void test_failed_setup_leaves_the_mask_as_it_was(void) {
    uint64_t before = current_mask();
    lc_fault_rule clone_fails = { .nr = SYS_clone, .nth = 1, .count = 1, .error = LC_ERR_AGAIN };
    TEST_REQUIRE_OK(lc_fault_arm(&clone_fails));
    TEST_ASSERT_EQ(lc_lifecycle_enable_shutdown_signals().error, LC_ERR_AGAIN);
    TEST_ASSERT_EQ(current_mask(), before);

    lc_fault_rule fd_fails = { .nr = SYS_signalfd4, .nth = 1, .count = 1, .error = LC_ERR_MFILE };
    TEST_REQUIRE_OK(lc_fault_arm(&fd_fails));
    TEST_ASSERT_EQ(lc_lifecycle_shutdown_fd(0).error, LC_ERR_MFILE);
    TEST_ASSERT_EQ(current_mask(), before);

    /* Neither set anything up. */
    TEST_ASSERT_OK(lc_lifecycle_enable_shutdown_signals());
    TEST_ASSERT_EQ(current_mask(), before | SHUTDOWN_BITS);
}

/* A watcher whose wait is refused for good hands the signals to their
 * default action: SIGTERM ends the process, with no handler run, rather
 * than staying pending for ever. */
static void child_whose_watcher_cannot_wait(void) {
    lc_fault_rule wait_fails = { .nr = SYS_rt_sigtimedwait, .nth = 1, .count = 0, .error = LC_ERR_PERM };
    if (lc_fault_arm(&wait_fails).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_atexit(shutdown_handler).error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    if (lc_lifecycle_enable_shutdown_signals().error) lc_kernel_exit(SHUTDOWN_SETUP_FAILED);
    (void)lc_kernel_send_signal(lc_kernel_get_process_id(), LC_SIGTERM);
    shutdown_wait_to_be_ended();
}

static void test_watcher_that_cannot_wait_lets_the_signals_end_the_process(void) {
    TEST_REQUIRE(shutdown_map());
    int32_t status = shutdown_run(child_whose_watcher_cannot_wait);
    if (ended_by(status) != LC_SIGTERM) shutdown_print_status("the child", status);
    TEST_ASSERT_EQ(ended_by(status), LC_SIGTERM);
    TEST_ASSERT_EQ(atomic_load(&shut->started), 0);
}
#endif

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;

    if (argc > 2 && lc_string_equal(argv[1], lc_string_length(argv[1]),
                                    MAIN_RETURN_MODE, sizeof(MAIN_RETURN_MODE) - 1))
        return main_return_child(argv[2]);
    if (argc > 2 && lc_string_equal(argv[1], lc_string_length(argv[1]),
                                    REPORT_MASK_MODE, sizeof(REPORT_MASK_MODE) - 1))
        return report_mask(argv[2]);

    test_init(argc, argv);

    /* Each test runs in a process of its own, so the table that
     * test_atexit_overflow fills is empty again in the next test. */
    TEST_RUN(test_exit_reentrancy_guard);

    TEST_RUN(test_atexit_register);
    TEST_RUN(test_atexit_overflow);
    TEST_RUN(test_main_return_ends_process);

    TEST_RUN(test_exit_on_another_thread_lets_handlers_finish);
    TEST_RUN(test_atexit_in_a_handler_runs_next);
    TEST_RUN(test_exit_in_a_handler_goes_on_with_the_chain);
    TEST_RUN(test_atexit_on_another_thread_during_exit_is_busy);
    TEST_RUN(test_exit_while_another_thread_registers);
    TEST_RUN(test_atexit_refuses_null);

    TEST_RUN(test_atfork_hooks_run_in_order);
    TEST_RUN(test_atfork_hooks_run_around_clone);
    TEST_RUN(test_atfork_failed_clone_runs_prepare_and_parent);
    TEST_RUN(test_atfork_sixteen_slots);
    TEST_RUN(test_atfork_null_hooks);
    TEST_RUN(test_atfork_child_hook_runs_once_per_child);
    TEST_RUN(test_atfork_child_keeps_registrations);
    TEST_RUN(test_atfork_hook_registered_in_a_fork_runs_from_the_next);
    TEST_RUN(test_atfork_registers_beside_threads_and_forks);

    TEST_RUN(test_shutdown_signal_runs_handlers_on_the_watcher);
    TEST_RUN(test_sigint_ends_the_process_by_sigint);
    TEST_RUN(test_sighup_is_a_shutdown_signal_on_opt_in);
    TEST_RUN(test_setup_is_busy_beside_an_lc_thread);
    TEST_RUN(test_setup_refuses_other_flags);
    TEST_RUN(test_shutdown_fd_gives_the_signals_to_the_program);
    TEST_RUN(test_exit_by_signal_ends_the_process_by_it);
    TEST_RUN(test_second_shutdown_signal_during_the_exit_ends_it_at_once);
    TEST_RUN(test_shutdown_signal_during_another_threads_exit_ends_it_at_once);
    TEST_RUN(test_signals_pending_as_the_exit_begins_come_with_it);
    TEST_RUN(test_init_of_a_pid_namespace_exits_with_128_and_the_signal);
    TEST_RUN(test_fork_and_clone_children_start_with_the_signals_unblocked);
    TEST_RUN(test_without_the_setup_children_keep_the_mask);
    TEST_RUN(test_exec_image_starts_with_the_signals_unblocked);
    TEST_RUN(test_without_the_setup_exec_keeps_the_mask);
    TEST_RUN(test_fork_in_a_handler_hands_the_exit_to_the_child);
#ifdef LC_FAULTINJECT
    TEST_RUN(test_failed_setup_leaves_the_mask_as_it_was);
    TEST_RUN(test_watcher_that_cannot_wait_lets_the_signals_end_the_process);
#endif

    return test_main();
}
