/*
 * THR-min-stack-sigframe — a signal frame takes at most half of the
 * smallest stack a thread can have.
 *
 * lc_thread_create_with_stack takes a stack of LC_THREAD_MIN_STACK_SIZE,
 * 16 KiB, or more. A signal that interrupts a thread that has no alternate
 * stack pushes its frame on the thread's stack, and a frame grows with the
 * register state it saves: AT_MINSIGSTKSZ is the most the kernel says one
 * takes. On an x86_64 host with AMX that is 11952 bytes, which leaves 4432
 * of the 16 KiB for the code the signal interrupts and for the handler, and
 * an aarch64 host with a large SME state takes more. The least stack should
 * be, at run time, the larger of 16 KiB and twice AT_MINSIGSTKSZ.
 *
 * The defect is open, so this program is pending. It fails on such a host,
 * and passes on one whose frames are small, as most hosts without AMX are.
 */

#include "test.h"
#include <lightc/memory.h>
#include <lightc/thread.h>

/* MINSIGSTKSZ of <asm/signal.h>: what a signal frame needs where the kernel
 * gives no AT_MINSIGSTKSZ, as x86_64's before 5.14 do. */
#if defined(__x86_64__)
#define UAPI_MINSIGSTKSZ 2048
#elif defined(__aarch64__)
#define UAPI_MINSIGSTKSZ 5120
#endif

static void test_signal_frame_takes_half_the_least_thread_stack(void) {
    lc_result r = lc_auxv_get(LC_AT_MINSIGSTKSZ);
    uint64_t frame = r.error == 0 ? (uint64_t)r.value : UAPI_MINSIGSTKSZ;
    _test_print_text(r.error == 0 ? "  AT_MINSIGSTKSZ: " : "  no AT_MINSIGSTKSZ: MINSIGSTKSZ, ");
    lc_print_unsigned(TEST_FD, frame);
    _test_print_text(" bytes, against half of LC_THREAD_MIN_STACK_SIZE: ");
    lc_print_unsigned(TEST_FD, LC_THREAD_MIN_STACK_SIZE / 2);
    lc_print_newline(TEST_FD);
    TEST_ASSERT(frame <= LC_THREAD_MIN_STACK_SIZE / 2);
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_signal_frame_takes_half_the_least_thread_stack);
    return test_main();
}
