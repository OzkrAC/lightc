/*
 * test_coroutine.c — tests for lightc coroutine scheduler, and for the
 * stacks, contexts and switch under it.
 */

#include "test.h"
#include <lightc/coroutine.h>

/* ===== Scheduler lifecycle ===== */

static void test_scheduler_create_destroy(void) {
    lc_scheduler sched = lc_scheduler_create();
    TEST_ASSERT_EQ(sched.count, 0);
    TEST_ASSERT_EQ(sched.active_count, 0);
    lc_scheduler_destroy(&sched);
    TEST_ASSERT_EQ(sched.count, 0);
}

/* ===== Single coroutine ===== */

static int32_t single_ran;

static void single_coroutine_func(void *arg) {
    (void)arg;
    single_ran = 1;
}

static void test_single_coroutine(void) {
    single_ran = 0;
    lc_scheduler sched = lc_scheduler_create();

    lc_coroutine *co = lc_coroutine_create(&sched, single_coroutine_func, NULL);
    TEST_ASSERT_NOT_NULL(co);

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(single_ran, 1);
    lc_scheduler_destroy(&sched);
}

/* ===== Multiple coroutines — each increments counter ===== */

static int32_t multi_counter;

static void multi_increment_func(void *arg) {
    (void)arg;
    multi_counter++;
}

static void test_multiple_coroutines(void) {
    multi_counter = 0;
    lc_scheduler sched = lc_scheduler_create();

    for (int i = 0; i < 3; i++) {
        lc_coroutine *co = lc_coroutine_create(&sched, multi_increment_func, NULL);
        TEST_ASSERT_NOT_NULL(co);
    }

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(multi_counter, 3);
    lc_scheduler_destroy(&sched);
}

/* ===== Yield — interleaved ordering ===== */

#define ORDER_SIZE 6
static int32_t order_buf[ORDER_SIZE];
static int32_t order_idx;

static void yield_writer_a(void *arg) {
    (void)arg;
    order_buf[order_idx++] = 1;  /* A writes 1 */
    lc_coroutine_yield();
    order_buf[order_idx++] = 1;  /* A writes 1 */
    lc_coroutine_yield();
    order_buf[order_idx++] = 1;  /* A writes 1 */
}

static void yield_writer_b(void *arg) {
    (void)arg;
    order_buf[order_idx++] = 2;  /* B writes 2 */
    lc_coroutine_yield();
    order_buf[order_idx++] = 2;  /* B writes 2 */
    lc_coroutine_yield();
    order_buf[order_idx++] = 2;  /* B writes 2 */
}

static void test_coroutine_yield_interleaved(void) {
    order_idx = 0;
    for (int i = 0; i < ORDER_SIZE; i++) order_buf[i] = 0;

    lc_scheduler sched = lc_scheduler_create();

    lc_coroutine *co_a = lc_coroutine_create(&sched, yield_writer_a, NULL);
    lc_coroutine *co_b = lc_coroutine_create(&sched, yield_writer_b, NULL);
    TEST_ASSERT_NOT_NULL(co_a);
    TEST_ASSERT_NOT_NULL(co_b);

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(order_idx, ORDER_SIZE);

    /* Expect interleaved: A(1), B(2), A(1), B(2), A(1), B(2) */
    TEST_ASSERT_EQ(order_buf[0], 1);
    TEST_ASSERT_EQ(order_buf[1], 2);
    TEST_ASSERT_EQ(order_buf[2], 1);
    TEST_ASSERT_EQ(order_buf[3], 2);
    TEST_ASSERT_EQ(order_buf[4], 1);
    TEST_ASSERT_EQ(order_buf[5], 2);

    lc_scheduler_destroy(&sched);
}

/* ===== H6 regression: aarch64 d8-d15 preserved across a context switch =====
 *
 * AAPCS64 makes the low 64 bits of v8-v15 callee-saved. Two coroutines each pin
 * a distinct bit pattern into d8-d15, yield (letting the other overwrite those
 * physical registers), then read them back. If the switch dropped d8-d15, each
 * coroutine would read the OTHER's pattern.
 *
 * The load, the call to lc_coroutine_yield and the store are one asm statement,
 * so no compiler-generated code runs between them and only lc_coroutine_switch
 * can keep the pattern alive. Separate load and store helpers do not work: a
 * helper that loads d8-d15 must restore them for its caller, so its epilogue
 * undoes the load before the yield. That is what happens at -O0, where nothing
 * is inlined. The clobbers name every register the call may change, so the
 * compiler keeps the two pointers in callee-saved registers and saves the
 * caller's d8-d15 itself.
 *
 * x86_64 SysV has no callee-saved SIMD registers, so this concern is aarch64
 * only; elsewhere the test is a no-op that trivially passes.
 */
