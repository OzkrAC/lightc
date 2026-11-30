/*
 * stress_spawn — 10,000 spawns from eight threads that allocate and log.
 *
 * Each of THREADS threads makes SPAWNS_EACH children with lc_process_spawn,
 * and between them allocates and frees blocks of the small classes and of
 * the large path, hands one now and then to the next thread to free, and
 * logs a line to /dev/null, so that the heap's locks and the log's path
 * are in use by other threads at every moment a spawn's child runs in the
 * caller's memory. The threads start, and each has allocated and logged,
 * before the first spawn: no spawn comes while a thread starts, which
 * qemu 8.2's fork, which it makes of the clone, would hang on.
 *
 * Most children are /bin/cat, with a pipe of the thread's as stdin, one
 * as stdout and /dev/null as stderr, opened by an action. Every other one
 * has LC_SPAWN_CLOSE_RANGE from 3 up besides; the others get nothing but
 * what the actions make, so every fd that the threads and lightc have
 * open as they spawn, the other spawns' pipes and pidfds among them, must
 * be close-on-exec. The thread sends cat a byte and reads it back, so cat
 * runs its own code, then reads /proc/<pid>/fd, which must list 0, 1 and
 * 2 and nothing else, closes cat's stdin and reaps it through its pidfd,
 * or every fourth by pid, with LC_SPAWN_PIDFD left out. Every tenth spawn
 * is of a program that is not there, which must fail with LC_ERR_NOENT
 * and leave no child.
 *
 * A child that has not echoed its byte, or not exited, HANG_LIMIT_MS after
 * it was due is hung: the thread kills it and counts it. The test fails
 * unless no child hung, every spawn did as it should, no child had an fd
 * it was not given, and the process has the fds it had before. It prints
 * how long the spawns took, and the slowest.
 *
 * In the faultinject build LC_CHAOS seeds the chaos points, which yield
 * or spin with each heap lock held, as CI runs it. On 4 CPUs the test
 * takes a few seconds natively and with the chaos points, which ninja
 * test's 10 s a test could not hold on a loaded runner, nor under
 * qemu-user, so ninja stress runs it, as it runs stress_fork.
 *
 * qemu-user makes a clone of CLONE_VM | CLONE_VFORK a fork of the
 * emulator, and its fork of a guest whose other threads are in system
 * calls of their own hangs now and then in the emulator's locks: the
 * child waits on a futex before any code of the guest's runs in it, or
 * under qemu 11.1 the parent's threads do, though no code of lightc's
 * that they run waits on one. With the threads spawning at once, one run
 * of 10,000 spawns in five hung so under qemu 8.2, CI's, and one of 1000
 * in twenty; under the local 11.1 every run of 10,000 hung. So where the
 * child does not run in the caller's memory, as under qemu-user, the
 * threads take turns, each round, its allocations, its line and its
 * spawn, holding `turn` while the others wait for it in a futex, and
 * each makes QEMU_SPAWNS_EACH spawns, 1000 in all; the test says so. So
 * twenty runs of 1000 passed under 8.2, and six under 11.1, in about 5 s
 * each. Natively, where lc_process_spawn's clone is what it says, the
 * threads spawn at once, 10,000 in all.
 */

#include "test.h"
#include <lightc/event.h>
#include <lightc/format.h>
#include <lightc/heap.h>
#include <lightc/log.h>
#include <lightc/process.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include <lightc/time.h>
#include <stdatomic.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK, struct linux_dirent64 */

#define THREADS         8
#define SPAWNS_EACH     1250    /* 10,000 in all */
#define QEMU_SPAWNS_EACH 125    /* 1000 in all, under qemu-user */
#define HANG_LIMIT_MS   10000   /* a child still not done then is hung */
#define MAX_HUNG        5       /* each thread stops after that many */
/* The test's limit: within tests/run.sh's 120 s, and far above the time
 * the test takes on 4 CPUs under qemu-user. */
#define TEST_LIMIT_MS   100000

#define HELD            16      /* the blocks each thread holds */

static char *const no_env[] = { NULL };
static char *const cat_argv[] = { "cat", NULL };

static _Atomic(void *) mailbox[THREADS];   /* thread i hands blocks to thread i + 1 */
static _Atomic(int32_t) threads_running;
static _Atomic(int32_t) spawns_made;
static _Atomic(int32_t) hung;
static _Atomic(int32_t) failed;
static _Atomic(int32_t) wrong_fds;
static _Atomic(int32_t) allocation_failures;
static _Atomic(int64_t) slowest_ns;   /* the longest from a spawn's call to its return */
static uint32_t spawns_each = SPAWNS_EACH;
static lc_mutex turn = LC_MUTEX_INIT;   /* held for each round under qemu-user */
static bool take_turns;

