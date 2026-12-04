/*
 * test_stack_protector.c — the stack protector: its canary, which _start's
 * hook seeds from AT_RANDOM before main (src/tcb.c), the threads and
 * children that read it, and __stack_chk_fail, which ends the process by
 * SIGABRT when a function finds the copy of the canary in its frame
 * changed.
 *
 * The suite is built as every compile of the tree is, with
 * -fstack-protector-strong, so each of its functions with an array checks
 * its canary as it returns. overrun() writes past the end of an array of
 * its frame, over the copy of the canary above it, so that it calls
 * __stack_chk_fail as it returns. The tests that die so make their
 * process not dumpable first, so that the death dumps no core where cores
 * are on, as on CI's runners.
 *
 *   test_canary_is_the_seed_of_at_random: the canary, at %fs:0x28 on
 *   x86_64 and in __stack_chk_guard on aarch64, is the first 8 bytes that
 *   AT_RANDOM names, as a word whose lowest byte is then 0.
 *
 *   test_an_overrun_dies_by_sigabrt, test_an_overrun_writes_one_line_to_fd_2:
 *   an overrun of an array ends the process by SIGABRT, through
 *   __stack_chk_fail, which first writes its one line to fd 2.
 *
 *   test_a_handler_or_a_block_of_sigabrt_does_not_stop_it,
 *   test_the_crash_handler_does_not_run: a handler of SIGABRT, SIGABRT
 *   blocked, and lc_on_crash's handler change nothing: __stack_chk_fail
 *   gives SIGABRT its default action and unblocks it before it sends it,
 *   and runs no handler of the program's.
 *
 *   test_exit_group_ends_it_where_the_signal_cannot: under a seccomp
 *   filter that fails tgkill with EPERM, the process ends with
 *   exit_group(134), the status of a death by SIGABRT. qemu-user runs no
 *   guest's seccomp filter, so it skips there.
 *
 *   test_a_thread_has_the_canary_of_main, test_an_overrun_in_a_thread_ends_the_process:
 *   a thread of lc_thread_create runs on a block of its own whose canary
 *   on x86_64 is main's, copied in before the clone, and an overrun in it
 *   ends the whole process by SIGABRT.
 *
 *   test_a_fork_child_keeps_the_canary, test_a_clone_child_without_settls_keeps_it,
 *   test_a_vfork_child_runs_on_its_callers_canary,
 *   test_a_clone_vm_child_has_the_canary, test_an_overrun_in_a_clone_vm_child_ends_it:
 *   the children of lc_kernel_fork, of lc_kernel_clone with neither
 *   CLONE_VM nor CLONE_SETTLS, and of a vfork run with the caller's
 *   canary, in a copy of its block or on the block itself; a CLONE_VM
 *   child gets a block of its own with the caller's canary, and an
 *   overrun there ends the child by SIGABRT and leaves the caller
 *   running. In each, a function built with the stack protector returns.
 *   qemu-user refuses CLONE_VM without CLONE_THREAD, so the last two skip
 *   there.
 */

#include "test.h"
#include <lightc/memory.h>
#include <lightc/signal.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>
#include "../src/kernel.h"   /* CLONE_VM, CLONE_VFORK */

#if defined(__aarch64__)
/* The canary on aarch64, in tcb.o. */
extern uintptr_t __stack_chk_guard;
#endif

/* The line __stack_chk_fail writes to fd 2 (src/tcb.c). */
#define SMASHED_LINE "lightc: __stack_chk_fail: the stack protector found a smashed stack\n"

/* Bytes overrun() writes into its array of 16: past it, over the copy of
 * the canary, wherever the compiler put that above the array, and the
 * saved frame pointer and return address beyond. */
#define OVERRUN_BYTES 64

#define CHILD_STACK_SIZE (64 * 1024)

/* The calling thread's canary: the word at %fs:0x28, or __stack_chk_guard. */
static uint64_t canary(void) {
#if defined(__x86_64__)
    uint64_t value;
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(value));
    return value;
#else
    return __stack_chk_guard;
#endif
}

/* The calling thread's thread pointer. */
static uintptr_t thread_pointer(void) {
    uintptr_t tp;
#if defined(__x86_64__)
    __asm__ volatile("movq %%fs:0, %0" : "=r"(tp));
#else
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
#endif
    return tp;
}

/* The canary the hook seeds: AT_RANDOM's first 8 bytes, as a word whose
 * lowest byte is then 0; 0 when the vector has no AT_RANDOM. */