#if defined(__aarch64__)
static void fp_pin_yield_read(const double *want, double *got) {
    __asm__ volatile(
        "ldp d8,  d9,  [%0, #0]\n\t"
        "ldp d10, d11, [%0, #16]\n\t"
        "ldp d12, d13, [%0, #32]\n\t"
        "ldp d14, d15, [%0, #48]\n\t"
        "bl  lc_coroutine_yield\n\t"     /* the other coroutine runs here */
        "stp d8,  d9,  [%1, #0]\n\t"
        "stp d10, d11, [%1, #16]\n\t"
        "stp d12, d13, [%1, #32]\n\t"
        "stp d14, d15, [%1, #48]"
        :
        : "r"(want), "r"(got)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
          "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18",
          "x30",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
          "cc", "memory");
}

static const double fp_a_want[8] = { 11, 12, 13, 14, 15, 16, 17, 18 };
static const double fp_b_want[8] = { 101, 102, 103, 104, 105, 106, 107, 108 };
static double fp_a_got[8];
static double fp_b_got[8];

static void fp_coro_a(void *arg) {
    (void)arg;
    fp_pin_yield_read(fp_a_want, fp_a_got);  /* must read back A's pattern */
}
static void fp_coro_b(void *arg) {
    (void)arg;
    fp_pin_yield_read(fp_b_want, fp_b_got);
}
#endif

static void test_coroutine_fp_callee_saved(void) {
#if defined(__aarch64__)
    for (int i = 0; i < 8; i++) { fp_a_got[i] = 0; fp_b_got[i] = 0; }

    lc_scheduler sched = lc_scheduler_create();
    lc_coroutine *ca = lc_coroutine_create(&sched, fp_coro_a, NULL);
    lc_coroutine *cb = lc_coroutine_create(&sched, fp_coro_b, NULL);
    TEST_ASSERT_NOT_NULL(ca);
    TEST_ASSERT_NOT_NULL(cb);

    lc_scheduler_run(&sched);

    for (int i = 0; i < 8; i++) {
        TEST_ASSERT(fp_a_got[i] == fp_a_want[i]);  /* A kept its d8-d15 */
        TEST_ASSERT(fp_b_got[i] == fp_b_want[i]);  /* B kept its d8-d15 */
    }

    lc_scheduler_destroy(&sched);
#else
    /* No callee-saved SIMD registers on this ABI — nothing to preserve. */
    TEST_ASSERT(true);
#endif
}

/* ===== Coroutine with argument ===== */

static int32_t received_arg;

static void arg_receiver_func(void *arg) {
    received_arg = (int32_t)(intptr_t)arg;
}

static void test_coroutine_with_argument(void) {
    received_arg = 0;
    lc_scheduler sched = lc_scheduler_create();

    lc_coroutine *co = lc_coroutine_create(&sched, arg_receiver_func, (void *)(intptr_t)99);
    TEST_ASSERT_NOT_NULL(co);

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(received_arg, 99);
    lc_scheduler_destroy(&sched);
}

/* ===== Max coroutines — create LC_MAX_COROUTINES ===== */

static int32_t max_run_count;

static void max_coroutine_func(void *arg) {
    (void)arg;
    max_run_count++;
}

static void test_max_coroutines(void) {
    max_run_count = 0;
    lc_scheduler sched = lc_scheduler_create();

    for (int i = 0; i < LC_MAX_COROUTINES; i++) {
        lc_coroutine *co = lc_coroutine_create(&sched, max_coroutine_func, NULL);
        TEST_ASSERT_NOT_NULL(co);
    }

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(max_run_count, LC_MAX_COROUTINES);
    lc_scheduler_destroy(&sched);
}

/* ===== Over-capacity — 257th returns NULL ===== */

static void dummy_func(void *arg) { (void)arg; }

