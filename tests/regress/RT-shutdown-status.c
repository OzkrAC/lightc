/*
 * RT-shutdown-status — a process that a shutdown signal ends tells its
 * parent so: its wait gives WIFSIGNALED, with that signal.
 *
 * The handler of lc_lifecycle_enable_shutdown_signals ran the exit
 * handlers and ended the process with lc_exit(0), so a parent's wait saw
 * a normal exit, with status 0, for a SIGTERM or a SIGINT. A shell that
 * runs a script stops it when a child dies by SIGINT, as all of them do on
 * a Ctrl-C at the terminal, and goes on when the child exits, taking the
 * Ctrl-C for one the child chose to handle: a script that ran such a
 * program in a loop could not be stopped with Ctrl-C. Now the handlers run
 * on a watcher thread and the process then ends by the signal, as it would
 * without the call: lc_exit_by_signal resets the signal to SIG_DFL,
 * unblocks it and sends it to its own thread.
 *
 * test_sigterm_ends_the_process_by_sigterm and
 * test_sigint_ends_the_process_by_sigint: a child sets the signals up and
 * sleeps, and the test sends it the signal once it is ready. Its wait
 * status must be WIFSIGNALED with that signal, and its exit handler must
 * have run.
 *
 * test_ctrl_c_to_a_process_group: as a terminal does on a Ctrl-C, the test
 * sends SIGINT to a process group of GROUP children that have set the
 * signals up: the test's own, made with setsid, in which it blocks SIGINT
 * once the children are made. Each child must end by SIGINT, its handler
 * run.
 */

#include "test.h"
#include <lightc/lifecycle.h>
#include <lightc/syscall.h>
#include <lightc/time.h>
#include <stdatomic.h>

#define GROUP           3
#define READY_MS        3000    /* the longest a child takes to be ready */
#define REAP_MS         3000    /* the longest a child takes to end after its signal */
#define WAIT_MS         3000    /* the longest a child waits to be ended */
#define CHILD_NOT_ENDED 99

typedef struct {
    _Atomic(int32_t) ready[GROUP];      /* the child has set the signals up */
    _Atomic(int32_t) handled[GROUP];    /* its exit handler ran */
} shared_record;

static shared_record *record;
static int32_t child_index;             /* the child's, in each child */

static bool map_record(void) {
    void *page = lc_kernel_map_memory(NULL, sizeof(shared_record), PROT_READ | PROT_WRITE,
                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    record = page == MAP_FAILED ? NULL : page;
    return record != NULL;
}

static void note_handled(void) {
    atomic_store(&record->handled[child_index], 1);
}

/* A child: set the signals up, say so, and wait to be ended. The result
 * of the setup is not checked: before the fix the call returned nothing,
 * and a setup that fails shows in how the child ends. */
static _Noreturn void wait_for_a_shutdown_signal(int32_t index) {
    child_index = index;
    (void)lc_atexit(note_handled);
    (void)lc_lifecycle_enable_shutdown_signals();
    atomic_store(&record->ready[index], 1);
    lc_time_sleep_milliseconds(WAIT_MS);
    lc_kernel_exit(CHILD_NOT_ENDED);
}

static bool wait_ready(int32_t index) {
    int64_t start = lc_time_start_timer();
    while (!atomic_load(&record->ready[index])) {
        if (lc_time_elapsed_milliseconds(start) >= READY_MS) return false;
        lc_time_sleep_microseconds(50);
    }
    return true;
}

/* Wait for child pid, for at most REAP_MS: its wait status, or -1 when it
 * is still running, killed then. */
static int32_t reap(int32_t pid) {
    int64_t start = lc_time_start_timer();
    for (;;) {
        int32_t status = 0;
        lc_sysret r = lc_kernel_wait_for_child(pid, &status, WNOHANG);
        if (r == pid) return status;
        if (r < 0 || lc_time_elapsed_milliseconds(start) >= REAP_MS) {
            (void)lc_kernel_send_signal(pid, SIGKILL);
            (void)lc_kernel_wait_for_child(pid, &status, 0);
            return -1;
        }
        lc_time_sleep_microseconds(50);
    }
}

/* Whether the child ended by signo, with its handler run. Prints what it
 * did instead. */
static bool ended_by(int32_t index, int32_t status, int32_t signo) {
    bool right = status != -1 && (status & 0x7f) == signo && atomic_load(&record->handled[index]);
    if (right) return true;
    _test_print_text("  child ");
    lc_print_signed(TEST_FD, index);
    if (status == -1) {
        _test_print_text(": still running 3 s after the signal, so killed");
    } else if ((status & 0x7f) != 0) {
        _test_print_text(": killed by signal ");
        lc_print_signed(TEST_FD, status & 0x7f);
    } else {
        _test_print_text(": exited with status ");
        lc_print_signed(TEST_FD, (status >> 8) & 0xff);
    }
    _test_print_text(", where its parent's wait was to see WIFSIGNALED with signal ");
    lc_print_signed(TEST_FD, signo);
    if (!atomic_load(&record->handled[index])) _test_print_text("; its exit handler did not run");
    lc_print_newline(TEST_FD);
    return false;
}

static void end_one_child_by(int32_t signo) {
    TEST_REQUIRE(map_record());
    lc_sysret pid = lc_kernel_fork();
    TEST_REQUIRE(pid >= 0);
    if (pid == 0) wait_for_a_shutdown_signal(0);
    if (!wait_ready(0)) {
        (void)lc_kernel_send_signal((int32_t)pid, SIGKILL);
        (void)reap((int32_t)pid);
        TEST_REQUIRE(false);
    }
    (void)lc_kernel_send_signal((int32_t)pid, signo);
    TEST_ASSERT(ended_by(0, reap((int32_t)pid), signo));
}

static void test_sigterm_ends_the_process_by_sigterm(void) {
    end_one_child_by(LC_SIGTERM);
}

static void test_sigint_ends_the_process_by_sigint(void) {
    end_one_child_by(LC_SIGINT);
}

static void test_ctrl_c_to_a_process_group(void) {
    TEST_REQUIRE(map_record());
    lc_sysret group = lc_kernel_create_session();
    TEST_REQUIRE(group > 0);
    lc_sysret pid[GROUP];
    for (int32_t i = 0; i < GROUP; i++) {
        pid[i] = lc_kernel_fork();
        TEST_REQUIRE(pid[i] >= 0);
        if (pid[i] == 0) wait_for_a_shutdown_signal(i);
    }
    /* The test's process is in the group too: the SIGINT stays pending in
     * it, and goes with it. */
    TEST_REQUIRE_OK(lc_signal_block(LC_SIGINT));
    bool ready = true;
    for (int32_t i = 0; i < GROUP; i++) ready = wait_ready(i) && ready;
    if (ready) (void)lc_kernel_send_signal(-(int32_t)group, LC_SIGINT);
    for (int32_t i = 0; i < GROUP; i++) {
        if (!ready) (void)lc_kernel_send_signal((int32_t)pid[i], SIGKILL);
        int32_t status = reap((int32_t)pid[i]);
        if (ready) TEST_ASSERT(ended_by(i, status, LC_SIGINT));
    }
    TEST_ASSERT(ready);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_sigterm_ends_the_process_by_sigterm);
    TEST_RUN(test_sigint_ends_the_process_by_sigint);
    TEST_RUN(test_ctrl_c_to_a_process_group);
    return test_main();
}