static uint64_t seed_of_at_random(void) {
    lc_result random = lc_auxv_get(LC_AT_RANDOM);
    if (random.error != 0 || random.value == 0) return 0;
    const uint8_t *bytes = (const uint8_t *)(uintptr_t)random.value;
    uint64_t seed = 0;
    for (unsigned i = 0; i < 8; i++) seed |= (uint64_t)bytes[i] << (8 * i);
    return seed & ~(uint64_t)0xff;
}

/*
 * Writes `length` bytes of 0x41 into an array of 16 of its frame, through
 * a pointer the compiler cannot bound, and returns the sum of the first
 * 16. A length of 16 stays in the array, and the function returns 16 *
 * 0x41; a length of OVERRUN_BYTES writes past it, over the canary's copy,
 * so that the check as it returns calls __stack_chk_fail.
 */
[[gnu::noinline]] static int overrun(size_t length) {
    unsigned char array[16];
    unsigned char *p = array;
    __asm__ volatile("" : "+r"(p) : : "memory");
    for (size_t i = 0; i < length; i++) p[i] = 0x41;
    __asm__ volatile("" : : "r"(p) : "memory");
    int sum = 0;
    for (size_t i = 0; i < sizeof array; i++) sum += array[i];
    return sum;
}

#define IN_BOUNDS_SUM (16 * 0x41)

/* So that a death dumps no core: tests/test_harness.c says why. */
static void no_core(void) {
    TEST_REQUIRE(lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0);
}

/* ===== the seed ===== */

static void test_canary_is_the_seed_of_at_random(void) {
    uint64_t expected = seed_of_at_random();
    TEST_REQUIRE(expected != 0);
    TEST_ASSERT_EQ(canary(), expected);
    TEST_ASSERT_EQ(canary() & 0xff, (uint64_t)0);
    TEST_ASSERT_EQ(overrun(16), IN_BOUNDS_SUM);
}

/* ===== __stack_chk_fail ===== */

static void test_an_overrun_dies_by_sigabrt(void) {
    no_core();
    TEST_EXPECT_SIGNAL(LC_SIGABRT);
    (void)overrun(OVERRUN_BYTES);
}

/* The wait status of `pid`, or -1. */
static int32_t wait_status(int64_t pid) {
    int32_t status = -1;
    if (lc_kernel_wait_for_child((int32_t)pid, &status, 0) != pid) return -1;
    return status;
}

/* A child whose fd 2 is a pipe overruns; the parent reads the pipe to its
 * end. qemu-user may add a line of its own after the child's, so the
 * child's line must be the first. */
static void test_an_overrun_writes_one_line_to_fd_2(void) {
    int32_t fds[2];
    TEST_REQUIRE(lc_kernel_create_pipe(fds, O_CLOEXEC) == 0);
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        if (lc_kernel_duplicate_fd(fds[1], 2, 0) != 2) lc_kernel_exit(90);
        if (lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0) lc_kernel_exit(91);
        (void)overrun(OVERRUN_BYTES);
        lc_kernel_exit(92);
    }
    TEST_REQUIRE(pid > 0);
    (void)lc_kernel_close_file(fds[1]);
    static char got[1024];
    size_t length = 0;
    for (;;) {
        lc_sysret n = lc_kernel_read_retry(fds[0], got + length, sizeof got - 1 - length);
        if (n <= 0) break;
        length += (size_t)n;
        if (length == sizeof got - 1) break;
    }
    (void)lc_kernel_close_file(fds[0]);
    int32_t status = wait_status(pid);
    TEST_ASSERT_EQ(status & 0x7f, LC_SIGABRT);
    size_t line = sizeof SMASHED_LINE - 1;
    TEST_REQUIRE(length >= line);
    TEST_ASSERT_EQ(lc_bytes_compare(got, SMASHED_LINE, line), 0);
    if (length > line) _test_print_text("  more after the line: the emulator's, as qemu-user's\n");
}

static void abort_handler(int signo) {
    (void)signo;
    lc_kernel_exit(3);
}

static void test_a_handler_or_a_block_of_sigabrt_does_not_stop_it(void) {
    no_core();
    TEST_REQUIRE_OK(lc_signal_handle(LC_SIGABRT, abort_handler));
    TEST_REQUIRE_OK(lc_signal_block(LC_SIGABRT));
    TEST_EXPECT_SIGNAL(LC_SIGABRT);
    (void)overrun(OVERRUN_BYTES);
}

static void crash_handler(int signo) {
    (void)signo;
    lc_kernel_exit(4);
}