static void test_over_capacity(void) {
    lc_scheduler sched = lc_scheduler_create();

    for (int i = 0; i < LC_MAX_COROUTINES; i++) {
        lc_coroutine *co = lc_coroutine_create(&sched, dummy_func, NULL);
        TEST_ASSERT_NOT_NULL(co);
    }

    /* The 257th should fail */
    lc_coroutine *overflow = lc_coroutine_create(&sched, dummy_func, NULL);
    TEST_ASSERT_NULL(overflow);

    /* Run and destroy to clean up the 256 stacks */
    lc_scheduler_run(&sched);
    lc_scheduler_destroy(&sched);
}

/* ===== Stack alignment at coroutine entry ===== */

/*
 * Regression test for the coroutine entry-stack alignment. Both the System V
 * AMD64 and AArch64 ABIs require a 16-byte-aligned stack. The trampoline is
 * entered via a return-address jump; if the initial context stack pointer is
 * off by 8, the whole coroutine call tree runs misaligned and any aligned SSE
 * spill (movaps) faults.
 *
 * lc_probe_entry_sp() is a *naked* function (no prologue at any optimization
 * level) that reads the stack pointer as its first instruction, i.e. the value
 * on entry via `call`/`bl`. The ABI pins that value:
 *   x86_64  — the caller leaves rsp 16-aligned before `call`, which pushes an
 *             8-byte return address, so a correctly-aligned frame gives
 *             rsp & 15 == 8.
 *   aarch64 — the return address lives in lr (nothing pushed), so a correctly
 *             aligned frame gives sp & 15 == 0.
 * A trampoline that mis-set the stack by 8 flips this modulus, so the check
 * discriminates the bug cleanly without provoking a fault.
 */
#if defined(__x86_64__)
__attribute__((naked, noinline)) static unsigned long lc_probe_entry_sp(void) {
    __asm__ volatile ("mov %rsp, %rax\n\tret");
}
#define LC_ENTRY_SP_MOD 8u
#elif defined(__aarch64__)
__attribute__((naked, noinline)) static unsigned long lc_probe_entry_sp(void) {
    __asm__ volatile ("mov x0, sp\n\tret");
}
#define LC_ENTRY_SP_MOD 0u
#else
static unsigned long lc_probe_entry_sp(void) { return 0u; }
#define LC_ENTRY_SP_MOD 0u
#endif

static int32_t align_probe_ok;
static int32_t align_probe_ran;

static void alignment_probe_func(void *arg) {
    (void)arg;
    align_probe_ok  = (lc_probe_entry_sp() & 15u) == LC_ENTRY_SP_MOD;
    align_probe_ran = 1;
}

static void test_coroutine_stack_alignment(void) {
    align_probe_ok = 0;
    align_probe_ran = 0;

    lc_scheduler sched = lc_scheduler_create();
    lc_coroutine *co = lc_coroutine_create(&sched, alignment_probe_func, NULL);
    TEST_ASSERT_NOT_NULL(co);

    lc_scheduler_run(&sched);

    TEST_ASSERT_EQ(align_probe_ran, 1);
    TEST_ASSERT_EQ(align_probe_ok, 1);  /* 16-byte-aligned local => aligned frame */

    lc_scheduler_destroy(&sched);
}

/* ===== M2: scheduler lifecycle hazards ===== */

/* Yield with no scheduler running on this thread must be a safe no-op, not a
 * NULL-deref of the current-scheduler TLS slot. Must run before any scheduler
 * has run on this thread, so it is registered first in main(). */
static void test_coroutine_yield_no_scheduler(void) {
    lc_coroutine_yield();
    lc_coroutine_yield();
    TEST_ASSERT(true);  /* reaching here without a crash is the assertion */
}

/* Re-running a scheduler whose coroutines have all finished must be a no-op —
 * never resurrect a FINISHED coroutine (its context sits past its final yield,
 * so resuming it is UB). */
static int32_t rerun_exec_count;  /* coroutines are cooperative — plain int is fine */
static void rerun_coro(void *arg) {
    (void)arg;
    rerun_exec_count++;
}

static void test_coroutine_scheduler_rerun(void) {
    rerun_exec_count = 0;

    lc_scheduler sched = lc_scheduler_create();
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, rerun_coro, NULL));
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, rerun_coro, NULL));

    lc_scheduler_run(&sched);
    TEST_ASSERT_EQ(rerun_exec_count, 2);  /* both ran exactly once */

    /* Second run: nothing runnable remains — no re-exec, no UB, no crash. */
    lc_scheduler_run(&sched);
    TEST_ASSERT_EQ(rerun_exec_count, 2);

    lc_scheduler_destroy(&sched);
}