static int clone_set_flag(void *arg) {
    *(volatile int32_t *)arg = 1;
    return 0;
}

/* Does a child of CLONE_VM | CLONE_VFORK run in the caller's memory? Not
 * under qemu-user, which makes it a fork. Asked before any thread starts. */
static bool clone_vm_shares_memory(void) {
    static _Alignas(16) uint8_t stack[16384];
    volatile int32_t flag = 0;
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + sizeof stack,
                                    clone_set_flag, (void *)&flag);
    if (pid < 0) return true;
    (void)lc_process_wait_pid((int32_t)pid, 0, NULL);
    return flag == 1;
}

/* The number a directory entry's name is, or -1. */
static int64_t name_number(const char *name) {
    if (*name < '0' || *name > '9') return -1;
    int64_t n = 0;
    for (; *name >= '0' && *name <= '9'; name++) n = n * 10 + (*name - '0');
    return *name == '\0' ? n : -1;
}

/* Does /proc/<pid>/fd list 0, 1 and 2, and no other fd? */
static bool has_only_three_fds(int32_t pid) {
    char path[64];
    lc_format f = lc_format_start(path, sizeof path);
    lc_format_add_text(&f, "/proc/");
    lc_format_add_unsigned(&f, (uint64_t)(uint32_t)pid);
    lc_format_add_text(&f, "/fd");
    (void)lc_format_finish(&f);
    lc_sysret dir = lc_kernel_open_file(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return false;
    _Alignas(8) uint8_t entries[1024];
    lc_sysret n;
    int seen = 0, others = 0;
    while ((n = lc_kernel_read_directory((int32_t)dir, entries, sizeof entries)) > 0) {
        for (lc_sysret at = 0; at < n;) {
            const struct linux_dirent64 *e = (const struct linux_dirent64 *)(entries + at);
            at += e->d_reclen;
            int64_t fd = name_number(e->d_name);
            if (fd >= 0 && fd <= 2) seen |= 1 << fd;
            else if (fd > 2) others++;
        }
    }
    (void)lc_kernel_close_file((int32_t)dir);
    return n == 0 && seen == 7 && others == 0;
}

/* Allocate, free, hand a block on and log, as each round between spawns. */
static void churn(int32_t me, void **held, uint64_t *rng, uint32_t round) {
    static const size_t sizes[] = { 24, 100, 700, 3000, 6000, 40000, 100000 };
    for (int i = 0; i < 4; i++) {
        *rng = *rng * 6364136223846793005ull + 1442695040888963407ull;
        uint32_t pick = (uint32_t)(*rng >> 33);
        size_t size = sizes[pick % (sizeof sizes / sizeof sizes[0])];
        uint32_t slot = (pick >> 8) % HELD;
        lc_heap_free(held[slot]);
        lc_result_ptr r = lc_heap_allocate(size);
        held[slot] = lc_ptr_is_ok(r) ? r.value : NULL;
        if (held[slot] == NULL) atomic_fetch_add(&allocation_failures, 1);
        else ((volatile uint8_t *)held[slot])[size - 1] = (uint8_t)me;
    }
    if ((round & 3) == 0 && held[0] != NULL) {
        lc_heap_free(atomic_exchange(&mailbox[me], held[0]));
        held[0] = NULL;
        lc_heap_free(atomic_exchange(&mailbox[(me + THREADS - 1) % THREADS], NULL));
    }
    lc_log_entry entry;
    lc_log_begin(&entry, LC_LOG_INFO);
    lc_format_add_text(&entry.fmt, "stress_spawn thread ");
    lc_format_add_signed(&entry.fmt, me);
    lc_format_add_text(&entry.fmt, " round ");
    lc_format_add_unsigned(&entry.fmt, round);
    lc_log_commit(&entry);
}

/* Kill a hung child and reap it. */
static void kill_hung(int32_t pid) {
    (void)lc_kernel_send_signal(pid, SIGKILL);
    (void)lc_process_wait_pid(pid, 0, NULL);
    atomic_fetch_add(&hung, 1);
}

static int64_t deadline_from_now(void) {
    return lc_time_now_ns(LC_CLOCK_MONOTONIC) + (int64_t)HANG_LIMIT_MS * 1000000;
}

/* One spawn of cat, its check and its reaping. */
static void spawn_cat(int32_t null_fd, uint32_t round) {
    int32_t in[2], out[2];
    if (lc_kernel_create_pipe(in, O_CLOEXEC) != 0) {
        atomic_fetch_add(&failed, 1);
        return;
    }
    if (lc_kernel_create_pipe(out, O_CLOEXEC) != 0) {
        (void)lc_kernel_close_file(in[0]);
        (void)lc_kernel_close_file(in[1]);
        atomic_fetch_add(&failed, 1);
        return;
    }
    const lc_spawn_action actions[] = {
        { .kind = LC_SPAWN_DUP2, .fd = 0, .from = in[0] },
        { .kind = LC_SPAWN_DUP2, .fd = 1, .from = out[1] },
        { .kind = LC_SPAWN_DUP2, .fd = 2, .from = null_fd },
        { .kind = LC_SPAWN_CLOSE_RANGE, .fd = 3, .last = UINT32_MAX },
    };
    bool by_pidfd = (round & 3) != 3;
    lc_spawn_options options = { .path = "/bin/cat", .argv = cat_argv, .envp = no_env,
                                 .flags = by_pidfd ? LC_SPAWN_PIDFD : 0 };
    lc_spawn_result result;
    int64_t called = lc_time_now_ns(LC_CLOCK_MONOTONIC);
    lc_result r = lc_process_spawn(&options, actions, (round & 1) ? 4 : 3, &result);
    int64_t took = lc_time_now_ns(LC_CLOCK_MONOTONIC) - called;
    int64_t slowest = atomic_load(&slowest_ns);
    while (took > slowest && !atomic_compare_exchange_weak(&slowest_ns, &slowest, took)) {
    }
    (void)lc_kernel_close_file(in[0]);
    (void)lc_kernel_close_file(out[1]);
    if (lc_is_err(r)) {
        atomic_fetch_add(&failed, 1);
        (void)lc_kernel_close_file(in[1]);
        (void)lc_kernel_close_file(out[0]);
        return;
    }
    atomic_fetch_add(&spawns_made, 1);

    char byte = 0;
    bool echoed = lc_kernel_write_all(in[1], "x", 1) == 1 &&
                  lc_is_ok(lc_wait_fd(out[0], LC_POLLIN, deadline_from_now())) &&
                  lc_kernel_read_retry(out[0], &byte, 1) == 1 && byte == 'x';
    if (!echoed) {
        kill_hung(result.pid);
    } else {
        if (!has_only_three_fds(result.pid)) atomic_fetch_add(&wrong_fds, 1);
        (void)lc_kernel_close_file(in[1]);
        in[1] = -1;
        lc_wait_status s = { LC_CHILD_RUNNING, 0, 0, false };
        bool ended = by_pidfd ? lc_is_ok(lc_wait_fd(result.pidfd, LC_POLLIN, deadline_from_now())) &&
                                    lc_is_ok(lc_process_wait(result.pidfd, 0, &s))
                              : lc_is_ok(lc_process_wait_pid(result.pid, 0, &s));
        if (!ended) kill_hung(result.pid);
        else if (s.state != LC_CHILD_EXITED || s.code != 0) atomic_fetch_add(&failed, 1);
    }
    if (in[1] >= 0) (void)lc_kernel_close_file(in[1]);
    (void)lc_kernel_close_file(out[0]);
    if (result.pidfd >= 0) (void)lc_kernel_close_file(result.pidfd);
}

/* A spawn of a program that is not there: LC_ERR_NOENT at the exec. */
static void spawn_missing(void) {
    lc_spawn_options options = { .path = "/nonexistent-lightc/program", .argv = cat_argv, .envp = no_env,
                                 .flags = LC_SPAWN_PIDFD };
    lc_spawn_result result;
    lc_result r = lc_process_spawn(&options, NULL, 0, &result);
    if (r.error != LC_ERR_NOENT || result.failed_step != 0 || result.pidfd != -1)
        atomic_fetch_add(&failed, 1);
}

static int32_t spawner(void *arg) {
    int32_t me = (int32_t)(intptr_t)arg;
    void *held[HELD] = { 0 };
    uint64_t rng = 0x9e3779b97f4a7c15ull * (uint64_t)(me + 1);
    lc_sysret null_fd = lc_kernel_open_file("/dev/null", O_WRONLY | O_CLOEXEC, 0);
    churn(me, held, &rng, 0);
    atomic_fetch_add(&threads_running, 1);
    while (atomic_load(&threads_running) < THREADS) lc_time_sleep_microseconds(100);
    for (uint32_t round = 0; round < spawns_each && atomic_load(&hung) < MAX_HUNG; round++) {
        if (take_turns) lc_mutex_lock(&turn);
        churn(me, held, &rng, round);
        if (round % 10 == 9) spawn_missing();
        else spawn_cat(null_fd < 0 ? 2 : (int32_t)null_fd, round);
        if (take_turns) lc_mutex_unlock(&turn);
    }
    for (int i = 0; i < HELD; i++) lc_heap_free(held[i]);
    if (null_fd >= 0) (void)lc_kernel_close_file((int32_t)null_fd);
    return 0;
}

/* The fds of this process below 1024, by asking for each, as a count and
 * a sum, which an fd more or less changes. */
static void own_fds(int32_t *count, int64_t *sum) {
    *count = 0;
    *sum = 0;
    for (int32_t fd = 0; fd < 1024; fd++) {
        if (lc_kernel_fcntl(fd, F_GETFD, 0) >= 0) {
            (*count)++;
            *sum += fd;
        }
    }
}

static void test_spawns_beside_allocating_threads(void) {
    lc_sysret log_fd = lc_kernel_open_file("/dev/null", O_WRONLY | O_CLOEXEC, 0);
    TEST_REQUIRE(log_fd >= 0);
    lc_log_set_output((int32_t)log_fd);
    lc_log_set_level(LC_LOG_DEBUG);
    /* What the process was started with, such as the fd of flock(1)'s
     * lock, is no child's to have. */
    TEST_REQUIRE_OK(lc_close_range(3, UINT32_MAX, LC_CLOSE_RANGE_CLOEXEC));
    if (!clone_vm_shares_memory()) {
        spawns_each = QEMU_SPAWNS_EACH;
        take_turns = true;
        _test_print_text("  a spawn's clone is a fork here, as qemu-user makes it: 1000 spawns, not 10,000,"
                         " the threads taking turns\n");
    }
    int32_t count_before, count_after;
    int64_t sum_before, sum_after;
    own_fds(&count_before, &sum_before);

    int64_t start = lc_time_start_timer();
    lc_thread threads[THREADS];
    for (int i = 0; i < THREADS; i++)
        TEST_REQUIRE_OK(lc_thread_create(&threads[i], spawner, (void *)(intptr_t)i));
    for (int i = 0; i < THREADS; i++) lc_thread_join(&threads[i]);
    int64_t elapsed = lc_time_elapsed_milliseconds(start);
    for (int i = 0; i < THREADS; i++) lc_heap_free(atomic_exchange(&mailbox[i], NULL));
    own_fds(&count_after, &sum_after);

    int32_t made = atomic_load(&spawns_made);
    int32_t expected = THREADS * (int32_t)(spawns_each - spawns_each / 10);
    _test_print_text("  ");
    lc_print_signed(TEST_FD, made);
    _test_print_text(" children of lc_process_spawn and ");
    lc_print_signed(TEST_FD, THREADS * (int32_t)(spawns_each / 10));
    _test_print_text(" spawns that failed as they should, from ");
    lc_print_signed(TEST_FD, THREADS);
    _test_print_text(" threads in ");
    lc_print_signed(TEST_FD, elapsed);
    _test_print_text(" ms; the slowest spawn took ");
    lc_print_signed(TEST_FD, atomic_load(&slowest_ns) / 1000000);
    _test_print_text(" ms\n  ");
    lc_print_signed(TEST_FD, atomic_load(&hung));
    _test_print_text(" hung, ");
    lc_print_signed(TEST_FD, atomic_load(&failed));
    _test_print_text(" failed, ");
    lc_print_signed(TEST_FD, atomic_load(&wrong_fds));
    _test_print_text(" with an fd they were not given, ");
    lc_print_signed(TEST_FD, count_after - count_before);
    _test_print_text(" fds more in this process\n");

    TEST_ASSERT_EQ(atomic_load(&hung), 0);
    TEST_ASSERT_EQ(atomic_load(&failed), 0);
    TEST_ASSERT_EQ(atomic_load(&wrong_fds), 0);
    TEST_ASSERT_EQ(made, expected);
    TEST_ASSERT_EQ(atomic_load(&allocation_failures), 0);
    TEST_ASSERT_EQ(count_after, count_before);
    TEST_ASSERT_EQ(sum_after, sum_before);
    lc_wait_status s;
    TEST_ASSERT_EQ(lc_process_wait_pid(-1, LC_WAIT_NOHANG, &s).error, LC_ERR_CHILD);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN_TIMEOUT(test_spawns_beside_allocating_threads, TEST_LIMIT_MS);
    return test_main();
}
