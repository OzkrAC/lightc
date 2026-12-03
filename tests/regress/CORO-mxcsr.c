/*
 * CORO-mxcsr — a coroutine's FP control state must be its own across a
 * switch.
 *
 * The System V ABI makes MXCSR's control bits and the x87 control word
 * callee-saved, and AAPCS64 lets only the functions meant to change FPCR
 * change it, so code may set a rounding mode, call a function and count on
 * the mode after the call. lc_coroutine_switch saved none of them: a
 * coroutine that set round toward zero and yielded ran every other
 * coroutine in its mode, and lc_scheduler_run returned to main with the
 * mode of whichever coroutine ran last. One coroutine's fesetround leaked
 * into all of them.
 *
 * The switch now keeps MXCSR's control bits and the x87 control word on
 * x86_64, and FPCR on aarch64, for each context, on the stack it leaves.
 * Here coroutine A sets round toward zero and flush-to-zero, and on
 * x86_64 also the x87 control word's rounding and precision, and yields to
 * B, which must start in main's mode; B sets round up and yields back, and
 * A must find its own mode again, then B its own, and main its own after
 * the run. Each checks the control words and what they do: a
 * conversion of 2.7 that rounds to nearest gives 3, toward zero 2. The
 * second test is the review's evidence: with A in round toward zero, B
 * sees MXCSR 0x1f80 and cvtsd2si(2.7) 3, and main 0x1f80 after the run;
 * on aarch64, FPCR 0 and frinti(2.7) 3.
 */

#include "test.h"
#include <lightc/coroutine.h>

/* A context's FP control state as one word: on x86_64 MXCSR without its
 * flags, which stay the thread's, in the low half and the x87 control
 * word in the high half; on aarch64 FPCR. */
#if defined(__x86_64__)
#define MXCSR_FLAGS 0x3fu

static uint32_t get_mxcsr(void) {
    uint32_t word;
    __asm__ volatile("stmxcsr %0" : "=m"(word));
    return word;
}
static void set_mxcsr(uint32_t word) {
    __asm__ volatile("ldmxcsr %0" : : "m"(word));
}
static uint16_t get_x87_control(void) {
    uint16_t word;
    __asm__ volatile("fnstcw %0" : "=m"(word));
    return word;
}
static void set_x87_control(uint16_t word) {
    __asm__ volatile("fldcw %0" : : "m"(word));
}

#define MODE(mxcsr, x87) ((uint64_t)(mxcsr) | (uint64_t)(x87) << 32)
/* The ABI's: every exception masked, to nearest; x87 extended precision */
#define MODE_DEFAULT MODE(0x1f80u, 0x037fu)
/* Toward zero (RC 11) and flush-to-zero; x87 toward zero, double precision */
#define MODE_A       MODE(0xff80u, 0x0e7fu)
/* Up (RC 10); x87 up */
#define MODE_B       MODE(0x5f80u, 0x0b7fu)

static uint64_t mode(void) {
    return MODE(get_mxcsr() & ~MXCSR_FLAGS, get_x87_control());
}
/* Sets the mode, and clears MXCSR's flags. */
static void set_mode(uint64_t word) {
    set_mxcsr((uint32_t)word);
    set_x87_control((uint16_t)(word >> 32));
}