/* A capacity whose backing array can't be allocated must leave the scheduler
 * unusable (capacity 0) so create() refuses, rather than writing through NULL. */
static void test_coroutine_scheduler_oom(void) {
    lc_scheduler sched = lc_scheduler_create_with_capacity(0xFFFFFFFFu);
    TEST_ASSERT_NULL(sched.coroutines);
    TEST_ASSERT_EQ(sched.capacity, (uint32_t)0);

    lc_coroutine *co = lc_coroutine_create(&sched, rerun_coro, NULL);
    TEST_ASSERT_NULL(co);  /* refused — no wild write through a NULL array */

    lc_scheduler_destroy(&sched);  /* safe on an empty scheduler */
}

/* ===== The FP control state of a coroutine =====
 *
 * Each context keeps its own FP control state across a switch: MXCSR's
 * control bits and the x87 control word on x86_64, FPCR on aarch64
 * (tests/regress/CORO-mxcsr checks that). A new coroutine starts with that
 * of the code that created it, at lc_coroutine_create, as a thread starts
 * with its creator's. The exception flags are not part of it: they stay
 * the thread's, as a call does not preserve them either. */

#if defined(__x86_64__)
static uint32_t get_mxcsr(void) {
    uint32_t word;
    __asm__ volatile("stmxcsr %0" : "=m"(word));
    return word;
}
static uint16_t get_x87_control(void) {
    uint16_t word;
    __asm__ volatile("fnstcw %0" : "=m"(word));
    return word;
}
/* MXCSR without its flags in the low half, the x87 control word above */
static uint64_t fp_mode(void) {
    return (uint64_t)(get_mxcsr() & ~0x3fu) | (uint64_t)get_x87_control() << 32;
}
/* Sets the mode, and clears MXCSR's flags. */
static void fp_set_mode(uint64_t word) {
    uint32_t mxcsr = (uint32_t)word;
    uint16_t x87 = (uint16_t)(word >> 32);
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
    __asm__ volatile("fldcw %0" : : "m"(x87));
}
/* Whether an inexact operation has raised its flag, PE */
static bool fp_inexact_raised(void) {
    return (get_mxcsr() & 0x20u) != 0;
}
#define FP_DEFAULT     0x0000037f00001f80ull  /* to nearest; x87 extended */
#define FP_TOWARD_ZERO 0x00000f7f0000ff80ull  /* and flush-to-zero; x87 too */
#define FP_UP          0x00000b7f00005f80ull  /* x87 too */
#define FP_DOWN        0x0000077f00003f80ull  /* x87 too */
#elif defined(__aarch64__)
static uint64_t fp_mode(void) {
    uint64_t word;
    __asm__ volatile("mrs %0, fpcr" : "=r"(word));
    return word;
}
/* Sets the mode, and clears FPSR's flags. */
static void fp_set_mode(uint64_t word) {
    __asm__ volatile("msr fpcr, %0" : : "r"(word));
    __asm__ volatile("msr fpsr, xzr");
}
/* Whether an inexact operation has raised its flag, FPSR's IXC */
static bool fp_inexact_raised(void) {
    uint64_t status;
    __asm__ volatile("mrs %0, fpsr" : "=r"(status));
    return (status & 0x10u) != 0;
}
#define FP_DEFAULT     0x00000000ull          /* to nearest */
#define FP_TOWARD_ZERO 0x01c00000ull          /* and flush-to-zero */
#define FP_UP          0x00400000ull
#define FP_DOWN        0x00800000ull
#endif

static uint64_t started_in[3];

static void record_mode(void *arg) {
    started_in[(intptr_t)arg] = fp_mode();
}

/* Records its mode, then sets another and makes and runs a scheduler of
 * its own, whose coroutine must start in that one. */
static void record_and_nest(void *arg) {
    started_in[(intptr_t)arg] = fp_mode();
    fp_set_mode(FP_DOWN);
    lc_scheduler inner = lc_scheduler_create_with_capacity(1);
    if (lc_coroutine_create(&inner, record_mode, (void *)(intptr_t)2) != NULL)
        lc_scheduler_run(&inner);
    lc_scheduler_destroy(&inner);
}