static void test_the_crash_handler_does_not_run(void) {
    no_core();
    TEST_REQUIRE_OK(lc_on_crash(crash_handler));
    TEST_EXPECT_SIGNAL(LC_SIGABRT);
    (void)overrun(OVERRUN_BYTES);
}

/* --- seccomp and BPF, as <linux/seccomp.h> and <linux/filter.h> give them --- */

#define SECCOMP_SET_MODE_FILTER 1
#define SECCOMP_RET_ERRNO       0x00050000u
#define SECCOMP_RET_ALLOW       0x7fff0000u
#define SECCOMP_RET_KILL        0x80000000u
#define BPF_LD_W_ABS            0x20    /* BPF_LD | BPF_W | BPF_ABS */
#define BPF_JEQ_K               0x15    /* BPF_JMP | BPF_JEQ | BPF_K */
#define BPF_RET_K               0x06    /* BPF_RET | BPF_K */
#define EPERM_NUMBER            1
#if defined(__x86_64__)
#define AUDIT_ARCH_THIS 0xc000003eu
#else
#define AUDIT_ARCH_THIS 0xc00000b7u
#endif

typedef struct { uint16_t code; uint8_t jt; uint8_t jf; uint32_t k; } bpf_insn;
typedef struct { uint16_t length; const bpf_insn *filter; } bpf_program;

/* Does a seccomp filter work here? A child installs one that allows every
 * call of this arch, as test_index's does. */
static bool seccomp_works(void) {
    static const bpf_insn allow_all[4] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    static const bpf_program all = { 4, allow_all };
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) {
        (void)lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        lc_kernel_exit(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, (void *)&all) == 0 ? 0 : 1);
    }
    return pid > 0 && wait_status(pid) == 0;
}

static void test_exit_group_ends_it_where_the_signal_cannot(void) {
    if (!seccomp_works()) TEST_SKIP("seccomp filters do not work here: qemu-user does not implement them");
    static const bpf_insn filter[] = {
        { BPF_LD_W_ABS, 0, 0, 4 },
        { BPF_JEQ_K, 1, 0, AUDIT_ARCH_THIS },
        { BPF_RET_K, 0, 0, SECCOMP_RET_KILL },
        { BPF_LD_W_ABS, 0, 0, 0 },
        { BPF_JEQ_K, 0, 1, SYS_tgkill },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ERRNO | EPERM_NUMBER },
        { BPF_RET_K, 0, 0, SECCOMP_RET_ALLOW },
    };
    static const bpf_program program = { sizeof filter / sizeof filter[0], filter };
    no_core();
    TEST_REQUIRE(lc_kernel_prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0);
    TEST_REQUIRE(lc_kernel_seccomp(SECCOMP_SET_MODE_FILTER, 0, (void *)&program) == 0);
    TEST_EXPECT_EXIT(128 + LC_SIGABRT);
    (void)overrun(OVERRUN_BYTES);
}

/* ===== threads ===== */

typedef struct {
    uint64_t  canary;
    uintptr_t thread_pointer;
    int       sum;
} probe;

static int32_t probe_thread(void *arg) {
    probe *p = arg;
    p->canary = canary();
    p->thread_pointer = thread_pointer();
    p->sum = overrun(16);
    return 0;
}

static void test_a_thread_has_the_canary_of_main(void) {
    probe p = { 0 };
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, probe_thread, &p));
    lc_thread_join(&thread);
    TEST_ASSERT_EQ(p.canary, canary());
    TEST_ASSERT_EQ(p.canary, seed_of_at_random());
    TEST_ASSERT(p.thread_pointer != thread_pointer());
    TEST_ASSERT_EQ(p.sum, IN_BOUNDS_SUM);
}

static int32_t overrun_thread(void *arg) {
    (void)arg;
    return overrun(OVERRUN_BYTES);
}

static void test_an_overrun_in_a_thread_ends_the_process(void) {
    no_core();
    TEST_EXPECT_SIGNAL(LC_SIGABRT);
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, overrun_thread, NULL));
    lc_thread_join(&thread);
}

/* ===== children ===== */

/* A child's exit status: 0 when it read the caller's canary, and the
 * caller's thread pointer where `same_pointer` says it must, and a
 * function built with the stack protector returned there. */
static int child_status(uint64_t expected_canary, uintptr_t caller_pointer, bool same_pointer) {
    if (canary() != expected_canary) return 1;
    if (same_pointer && thread_pointer() != caller_pointer) return 2;
    if (!same_pointer && thread_pointer() == caller_pointer) return 3;
    if (overrun(16) != IN_BOUNDS_SUM) return 4;
    return 0;
}

