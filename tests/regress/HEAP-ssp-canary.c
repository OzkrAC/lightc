/*
 * HEAP-ssp-canary — a function built with the stack protector keeps its
 * canary across its thread's first allocation, and across the pages its
 * thread takes and gives back.
 *
 * Code built with -fstack-protector reads a canary as a function starts
 * and compares it as the function returns, and calls __stack_chk_fail when
 * the two differ. On x86_64, GCC and clang read it at %fs:0x28. Under
 * lightc the thread pointer pointed at the heap's TLS sentinel until the
 * thread's first allocation, and then at the thread's heap local, whose
 * word at 0x28 was the head of its list of pages of the smallest class.
 * So a protected function in which its thread made its first allocation,
 * or took or gave back a page of that class, read one canary as it started
 * and another as it returned, and called __stack_chk_fail with no overflow
 * anywhere: a program built with the stack protector, as distributions'
 * compilers build by default, died at the first such return.
 *
 * The thread pointer now points at the thread's control block from the
 * thread's first instruction (src/tcb.h), whose word at %fs:0x28 is the
 * canary, which no heap call changes and which a thread of
 * lc_thread_create takes from its creator. On aarch64 the canary is the
 * global __stack_chk_guard, which the defect never touched, so there the
 * program passes with or without the fix.
 *
 * The whole program is built with -fstack-protector-all
 * (tests/regress/HEAP-ssp-canary.cflags), so every function of it, the
 * tests' and those of tests/test.h, checks its canary as it returns. Its
 * __stack_chk_fail ends the process with SSP_FAILED, which fails the test
 * that called it; on x86_64 each test also compares the word at %fs:0x28
 * before and after, for a message that names the change. Each test runs
 * in a process of its own that has not allocated, so its first allocation
 * is the one inside the frame:
 *
 *   test_first_allocation_inside_a_frame: a protected frame makes main's
 *   first allocation, holds 768 blocks of 8 bytes, which take pages of the
 *   smallest class, then frees them, which gives pages back.
 *
 *   test_pages_of_another_class_inside_a_frame: the same with 100 blocks
 *   of 48 bytes, of a class whose list was not at 0x28 of the local.
 *
 *   test_thread_allocates_inside_its_frames: a thread of lc_thread_create
 *   does both in frames of its own, and the frame of its creator that
 *   made the create and the join keeps its canary too.
 *
 * Before the fix, on x86_64, the first and third failed with
 * __stack_chk_fail and SSP_FAILED. The second passed: its first
 * allocation moved the thread pointer from the sentinel to the local, but
 * the word at 0x28 was 0 in both, as no page of the smallest class came.
 */

#include "test.h"
#include <lightc/heap.h>
#include <lightc/string.h>
#include <lightc/syscall.h>
#include <lightc/thread.h>

/* The status __stack_chk_fail ends the process with. */
#define SSP_FAILED 86

/* The most blocks allocate_inside_a_frame holds at once. */
#define HELD_MAX 768

/* Called by a protected function whose canary changed between its start
 * and its return. Weak, so that one the library defines, as the stack
 * protector's own work will, takes its place. */
[[gnu::weak, noreturn]] void __stack_chk_fail(void) {
    static const char message[] = "HEAP-ssp-canary: __stack_chk_fail: the canary changed under a frame\n";
    lc_kernel_write_bytes(2, message, sizeof(message) - 1);
    lc_kernel_exit(SSP_FAILED);
}
#if defined(__aarch64__)
/* The canary GCC reads on aarch64; weak, as __stack_chk_fail is. */
[[gnu::weak]] uintptr_t __stack_chk_guard = 0x2a5eed;
#endif

/* The canary as a protected function reads it: the word at %fs:0x28 on
 * x86_64; 0 on aarch64, where it is a global that no heap call touches. */
static uintptr_t canary_now(void) {
#if defined(__x86_64__)
    uintptr_t canary;
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(canary));
    return canary;
#else
    return 0;
#endif
}

/* Allocates `count` blocks of `size` bytes, at most HELD_MAX, holds them
 * all, then frees them, inside one protected frame, with a buffer of its
 * own that makes every stack protector put a canary in it. Returns how
 * many allocations failed, and 1 more when the buffer changed. */
[[gnu::noinline]] static int allocate_inside_a_frame(size_t count, size_t size) {
    char buffer[128];
    void *held[HELD_MAX];
    lc_bytes_fill(buffer, 0x5a, sizeof buffer);
    if (count > HELD_MAX) count = HELD_MAX;
    int failed = 0;
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        lc_result_ptr block = lc_heap_allocate(size);
        if (block.error != 0) {
            failed++;
            continue;
        }
        lc_bytes_copy(block.value, buffer, size < sizeof buffer ? size : sizeof buffer);
        held[kept++] = block.value;
    }
    for (size_t i = 0; i < kept; i++) lc_heap_free(held[i]);
    return failed + (buffer[127] != 0x5a);
}

static void test_first_allocation_inside_a_frame(void) {
    uintptr_t before = canary_now();
    TEST_ASSERT_EQ(allocate_inside_a_frame(HELD_MAX, 8), 0);
    TEST_ASSERT_EQ(canary_now(), before);
}

static void test_pages_of_another_class_inside_a_frame(void) {
    uintptr_t before = canary_now();
    TEST_ASSERT_EQ(allocate_inside_a_frame(100, 48), 0);
    TEST_ASSERT_EQ(canary_now(), before);
}

typedef struct {
    uintptr_t canary_at_start;
    uintptr_t canary_at_end;
    int       failed;
} thread_report;

static int32_t allocating_thread(void *arg) {
    thread_report *report = arg;
    char buffer[64];
    lc_bytes_fill(buffer, 0, sizeof buffer);
    report->canary_at_start = canary_now();
    report->failed = allocate_inside_a_frame(HELD_MAX, 8) + allocate_inside_a_frame(100, 300);
    report->canary_at_end = canary_now();
    return buffer[0];
}

static void test_thread_allocates_inside_its_frames(void) {
    uintptr_t before = canary_now();
    thread_report report = { 0 };
    lc_thread thread;
    TEST_REQUIRE_OK(lc_thread_create(&thread, allocating_thread, &report));
    lc_result joined = lc_thread_join_result(&thread);
    TEST_ASSERT_EQ(joined.error, 0);
    TEST_ASSERT_EQ(joined.value, 0);
    TEST_ASSERT_EQ(report.failed, 0);
    TEST_ASSERT_EQ(report.canary_at_end, report.canary_at_start);
    TEST_ASSERT_EQ(canary_now(), before);
}

int main(int argc, char **argv, char **envp) {
    test_init(argc, argv);
    test_chaos_init(envp);   /* LC_CHAOS, in the faultinject build */
    TEST_RUN(test_first_allocation_inside_a_frame);
    TEST_RUN(test_pages_of_another_class_inside_a_frame);
    TEST_RUN(test_thread_allocates_inside_its_frames);
    return test_main();
}