static void test_coroutine_starts_in_its_creators_fp_mode(void) {
    for (int i = 0; i < 3; i++) started_in[i] = 0;

    lc_scheduler sched = lc_scheduler_create_with_capacity(2);
    fp_set_mode(FP_TOWARD_ZERO);
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, record_and_nest, (void *)(intptr_t)0));
    fp_set_mode(FP_UP);
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, record_mode, (void *)(intptr_t)1));
    fp_set_mode(FP_DEFAULT);
    lc_scheduler_run(&sched);
    uint64_t main_after = fp_mode();
    lc_scheduler_destroy(&sched);

    TEST_ASSERT_EQ(started_in[0], (uint64_t)FP_TOWARD_ZERO);  /* main's at the first create */
    TEST_ASSERT_EQ(started_in[1], (uint64_t)FP_UP);           /* main's at the second */
    TEST_ASSERT_EQ(started_in[2], (uint64_t)FP_DOWN);         /* its creator's, a coroutine */
    TEST_ASSERT_EQ(main_after, (uint64_t)FP_DEFAULT);         /* main's own, after the run */
}

/* A raises the inexact flag and yields; B, which starts in another mode,
 * must see the flag, and so must main after the run. */
static volatile double fp_two_point_seven = 2.7;
static bool b_saw_inexact;
static uint64_t b_mode;

static void raise_inexact(void *arg) {
    (void)arg;
    volatile int64_t truncated = (int64_t)fp_two_point_seven;   /* inexact */
    (void)truncated;
    lc_coroutine_yield();
}

static void see_flags(void *arg) {
    (void)arg;
    b_saw_inexact = fp_inexact_raised();
    b_mode = fp_mode();
}

static void test_coroutine_fp_flags_stay_the_threads(void) {
    lc_scheduler sched = lc_scheduler_create_with_capacity(2);
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, raise_inexact, NULL));
    fp_set_mode(FP_UP);
    TEST_ASSERT_NOT_NULL(lc_coroutine_create(&sched, see_flags, NULL));
    fp_set_mode(FP_DEFAULT);      /* and no flag raised */
    lc_scheduler_run(&sched);
    lc_scheduler_destroy(&sched);

    TEST_ASSERT(b_saw_inexact);
    TEST_ASSERT_EQ(b_mode, (uint64_t)FP_UP);
    TEST_ASSERT(fp_inexact_raised());                  /* main sees it too */
    TEST_ASSERT_EQ(fp_mode(), (uint64_t)FP_DEFAULT);
}

/* ===== The context underneath: stacks, contexts and the switch ===== */

/* Reads /proc/self/maps: the number of mappings it lists, or -1 when it
 * cannot be read, and in *holds whether one of them holds the byte at
 * `addr`. qemu-user lists the guest's mappings there too. */