/* x rounded to an integer in the mode of MXCSR, as cvtsd2si does */
static int64_t round_int(double x) {
    int64_t r;
    __asm__ volatile("cvtsd2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}
/* x rounded to an integer in the mode of the x87 control word */
static int64_t round_x87(double x) {
    int64_t r;
    __asm__ volatile("fldl %1\n\tfistpll %0" : "=m"(r) : "m"(x));
    return r;
}
#elif defined(__aarch64__)
#define MODE_DEFAULT 0u                  /* to nearest, nothing flushed */
#define MODE_A       0x01c00000u         /* toward zero (RMode 11), FZ */
#define MODE_B       0x00400000u         /* up (RMode 01) */

static uint64_t mode(void) {
    uint64_t word;
    __asm__ volatile("mrs %0, fpcr" : "=r"(word));
    return word;
}
static void set_mode(uint64_t word) {
    __asm__ volatile("msr fpcr, %0" : : "r"(word));
}

/* x rounded to an integer in the mode of FPCR, as frinti does */
static int64_t round_int(double x) {
    double r;
    __asm__ volatile("frinti %d0, %d1" : "=w"(r) : "w"(x));
    return (int64_t)r;
}
#endif

/* Whether half the least normal double flushes to zero. */
static bool flushes(void) {
    volatile double least_normal = 0x1p-1022;
    volatile double half = least_normal * 0.5;
    return half == 0.0;
}

/* Checks a mode, as TEST_ASSERT_EQ does, but prints both in hex. */
#define EXPECT_MODE(got, want) expect_mode((got), (want), #got " == " #want, __FILE__, __LINE__)

static void expect_mode(uint64_t got, uint64_t want, const char *what, const char *file,
                        int line) {
    if (got == want) return;
    _test_fail_start(file, line, what);
    _test_print_text(" (");
    lc_print_hex(TEST_FD, got);
    _test_print_text(" vs ");
    lc_print_hex(TEST_FD, want);
    _test_print_text(")");
    lc_print_newline(TEST_FD);
}

/* What one side saw at a point. */
typedef struct {
    uint64_t mode;
    int64_t  round_2_7;     /* 2.7 rounded: 3 to nearest or up, 2 toward zero */
    int64_t  round_2_2;     /* 2.2 rounded: 3 up, 2 to nearest or toward zero */
#if defined(__x86_64__)
    int64_t  x87_round_2_7; /* 2.7 rounded in the x87 control word's mode */
#endif
    bool     flushes;
} seen;

static volatile double two_point_seven = 2.7;
static volatile double two_point_two = 2.2;

static seen look(void) {
    seen s;
    s.mode = mode();
    s.round_2_7 = round_int(two_point_seven);
    s.round_2_2 = round_int(two_point_two);
#if defined(__x86_64__)
    s.x87_round_2_7 = round_x87(two_point_seven);
#endif
    s.flushes = flushes();
    return s;
}

/* --- A coroutine's mode is its own --- */

static seen a_resumed, b_started, b_resumed;

static void coroutine_a(void *arg) {
    (void)arg;
    set_mode(MODE_A);
    lc_coroutine_yield();       /* B starts, and sets its own mode */
    a_resumed = look();
    lc_coroutine_yield();       /* B resumes, and ends */
}

static void coroutine_b(void *arg) {
    (void)arg;
    b_started = look();
    set_mode(MODE_B);
    lc_coroutine_yield();       /* A resumes */
    b_resumed = look();
}

static void test_a_coroutines_mode_is_its_own(void) {
    set_mode(MODE_DEFAULT);
    lc_scheduler sched = lc_scheduler_create_with_capacity(2);
    TEST_REQUIRE_NOT_NULL(lc_coroutine_create(&sched, coroutine_a, NULL));
    TEST_REQUIRE_NOT_NULL(lc_coroutine_create(&sched, coroutine_b, NULL));
    lc_scheduler_run(&sched);
    lc_scheduler_destroy(&sched);
    seen main_after = look();

    /* B starts in main's mode, not in A's */
    EXPECT_MODE(b_started.mode, MODE_DEFAULT);
    TEST_ASSERT_EQ(b_started.round_2_7, 3);
#if defined(__x86_64__)
    TEST_ASSERT_EQ(b_started.x87_round_2_7, 3);
#endif
    TEST_ASSERT(!b_started.flushes);

    /* A resumes in its own mode, not in B's */
    EXPECT_MODE(a_resumed.mode, MODE_A);
    TEST_ASSERT_EQ(a_resumed.round_2_7, 2);
    TEST_ASSERT_EQ(a_resumed.round_2_2, 2);
#if defined(__x86_64__)
    TEST_ASSERT_EQ(a_resumed.x87_round_2_7, 2);
#endif
    TEST_ASSERT(a_resumed.flushes);

    /* B resumes in its own mode, not in A's */
    EXPECT_MODE(b_resumed.mode, MODE_B);
    TEST_ASSERT_EQ(b_resumed.round_2_2, 3);

    /* main has its own after the run, though A and B never set theirs back */
    EXPECT_MODE(main_after.mode, MODE_DEFAULT);
    TEST_ASSERT_EQ(main_after.round_2_7, 3);
    TEST_ASSERT_EQ(main_after.round_2_2, 2);
#if defined(__x86_64__)
    TEST_ASSERT_EQ(main_after.x87_round_2_7, 3);
#endif
    TEST_ASSERT(!main_after.flushes);
}

/* --- The review's evidence --- */

static uint64_t evidence_b_control;
#if defined(__x86_64__)
static uint16_t evidence_b_x87;
#endif
static int64_t evidence_b_round;
static uint64_t evidence_a_control;

/* Sets round toward zero, and on x86_64 the x87 control word's too,
 * yields, and sets back the mode it found. */
static void evidence_a(void *arg) {
    (void)arg;
#if defined(__x86_64__)
    uint32_t saved = get_mxcsr();
    uint16_t saved_x87 = get_x87_control();
    set_mxcsr((saved & ~0x6000u) | 0x6000u);
    set_x87_control((uint16_t)((saved_x87 & ~0x0c00u) | 0x0c00u));
    lc_coroutine_yield();       /* B runs */
    evidence_a_control = get_mxcsr();
    set_mxcsr(saved);
    set_x87_control(saved_x87);
#else
    uint64_t saved = mode();
    set_mode((saved & ~0x00c00000u) | 0x00c00000u);
    lc_coroutine_yield();       /* B runs */
    evidence_a_control = mode();
    set_mode(saved);
#endif
}

static void evidence_b(void *arg) {
    (void)arg;
#if defined(__x86_64__)
    evidence_b_control = get_mxcsr();
    evidence_b_x87 = get_x87_control();
#else
    evidence_b_control = mode();
#endif
    evidence_b_round = round_int(two_point_seven);
}

/* On aarch64, FPCR's rounding mode in place of MXCSR's. */
static void test_the_reviews_evidence(void) {
    set_mode(MODE_DEFAULT);     /* on x86_64 MXCSR 0x1f80, its flags clear */
    lc_scheduler sched = lc_scheduler_create();
    TEST_REQUIRE_NOT_NULL(lc_coroutine_create(&sched, evidence_a, NULL));
    TEST_REQUIRE_NOT_NULL(lc_coroutine_create(&sched, evidence_b, NULL));
    lc_scheduler_run(&sched);
    lc_scheduler_destroy(&sched);

    TEST_ASSERT_EQ(evidence_b_round, 3);
#if defined(__x86_64__)
    EXPECT_MODE(evidence_b_control, 0x1f80);
    EXPECT_MODE(evidence_b_x87, 0x037f);
    EXPECT_MODE(evidence_a_control & ~(uint64_t)MXCSR_FLAGS, 0x7f80);   /* A's own */
    EXPECT_MODE(get_mxcsr(), 0x1f80);                                    /* main's */
#else
    EXPECT_MODE(evidence_b_control, 0);
    EXPECT_MODE(evidence_a_control, 0x00c00000);                         /* A's own */
    EXPECT_MODE(mode(), 0);                                              /* main's */
#endif
}

int main(int argc, char **argv, char **envp) {
    (void)envp;
    test_init(argc, argv);
    TEST_RUN(test_a_coroutines_mode_is_its_own);
    TEST_RUN(test_the_reviews_evidence);
    return test_main();
}
