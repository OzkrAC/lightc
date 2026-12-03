/*
 * test_tcb_ssp — the functions of test_tcb that are built with the stack
 * protector (-fstack-protector-all, configure's edge for this file), whose
 * every function then reads the canary as it starts and compares it as it
 * returns: on x86_64 the word at %fs:0x28, which is the canary of the
 * thread's control block (src/tcb.h), and on aarch64 __stack_chk_guard.
 * A function whose canary changed between the two calls __stack_chk_fail,
 * which the suite defines, weak, to end the process with SSP_FAILED, so
 * that the test that ran it fails with that status.
 *
 * Before the control block, FS pointed at the thread's heap local, or at
 * the heap's TLS sentinel until its first allocation, and the word at
 * %fs:0x28 was the head of the local's list of pages of the smallest
 * class: a protected function in which the thread took or gave back such a
 * page, as its first allocation of that class does, read one canary as it
 * started and another as it returned, and called __stack_chk_fail.
 */

#include "test_tcb_ssp.h"
#include <lightc/heap.h>
#include <lightc/string.h>
#include <lightc/thread.h>

/* The canary as this protected function reads it, after a buffer that
 * makes it take one. */
uintptr_t ssp_canary_now(void) {
    volatile char buffer[64];
    buffer[0] = 1;
#if defined(__x86_64__)
    uintptr_t canary;
    __asm__ volatile("movq %%fs:0x28, %0" : "=r"(canary));
    return canary + (uintptr_t)(buffer[0] - 1);
#else
    return (uintptr_t)(buffer[0] - 1);
#endif
}

/* Allocates `count` blocks of `size` bytes, at most SSP_HELD_MAX, holds
 * them all, then frees them, all inside one protected frame: in a thread
 * that never allocated, its first allocation comes in the middle, and the
 * thread takes pages of the class, several when the blocks are small, and
 * gives them back. Returns how many allocations failed. */
int ssp_allocate_inside_a_frame(size_t count, size_t size) {
    char buffer[128];
    void *held[SSP_HELD_MAX];
    lc_bytes_fill(buffer, 0x5a, sizeof buffer);
    if (count > SSP_HELD_MAX) count = SSP_HELD_MAX;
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

static int32_t ssp_thread(void *arg) {
    ssp_thread_report *report = arg;
    char buffer[64];
    lc_bytes_fill(buffer, 0, sizeof buffer);
    report->canary = ssp_canary_now();
    report->failed = ssp_allocate_inside_a_frame(SSP_HELD_MAX, 8) + ssp_allocate_inside_a_frame(100, 300);
    return buffer[0];
}

/* Starts a thread that runs ssp_thread, and joins it, inside a protected
 * frame. Returns the thread's status, or -1 when the create fails. */
int ssp_run_a_thread(ssp_thread_report *report) {
    char buffer[64];
    lc_bytes_fill(buffer, 0, sizeof buffer);
    lc_thread thread;
    if (lc_thread_create(&thread, ssp_thread, report).error != 0) return -1;
    lc_result joined = lc_thread_join_result(&thread);
    return joined.error != 0 ? -1 : (int)joined.value + buffer[0];
}