static int64_t scan_maps(uintptr_t addr, bool *holds) {
    static char maps[1 << 16];
    *holds = false;
    lc_sysret fd = lc_kernel_open_file("/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return -1;
    lc_sysret n = lc_kernel_read_all((int32_t)fd, maps, sizeof maps);
    lc_kernel_close_file((int32_t)fd);
    if (n <= 0 || n == (lc_sysret)sizeof maps) return -1;
    int64_t lines = 0;
    for (int64_t at = 0; at < n; lines++) {
        uintptr_t range[2] = { 0, 0 };   /* "start-end " in hex */
        for (int k = 0; k < 2 && at < n; k++, at++) {
            for (; at < n && maps[at] != '-' && maps[at] != ' '; at++) {
                char c = maps[at];
                range[k] = range[k] * 16 + (uintptr_t)(c <= '9' ? c - '0' : c - 'a' + 10);
            }
        }
        if (addr >= range[0] && addr < range[1]) *holds = true;
        while (at < n && maps[at] != '\n') at++;
        at++;
    }
    return lines;
}

static bool is_mapped(const void *addr) {
    bool holds;
    return scan_maps((uintptr_t)addr, &holds) > 0 && holds;
}

/* A stack is `usable` bytes above a guard of one page, all of it one
 * mapping that starts at the base and that the unmap takes away. */
static void test_coroutine_stack_map_and_unmap(void) {
    size_t page = lc_runtime_page_size();
    const size_t sizes[] = { LC_COROUTINE_STACK_SIZE, 1, 3 * page + 5 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        size_t usable = sizes[i], total = 0;
        lc_result_ptr stack = lc_coroutine_stack_map(usable, &total);
        TEST_REQUIRE_PTR_OK(stack);
        TEST_ASSERT_EQ(total, usable + page);
        TEST_ASSERT_EQ((uintptr_t)stack.value % page, (uintptr_t)0);
        TEST_ASSERT(is_mapped(stack.value));                        /* the guard */
        TEST_ASSERT(is_mapped((uint8_t *)stack.value + total - 1));
        volatile uint8_t *low = (uint8_t *)stack.value + (total - usable);
        low[usable - 1] = 0xa5;     /* the top byte, and the lowest: both writable */
        TEST_ASSERT_EQ(low[usable - 1], 0xa5);
        low[0] = 0x5a;
        TEST_ASSERT_EQ(low[0], 0x5a);
        lc_coroutine_stack_unmap(stack.value, total);
        TEST_ASSERT(!is_mapped(stack.value));
        TEST_ASSERT(!is_mapped((uint8_t *)stack.value + total - 1));
    }
    lc_coroutine_stack_unmap(NULL, LC_COROUTINE_STACK_SIZE);   /* nothing to unmap */
}

/* The page below the usable stack is the guard: a write there, as an
 * overflow's first, dies of SIGSEGV. */
static void test_coroutine_stack_guard_faults(void) {
    size_t total = 0;
    lc_result_ptr stack = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total);
    TEST_REQUIRE_PTR_OK(stack);
    volatile uint8_t *low = (uint8_t *)stack.value + (total - LC_COROUTINE_STACK_SIZE);
    low[0] = 1;                     /* the lowest usable byte */
    /* The death leaves no core: not dumpable, for the kernel, and an
     * RLIMIT_CORE of 0, for qemu-user, which heeds only that. */
    uint64_t none[2] = { 0, 0 };    /* struct rlimit */
    (void)lc_syscall4(SYS_prlimit64, 0, 4 /* RLIMIT_CORE */, (int64_t)none, 0);
    (void)lc_kernel_prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    TEST_EXPECT_SIGNAL(LC_SIGSEGV);
    low[-1] = 1;                    /* the guard's top byte */
}

/* A size the map cannot give fails with why, sets no *total and leaves no
 * mapping behind. */
static void test_coroutine_stack_map_refuses_what_it_cannot_map(void) {
    size_t page = lc_runtime_page_size();
    size_t total = 77;
    lc_result_ptr none = lc_coroutine_stack_map(0, &total);
    TEST_ASSERT_PTR_ERR(none);
    TEST_ASSERT_EQ(none.error, LC_ERR_INVAL);
    lc_result_ptr wraps = lc_coroutine_stack_map(SIZE_MAX - page + 2, &total);
    TEST_ASSERT_PTR_ERR(wraps);
    TEST_ASSERT_EQ(wraps.error, LC_ERR_NOMEM);   /* usable + guard wraps */

    bool holds;
    int64_t before = scan_maps(0, &holds);
    TEST_REQUIRE(before > 0);
    lc_result_ptr huge = lc_coroutine_stack_map(SIZE_MAX - 4 * page, &total);
    TEST_ASSERT_PTR_ERR(huge);
    TEST_ASSERT_EQ(huge.error, LC_ERR_NOMEM);    /* mmap's: more than the address space */
    TEST_ASSERT_NULL(huge.value);
    TEST_ASSERT_EQ(scan_maps(0, &holds), before);
    TEST_ASSERT_EQ(total, (size_t)77);
}

/*
 * A context of lc_coroutine_context_init, entered with lc_coroutine_switch,
 * runs on its stack, and the two contexts switch back and forth, each
 * keeping what it holds in callee-saved registers and in memory.
 *
 * pin_switch_read loads `want` into callee-saved registers, switches, and
 * stores those registers into `got` when the switch returns, in one asm
 * statement, so that only the switch can keep them: rbx and r12 to r14 on
 * x86_64, with `got` in r15; x19 to x27 on aarch64, with `got` in x28.
 * Every other register the call may change is an operand or a clobber. The
 * frame pointer, rbp or x29, is left to the compiler. On x86_64 the asm
 * steps over the red zone and aligns the stack for its call, which the
 * compiler cannot see; aarch64 has neither to mind.
 */
