/*
 * test_tcb_ssp.h — what tests/test_tcb_ssp.c, built with the stack
 * protector, gives tests/test_tcb.c.
 */

#ifndef LIGHTC_TEST_TCB_SSP_H
#define LIGHTC_TEST_TCB_SSP_H

#include <stddef.h>
#include <stdint.h>

/* The status the suite's __stack_chk_fail ends the process with. */
#define SSP_FAILED 86

/* The most blocks ssp_allocate_inside_a_frame holds at once. */
#define SSP_HELD_MAX 768

typedef struct {
    uintptr_t canary;   /* what the thread's protected function read */
    int       failed;   /* its allocations that failed */
} ssp_thread_report;

uintptr_t ssp_canary_now(void);
int ssp_allocate_inside_a_frame(size_t count, size_t size);
int ssp_run_a_thread(ssp_thread_report *report);

#endif