static void test_a_fork_child_keeps_the_canary(void) {
    uint64_t expected = canary();
    uintptr_t tp = thread_pointer();
    lc_sysret pid = lc_kernel_fork();
    if (pid == 0) lc_kernel_exit(child_status(expected, tp, true));
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(wait_status(pid), 0);
}

typedef struct {
    uint64_t  canary;
    uintptr_t thread_pointer;
    bool      same_pointer;
} child_probe;

static int child_probe_entry(void *arg) {
    child_probe *p = arg;
    return child_status(p->canary, p->thread_pointer, p->same_pointer);
}

static uint8_t *map_child_stack(void) {
    uint8_t *stack = lc_kernel_map_memory(NULL, CHILD_STACK_SIZE, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return stack == MAP_FAILED ? NULL : stack;
}

/* lc_kernel_clone with neither CLONE_VM nor CLONE_SETTLS: a copy of the
 * memory, and the caller's thread pointer, which names the copy of its
 * block. */
static void test_a_clone_child_without_settls_keeps_it(void) {
    child_probe p = { canary(), thread_pointer(), true };
    uint8_t *stack = map_child_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_sysret pid = lc_kernel_clone(SIGCHLD, stack + CHILD_STACK_SIZE, child_probe_entry, &p);
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(wait_status(pid), 0);
    lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
}

/* A vfork child runs on its caller's block while the caller waits. Under
 * qemu-user, which makes CLONE_VFORK a fork, on a copy of it at the same
 * address: the same thread pointer either way. */
static void test_a_vfork_child_runs_on_its_callers_canary(void) {
    child_probe p = { canary(), thread_pointer(), true };
    uint8_t *stack = map_child_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | CLONE_VFORK | SIGCHLD, stack + CHILD_STACK_SIZE,
                                    child_probe_entry, &p);
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(wait_status(pid), 0);
    lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
}

/* A CLONE_VM child gets a block of its own at the top of its stack, with
 * the caller's canary on x86_64. */
static void test_a_clone_vm_child_has_the_canary(void) {
    child_probe p = { canary(), thread_pointer(), false };
    uint8_t *stack = map_child_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | SIGCHLD, stack + CHILD_STACK_SIZE, child_probe_entry, &p);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(wait_status(pid), 0);
    lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
}

static int overrun_child(void *arg) {
    (void)arg;
    return overrun(OVERRUN_BYTES);
}

/* The overrun ends the child, which is a process of its own, by SIGABRT;
 * the caller, which shares its memory, runs on. */
static void test_an_overrun_in_a_clone_vm_child_ends_it(void) {
    no_core();
    uint8_t *stack = map_child_stack();
    TEST_REQUIRE_NOT_NULL(stack);
    lc_sysret pid = lc_kernel_clone(CLONE_VM | SIGCHLD, stack + CHILD_STACK_SIZE, overrun_child, NULL);
    if (pid == -LC_ERR_INVAL) {
        lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
        TEST_SKIP("clone refuses CLONE_VM without CLONE_THREAD: qemu-user does");
    }
    TEST_REQUIRE(pid > 0);
    TEST_ASSERT_EQ(wait_status(pid) & 0x7f, LC_SIGABRT);
    lc_kernel_unmap_memory(stack, CHILD_STACK_SIZE);
    TEST_ASSERT_EQ(overrun(16), IN_BOUNDS_SUM);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_canary_is_the_seed_of_at_random);
    TEST_RUN(test_an_overrun_dies_by_sigabrt);
    TEST_RUN(test_an_overrun_writes_one_line_to_fd_2);
    TEST_RUN(test_a_handler_or_a_block_of_sigabrt_does_not_stop_it);
    TEST_RUN(test_the_crash_handler_does_not_run);
    TEST_RUN(test_exit_group_ends_it_where_the_signal_cannot);
    TEST_RUN(test_a_thread_has_the_canary_of_main);
    TEST_RUN(test_an_overrun_in_a_thread_ends_the_process);
    TEST_RUN(test_a_fork_child_keeps_the_canary);
    TEST_RUN(test_a_clone_child_without_settls_keeps_it);
    TEST_RUN(test_a_vfork_child_runs_on_its_callers_canary);
    TEST_RUN(test_a_clone_vm_child_has_the_canary);
    TEST_RUN(test_an_overrun_in_a_clone_vm_child_ends_it);
    return test_main();
}