#define PINNED 9
#if defined(__x86_64__)
static void pin_switch_read(const uint64_t *want, uint64_t *got,
                            lc_coroutine_context *save, lc_coroutine_context *restore) {
    register uint64_t *g __asm__("r15") = got;
    /* The switch may change rcx, rdi and rsi, as any call may: it leaves the
     * x87 control word in ecx. So those operands are in-out, the asm takes
     * a copy of `want` in rcx, and the copy below reads the caller's `want`,
     * which the compiler keeps where the switch leaves it alone. */
    const uint64_t *w = want;
    __asm__ volatile(
        "mov  %%rsp, %%rax\n\t"
        "lea  -128(%%rsp), %%rsp\n\t"
        "and  $-16, %%rsp\n\t"
        "push %%rax\n\t"
        "push %%rax\n\t"
        "mov  0(%[w]), %%rbx\n\t"
        "mov  8(%[w]), %%r12\n\t"
        "mov  16(%[w]), %%r13\n\t"
        "mov  24(%[w]), %%r14\n\t"
        "call lc_coroutine_switch\n\t"
        "mov  %%rbx, 0(%[g])\n\t"
        "mov  %%r12, 8(%[g])\n\t"
        "mov  %%r13, 16(%[g])\n\t"
        "mov  %%r14, 24(%[g])\n\t"
        "mov  (%%rsp), %%rsp"
        : [w] "+c"(w), "+D"(save), "+S"(restore)
        : [g] "r"(g)
        : "rax", "rdx", "r8", "r9", "r10", "r11", "rbx", "r12", "r13", "r14",
          "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
          "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
          "cc", "memory");
    for (int i = 4; i < PINNED; i++) got[i] = want[i];   /* only four pinned */
}
#elif defined(__aarch64__)
static void pin_switch_read(const uint64_t *want, uint64_t *got,
                            lc_coroutine_context *save, lc_coroutine_context *restore) {
    register uint64_t *g __asm__("x28") = got;
    register lc_coroutine_context *x0 __asm__("x0") = save;
    register lc_coroutine_context *x1 __asm__("x1") = restore;
    register const uint64_t *w __asm__("x2") = want;
    __asm__ volatile(
        "ldp x19, x20, [%[w], #0]\n\t"
        "ldp x21, x22, [%[w], #16]\n\t"
        "ldp x23, x24, [%[w], #32]\n\t"
        "ldp x25, x26, [%[w], #48]\n\t"
        "ldr x27,      [%[w], #64]\n\t"
        "bl  lc_coroutine_switch\n\t"
        "stp x19, x20, [%[g], #0]\n\t"
        "stp x21, x22, [%[g], #16]\n\t"
        "stp x23, x24, [%[g], #32]\n\t"
        "stp x25, x26, [%[g], #48]\n\t"
        "str x27,      [%[g], #64]"
        : "+r"(x0), "+r"(x1), [w] "+r"(w)
        : [g] "r"(g)
        : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12",
          "x13", "x14", "x15", "x16", "x17", "x18", "x19", "x20", "x21", "x22",
          "x23", "x24", "x25", "x26", "x27", "x30",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
          "cc", "memory");
}
#endif

#define ROUNDS 5

static lc_coroutine_context main_context, co_context;
static uint64_t main_want[PINNED], main_got[PINNED];
static uint64_t co_want[PINNED], co_got[PINNED];
/* What the entry tells the test. Both are volatile: the entry never
 * returns, and all it calls is pin_switch_read, whose switch the asm hides,
 * so to GCC nothing reads them after the entry writes them, and at -O1 and
 * above it drops plain stores to them. */
static volatile uintptr_t co_local_at;   /* where a local of the entry was */
static volatile int32_t co_rounds_kept;  /* rounds whose registers and memory the entry found kept */

static void fill(uint64_t *words, uint64_t base) {
    for (int i = 0; i < PINNED; i++) words[i] = base + (uint64_t)i * 0x0101010101010101ull;
}

static bool same_words(const uint64_t *a, const uint64_t *b) {
    for (int i = 0; i < PINNED; i++)
        if (a[i] != b[i]) return false;
    return true;
}

/* Never returns: it switches back to main for each round, for ever. */
static void pinning_entry(void) {
    volatile uint64_t on_stack[8];
    for (int i = 0; i < 8; i++) on_stack[i] = 0xc0de0000u + (uint64_t)i;
    co_local_at = (uintptr_t)&on_stack[0];
    for (uint64_t round = 0;; round++) {
        fill(co_want, 0x7700000000000000ull + round);
        pin_switch_read(co_want, co_got, &co_context, &main_context);
        bool kept = same_words(co_want, co_got);
        for (int i = 0; i < 8; i++) kept = kept && on_stack[i] == 0xc0de0000u + (uint64_t)i;
        if (kept) co_rounds_kept++;
    }
}

static void test_coroutine_context_switches_back_and_forth(void) {
    size_t total = 0;
    lc_result_ptr stack = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total);
    TEST_REQUIRE_PTR_OK(stack);
    lc_coroutine_context_init(&co_context, stack.value, total, pinning_entry);

    int32_t main_rounds_kept = 0;
    for (uint64_t round = 0; round < ROUNDS; round++) {
        fill(main_want, 0x1100000000000000ull + round);
        pin_switch_read(main_want, main_got, &main_context, &co_context);
        if (same_words(main_want, main_got)) main_rounds_kept++;
    }

    uintptr_t usable_low = (uintptr_t)stack.value + (total - LC_COROUTINE_STACK_SIZE);
    TEST_ASSERT(co_local_at >= usable_low && co_local_at < (uintptr_t)stack.value + total);
    TEST_ASSERT_EQ(main_rounds_kept, ROUNDS);
    TEST_ASSERT_EQ(co_rounds_kept, ROUNDS - 1);   /* each round the entry came back to */
    lc_coroutine_stack_unmap(stack.value, total);  /* the entry is never entered again */
}

/* A context starts with the FP control state its init's caller had at the
 * init, not at the first switch, and the caller keeps its own. */
static uint64_t context_started_in;

static void record_mode_and_return(void) {
    context_started_in = fp_mode();
    fp_set_mode(FP_DOWN);
    for (;;) lc_coroutine_switch(&co_context, &main_context);
}

static void test_coroutine_context_starts_in_its_inits_fp_mode(void) {
    size_t total = 0;
    lc_result_ptr stack = lc_coroutine_stack_map(LC_COROUTINE_STACK_SIZE, &total);
    TEST_REQUIRE_PTR_OK(stack);
    fp_set_mode(FP_TOWARD_ZERO);
    lc_coroutine_context_init(&co_context, stack.value, total, record_mode_and_return);
    fp_set_mode(FP_UP);
    lc_coroutine_switch(&main_context, &co_context);
    uint64_t main_after = fp_mode();
    fp_set_mode(FP_DEFAULT);
    lc_coroutine_stack_unmap(stack.value, total);

    TEST_ASSERT_EQ(context_started_in, (uint64_t)FP_TOWARD_ZERO);   /* the init's */
    TEST_ASSERT_EQ(main_after, (uint64_t)FP_UP);                    /* main's own */
}

/* ===== main ===== */

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);

    /* M2: yield with no scheduler — FIRST, before any scheduler runs here */
    TEST_RUN(test_coroutine_yield_no_scheduler);

    /* scheduler lifecycle */
    TEST_RUN(test_scheduler_create_destroy);

    /* single coroutine */
    TEST_RUN(test_single_coroutine);

    /* multiple coroutines */
    TEST_RUN(test_multiple_coroutines);

    /* yield interleaving */
    TEST_RUN(test_coroutine_yield_interleaved);

    TEST_RUN(test_coroutine_fp_callee_saved);

    /* coroutine with argument */
    TEST_RUN(test_coroutine_with_argument);

    /* max coroutines */
    TEST_RUN(test_max_coroutines);

    /* over capacity */
    TEST_RUN(test_over_capacity);

    /* M2: scheduler lifecycle hazards */
    TEST_RUN(test_coroutine_scheduler_rerun);
    TEST_RUN(test_coroutine_scheduler_oom);

    /* entry stack alignment (16-byte ABI) */
    TEST_RUN(test_coroutine_stack_alignment);

    /* the FP control state: a new coroutine's, and the flags */
    TEST_RUN(test_coroutine_starts_in_its_creators_fp_mode);
    TEST_RUN(test_coroutine_fp_flags_stay_the_threads);

    /* the context underneath: stacks, contexts and the switch */
    TEST_RUN(test_coroutine_stack_map_and_unmap);
    TEST_RUN(test_coroutine_stack_guard_faults);
    TEST_RUN(test_coroutine_stack_map_refuses_what_it_cannot_map);
    TEST_RUN(test_coroutine_context_switches_back_and_forth);
    TEST_RUN(test_coroutine_context_starts_in_its_inits_fp_mode);

    return test_main();
}
